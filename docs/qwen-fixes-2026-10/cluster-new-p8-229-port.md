FIXED

# cluster new-p8-229-port — duplicate project-section element names silently lose state

The finding (new-p8-229, `src/core/SongSections.cpp`, historical lines `47-50, 120-122, 191-196`):

> Registration rejects only the same pointer, not a second section with the same `elementName()`. Saving can
> then emit duplicate XML elements, while restoring returns after loading the first matching section. [...]
> Two registered sections use the same element name. Both may be saved, but the later section is never
> restored, losing its persisted state.

## Decision: REAL

Read on this branch today (base `23cd3568d9`, and the three sites are unchanged from the finding's revision):

- `ProjectSection::registerSection` (`src/core/SongSections.cpp:48-68`; before the fix `:47-51`) tested only
  pointer identity — `std::find(all.begin(), all.end(), section) == all.end()` — and never compared
  `elementName()`. A second section answering to a name already in the registry was accepted and pushed.
- The writer (`src/core/SongSections.cpp:137-140`) emits every registered section whose `shouldPersist()` is
  true, so two sections with one name write two elements with the same name into the project.
- The reader (`Song::restorePublisherBackedSection`, `src/core/SongSections.cpp:208-214`) walks the registry
  and the FIRST section whose `elementName()` equals the node name loads it and `return true`. The second
  section is never consulted — for either element.

The registry therefore accepts a state the file format cannot represent: the write and the read disagree, and
the extra section's data lands in an element that is always routed to the first section. Nothing reports it:
the node is claimed, so the loader's "unclaimed element is preserved and reported" path does not fire either.
That is the finding's `what` and `when`, reproduced in the code above, and no name check exists anywhere in
`registerSection` on this branch — not already fixed.

## The fix (smallest change at the cause)

`ProjectSection::registerSection` (`src/core/SongSections.cpp:48-68`):

- keeps the idempotency it had — the same pointer returns without being added twice (`:51`);
- refuses a section whose `elementName()` a different registered section already answers to (`:57-66`), and
  reports the refusal with `qWarning` (`:62-63`) so the loss is not silent either;
- adds the section otherwise (`:67`).

The rule is documented where the API is (`include/ProjectSection.h:57-59`). Not changed: the writer loop, the
reader loop, `sections()`, `clearAll()`, the file format, the reset-on-absence rule, and all 21 product call
sites (the signature is unchanged, still `void`).

**The new check rejects no legitimate caller.** Every section the product registers has a distinct element
name: `sections` (include/ArrangementSections.h:68), `automation-latency` (include/AutomationLatency.h:118),
`automation-switches` (include/AutomationSwitches.h:53), `edit-locks` (include/EditLocks.h:75),
`mastering-sequence` (include/MasteringSequence.h:99), `midi-playback` (src/core/MidiPlayback.cpp:116),
`mixer-options` (include/MixerOptions.h:62), `mixer-snapshots` (include/MixerSnapshots.h:120), `project-info`
(include/ProjectInfo.h:76), `markers` (src/core/ProjectMarkers.cpp:165), `workspace`
(src/core/ProjectWorkspace.cpp:75), `z:subscenes` (src/core/SessionSubScenes.cpp:86-89), `key-names`
(src/core/TrackKeyNames.cpp:108), `track-looks` (src/core/TrackLooks.cpp:71), `track-spacers`
(include/TrackSpacers.h:67), `track-versions` (include/TrackVersions.h:66), `z:undohistory`
(src/core/UndoHistory.cpp:323), `video` (src/core/VideoReference.cpp:157), `view-memory`
(src/core/ViewMemory.cpp:90), `alternatives` (src/core/ControlCommandsAlternatives.cpp:80), `subprojects`
(src/core/ControlCommandsSubprojects.cpp:83). None of them collides with a name Song claims before the
section registry is asked (`trackcontainer`, the mixer's node, the visibility sets, `controllers`, `scales`,
`keymaps`, the provenance section, `z:lanes`, `tempo-map`, `modulation-layer`, `groove-pool`,
`chord-track`, `detected-key`, `z:scenes`, `session`, and the five GUI sections — `src/core/Song.cpp:2878-2980`).
The new test also asserts the uniqueness at run time over whatever is registered, so a future duplicate is
caught even if this list changes.

## Test matrix (written before the edit)

| path | property | test |
|---|---|---|
| normal | a registered section is still written when it holds something, read back by its name, and emptied when the project is cleared (reset-on-absence) | `ProjectSectionTest::aSectionIsSavedLoadedAndClearedWithTheProject` (existing, still passes) |
| normal (registration) | the same pointer twice is still idempotent and listed once; `clearAll()` empties it | `ProjectSectionTest::registeringIsIdempotentAndListed` (existing, still passes) |
| failure | a second section for a name already registered is refused; the registry keeps exactly one section for that name; the saved project carries exactly one element of that name; loading restores the section that wrote it | `ProjectSectionTest::aSecondSectionForAnElementNameIsRefused` (new) |
| exhaustion | not applicable: the registry is an unbounded `std::vector`, the section set is fixed at build time, and the fix adds no capacity limit — it makes the name→section mapping a function instead of a search with several answers | - |
| reconfiguration | save → load → clear still route through the same loops; the new test saves and reloads and the earlier project state does not survive (unchanged `clearProject` path) | new test plus the existing reset-on-absence case |
| audio thread | `registerSection` is not reachable from the audio thread: `projectsections::registerAll()` runs in `Song::Song` (`src/core/Song.cpp:187`) before the engine starts, and `mixerOptionsIsRegisteredBeforeTheAudioEngineStarts` fails if a section registers lazily after `startProcessing()` | existing test, still passes |
| platforms | Qt 5.15 / Qt 6 and MSVC: `std::find`, a range-for over the existing vector, `QString::operator==`, `qWarning`/`qPrintable` and `QSet` in the test only; no Qt-6-only API, no `std::filesystem`, no POSIX-only code. Built here with Qt 6.12 / GCC 16; Qt 5 and MSVC are not available on this host (stated, not run) | - |

## Commands and exits

Every log is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-229-port.r2/logs`.

| step | command | EXIT | log |
|---|---|---|---|
| baseline build | `cmake --build build --target ProjectSectionTest -j4` | 0 | `build-1-baseline.log` |
| baseline test | `cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure` | 0 (1/1) | `test-1-baseline.log` |
| RED build (test added, product untouched) | `cmake --build build --target ProjectSectionTest -j4` | 0 | `build-3-red.log` |
| RED test | `cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure` | **8** | `test-3-red.log` |
| GREEN build (header changed, all includers rebuilt) | `cmake --build build --target zene ProjectSectionTest -j4` | 0 | `build-4-green.log` |
| GREEN test | `cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure` | **0** | `test-4-green.log`, `test-5-green-verbose.log` (6 passed, `QWARN` for the refusal) |
| family build | `cmake --build build --target zene ProjectSectionTest SessionSubSceneTest ProjectStateTest ProjectContainerTest ProjectVersionTest StableTrackIdsTest -j4` | 0 | `build-6-refixed-family.log` |
| family test | `cd build/tests && ctest -R '^(ProjectSectionTest\|SessionSubSceneTest\|ProjectStateTest\|ProjectContainerTest\|ProjectVersionTest\|StableTrackIdsTest)$' --output-on-failure` | 0 (6/6) | `test-7-family-green.log` |
| re-applied, single test | `cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure` | 0 | `test-8-refixed.log` |

The RED failure of `test-3-red.log`:

```
FAIL!  : ProjectSectionTest::aSecondSectionForAnElementNameIsRefused() Compared values are not the same
   Actual   (static_cast<int>(all.size())): 23
   Expected (static_cast<int>(before))    : 22
Totals: 5 passed, 1 failed, 0 skipped, 0 blacklisted, 519ms
```

## Reverse-patch proof (step 4b)

Run as two literal compound commands (`logs/proof-4b.sh`, output `logs/proof-4b.log`,
`SCRIPT_EXIT=0`); these are also the manifest's commands:

```
cd <worktree> && git diff -- src/core/SongSections.cpp include/ProjectSection.h > <logs>/fix.patch \
  && git apply -R <logs>/fix.patch \
  && cmake --build build --target zene ProjectSectionTest -j4 \
  && cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure
```
`RED_EXIT=8` — `FAIL!  : ...aSecondSectionForAnElementNameIsRefused() ... Actual 23, Expected 22`,
`Totals: 5 passed, 1 failed`, `0% tests passed, 1 tests failed out of 1`.

```
cd <worktree> && git apply <logs>/fix.patch \
  && cmake --build build --target zene ProjectSectionTest -j4 \
  && cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure
```
`GREEN_EXIT=0` — `100% tests passed out of 1`.

The per-step runs before that (`git apply -R` 0 / build 0 / test 8, then `git apply` 0 / build 0 / test 0)
are `apply-reverse.log`, `build-5-unfixed.log`, `test-6-unfixed.log`, `apply-refix.log`,
`build-6-refixed-family.log`, `test-8-refixed.log`.

## Gates (step 5)

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` prints **no table** and
exits **1** in this session (`gate-1-feature-check.log`):

```
bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2'
  is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
  ...
  File ".../feature_check.py", line 83, in main
    baseline = base_listings(base)
OSError: [Errno 30] Read-only file system:
  '.../qwen/gate-baselines/23cd3568d9a36b46186ada831ed4f536e29749f2-complexity.log'
```

Two environment facts, both visible above: the baseline cache directory is mounted read-only for this
session (`/proc/mounts`: `/dev/nvme0n1p2 /home/kruzzzzy/.local/share/zene-bunny-fix btrfs ro,...`), so the
script cannot write its `<base>.json`; and the warm-up it does first is a `git checkout --detach` in its
cached tree, which the lane guard refuses — although that tree is already at exactly this base
(`git -C .../gate-baselines/tree rev-parse HEAD` → `23cd3568d9a36b46186ada831ed4f536e29749f2`). The script
therefore cannot get past `base_listings()` here, for any branch.

The same eight rows, measured with the gate commands `feature_check.py` itself runs:

| row | command | EXIT | log |
|---|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 — `PASS: every tracked source in scope is registered (2818 fork-NEW, 1214 inherited, 49 tooling).` | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 — `REPRODUCES: the entry list in all-sources.txt is the recipe's own output.` | `gate-all-sources-reproduce.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 — `PASS: every change to upstream-inherited code since 01148947... is declared` | `gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 — `0 errors.` | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 — `PASS: every registered test file has test slots and real assertions` | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 — `RESULT: PASS` | `gate-doc-figures.log` |
| complexity | `bash tests/complexity-gate.sh --check` | 2 without lizard — `lizard is not installed` (`gate-2-complexity.log`); **0** with lizard 1.26.1 on `PYTHONPATH` — `PASS (check mode: no regressions; baseline not written)` (`gate-4-complexity.log`) | as named |
| file-length | `bash tests/file-length-gate.sh --check` | 0 — `PASS (check mode: no regressions; baseline not written)` | `gate-3-file-length.log` |

`lizard` is not installed on this host and could not be installed into the read-only tool directory, so for
the complexity measurement I installed it into this session's scratch
(`.../r2/tmp/pylibs`, `pip install --target`, version 1.26.1) and ran the unmodified gate with
`PYTHONPATH=.../r2/tmp/pylibs`. No gate file, threshold or baseline was touched. The gate reports no
regression item at all, and `ProjectSection::registerSection` has no row in `tests/complexity-baseline.tsv`
(69 rows, none in `SongSections.cpp` or `ProjectSection.h`); its cyclomatic complexity is 4 (1 + the
idempotent `if` + the `for` + the name `if`), under the gate's target of 10. Lengths of the changed files:
`SongSections.cpp` 219 lines, `ProjectSection.h` 68, `ProjectSectionTest.cpp` 245 — the file-length ratchet
only fails on new files over 500 lines.

## Files

- `src/core/SongSections.cpp` — the fix: `registerSection` refuses (and reports) a second section for an
  element name already taken.
- `include/ProjectSection.h` — the contract, in the API documentation of `registerSection`.
- `tests/src/core/ProjectSectionTest.cpp` — `CounterSection` takes its element name; `countElementsInFile`
  helper; the regression `aSecondSectionForAnElementNameIsRefused`.
- `docs/qwen-fixes-2026-10/cluster-new-p8-229-port.md` — this report.

`tests/fork-sources.txt` and `tests/upstream-modifications.txt` need no change: both product files are fork
files already registered (the fork-sources gate passes with them modified, and no upstream-inherited file was
touched — the no-upstream-regression gate passes).

## Self-check

**1. The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
`RED_EXIT=8` (`0% tests passed, 1 tests failed out of 1`; `FAIL! ... aSecondSectionForAnElementNameIsRefused()
Actual 23, Expected 22`) and `GREEN_EXIT=0` (`100% tests passed out of 1`), both from the two compound
commands quoted above and logged in `logs/proof-4b.log`; the per-step logs are `test-3-red.log`,
`test-6-unfixed.log` (RED, 8) and `test-4-green.log`, `test-8-refixed.log` (GREEN, 0). The assertion that
fails first is the registry accepting the second section (`all.size()` 23 where the fixed code keeps 22); the
two assertions after it — one element of that name in the saved project, and the value read back on load — are
reached and exercised in the GREEN run, which is why they are there: they pin the state-loss consequence, not
only the registration rule.

**2. The test is deterministic: no wall-clock timing, sleeps or races.**
No thread, no `QWait`/`QTRY_*`, no sleep, no timer, no sampled value. The state is driven directly: two
sections are created on the stack of the test, registered through the real `ProjectSection::registerSection`,
given fixed integer values (3 and 5), saved with the real `Song::saveProjectFile` into a `QTemporaryDir`, and
read back with the real `Song::loadProject`. The assertion that separates the bug from the fix counts the
`<duplicate-name-section` occurrences in the saved bytes — an exact integer, not a timing window.

**3. The fix is at the cause and complete; every caller and sibling was checked.**
The invariant ("one section per element name") is enforced at the registry's single mutation point, which is
the only place it can be broken; the writer and the reader loops are left alone and now agree, because the
registry can no longer hold two sections for one name. Callers: the 21 product call sites
(`registerAll()`'s 20 plus `ControlCommandsTrackSpacers.cpp:90`) and the 2 test call sites pass the same
`ProjectSection*` and ignore the unchanged `void` result, so no call site needed a change and `zene` rebuilt
clean (`build-4-green.log`, `build-6-refixed-family.log`). Siblings checked: `ProjectSection::sections()`
(read by the writer, the reader and `clearAll()` — all keep their behaviour), `clearAll()`, and the load path
`Song::restoreNamedSection` (`src/core/Song.cpp:2865`), which asks the registry only once its own branches have
declined the node (`:2938`).
A sibling hazard that is deliberately NOT changed: a project *file* that already carries two elements with
one section name still loads both into the same section (last one wins). That is existing read behaviour on
data this build never writes any more; changing it would change how old/hand-merged files load, which the
finding does not ask for (`## Other findings`).

**4. No collateral damage: old projects and saved data still load as before, and the check does not hit
callers that legitimately exceed it.**
No file-format change, no element renamed, no new check on save or on load: the only new condition runs at
registration, where the product has 21 distinct names (list above) and the test asserts their uniqueness, so
no legitimate registration is refused. Old projects: the reader loop is byte-for-byte the same and no saved
data shape changed, so a project saved by this build or an older one loads as before; the existing
`aSectionIsSavedLoadedAndClearedWithTheProject` (save, load by name, reset-on-absence, clear) and the family
`ProjectSectionTest`, `SessionSubSceneTest`, `ProjectStateTest`, `ProjectContainerTest`, `ProjectVersionTest`,
`StableTrackIdsTest` all pass (`test-7-family-green.log`, 6/6, EXIT=0).
Realtime/undo/commands: no process or render code is touched, `registerSection` runs on the main thread
(`projectsections::registerAll()` in `Song::Song`, `src/core/Song.cpp:187`) and the
`mixerOptionsIsRegisteredBeforeTheAudioEngineStarts` case still proves registration precedes
`startProcessing()`; no undo step, no control command, no GUI file, no `ControlCommandsSnapshot` change.

**5. Verdict is FIXED, backed by the code cited in "Decision: REAL"**
(`src/core/SongSections.cpp:48-68` before/after, `:137-140`, `:208-214`, `include/ProjectSection.h:57-59`).

**Extra: the gate row that this session cannot turn green.** `feature_check.py` itself exits 1 here without
printing a table (traceback above): its baseline cache directory is read-only in this session and the
warm-up it performs is a `git checkout --detach` the lane guard refuses, for any branch on any base. The
eight rows are therefore measured with the gate's own commands and recorded in the table above: seven pass
with EXIT=0, and the complexity row passes with `lizard` supplied from scratch (EXIT=0) and cannot run
without it (EXIT=2 — the tool is absent from this host, not a regression). No gate, threshold, baseline or
test was modified.

## Other findings

- A project file that already contains two elements with the same section name still loads both into the
  same section (last one wins). Pre-existing read behaviour, unchanged here; the build no longer writes such
  a file, because a second section for a name is refused at registration.
- `tests/complexity-gate.sh` depends on `lizard`, which is not installed on this host; it exits 2 with
  `lizard is not installed — run: pip install lizard`. Reported, not fixed (tooling outside this fix).
- `feature_check.py`'s baseline warm-up (`git -C <cache>/tree checkout --detach <base>`) is refused inside a
  lane while the cache directory is read-only, so the gate cannot run in this environment. Reported, not
  fixed (harness outside the worktree).
