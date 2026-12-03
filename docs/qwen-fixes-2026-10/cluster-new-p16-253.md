FIXED

# Cluster new-p16-253 - malformed automation ids aliased the valid saved id 0

## Verdict evidence (REAL)

The finding is real, and both directions it describes are observable.

- Before this fix, `src/core/UpgradeExtendedNoteRange.cpp` read every id with an unchecked
  `attribute("id").toUInt()`: `:67` (`analyzeAutomationPattern`), `:165` (the base-note id
  collected by `fixInstrumentBaseNoteAndCollectIds`), `:363` and `:393` (the two object
  removal loops in `fixAutomationTracks`). `QString::toUInt()` returns 0 when the text is not
  a number, and 0 is a valid id in the saved form: `AutomatableModel::saveSettings` writes
  `ProjectJournal::idToWrite(id())` (`src/core/AutomatableModel.cpp:260`), `idToSave()` only
  clears the top bit (`src/core/ProjectJournal.cpp:354-357`), and an automation pattern writes
  its object ids the same way (`src/core/AutomationClip.cpp:1259`). A malformed id therefore
  aliases a real object saved with id 0 - in both directions.
- RED run `test-2.log` (same binary, product not yet changed) shows the aliasing:
  - base note `id="bad"` plus an unrelated automation object `id="0"`: that object's value was
    shifted 10 -> 22 (`UpgradeExtendedNoteRangeTest.cpp:480`) - the finding's exact scenario;
  - base note `id="4294967296"` (above `uint`) plus object `id="0"`: shifted 10 -> 22 (`:491`);
  - base note `id="0"` plus object `id="bad"`: the malformed object was read as the base note,
    so the mixed pattern was not split (1 automation track, expected 2, `:503`), its value was
    shifted and the object travelled into the base-note copy.
- Not "by design": none of the AGENTS.md verified facts covers this upgrade; the upgrade is
  supposed to rewrite only values, never to move an unrelated automation to a base note.

## Fix (at the cause, every sibling site)

`src/core/UpgradeExtendedNoteRange.cpp`:

- `readSavedId()` (`:60`) is the one checked conversion (`toUInt(&converted)`); it leaves the id
  untouched when the text is not a number.
- `addAutomatedBaseNoteId()` (`:78`, called at `:212`) records a base note's id only when it
  parses, so a malformed id is never inserted.
- `isAutomatedBaseNoteId()` (`:93`) is used by all three object-id sites - `analyzeAutomationPattern`
  (`:117`) and both removal loops (`:409`, `:437`) - so a malformed object id is consistently
  "not a base note": it is counted as a non-base-note target, left in the original track and
  removed from the base-note copy, never shifted.
- A real numeric id 0 still matches (test `baseNoteIdZeroStillMatchesItsAutomationObject`), so the
  check rejects malformed text only, not the valid id 0.

The upgrade only edits a `QDomDocument` at load time: no audio-thread code, no command, no undo
step, no new allocation on any realtime path.

## Regression test

`tests/src/core/UpgradeExtendedNoteRangeTest.cpp` (existing file for this area):

- `upgradeAutomationSong()` (`:243`) builds a song with an automated base note saved with a given
  id and an automation track whose patterns carry given object ids, then returns every automation
  track's patterns (object ids and first time value) in document order after the upgrade.
- `malformedBaseNoteIdDoesNotClaimAnAutomationObjectWithIdZero` (`:469`) - finding's scenario.
- `overflowingBaseNoteIdDoesNotClaimAnAutomationObjectWithIdZero` (`:483`) - an id above `uint`.
- `malformedAutomationObjectIdDoesNotTargetABaseNoteWithIdZero` (`:494`) - malformed object id
  against a real base note id 0; also covers the split and both removal loops (the original keeps
  the malformed object unshifted, the copy keeps the real target shifted).
- `baseNoteIdZeroStillMatchesItsAutomationObject` (`:512`) - control: the valid id 0 still matches.

No timing, sleeps or races: the test drives the upgrade on a fixed in-memory document.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-253.r1/logs/)

| Stage | Exact command (cwd) | Exit | Result |
|---|---|---:|---|
| Baseline before editing the test; cwd worktree | `cmake --build build --target UpgradeExtendedNoteRangeTest -j2` | 0 | `build-1.log` |
| Baseline; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 0 | `test-1.log`: 1/1 passed |
| RED, test added, product unchanged; cwd worktree | `cmake --build build --target UpgradeExtendedNoteRangeTest -j2` | 0 | `build-2.log` |
| RED; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 8 | `test-2.log`: the three new cases fail (22, expected 10; 22, expected 10; 1 track, expected 2) |
| GREEN with the fix; cwd worktree | `cmake --build build --target zene UpgradeExtendedNoteRangeTest -j2` | 0 | `build-3.log` |
| GREEN; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 0 | `test-3.log`: 1/1 passed |
| 4b patch saved; cwd worktree | `git diff -- src/core/UpgradeExtendedNoteRange.cpp > .../logs/fix.patch` | 0 | `patch-1.log` (`DIFF_EXIT=0`) |
| 4b patch reversed; cwd worktree | `git apply -R .../logs/fix.patch` | 0 | `patch-1.log` (`REVERSE_EXIT=0`; `git diff` then empty) |
| 4b RED rebuild; cwd worktree | `cmake --build build --target zene UpgradeExtendedNoteRangeTest -j2` | 0 | `build-4.log` |
| 4b RED; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 8 | `test-4.log`: the same three cases fail |
| 4b patch restored; cwd worktree | `git apply .../logs/fix.patch` | 0 | `patch-2.log` (`APPLY_EXIT=0`, 54 insertions, 12 deletions) |
| 4b GREEN rebuild; cwd worktree | `cmake --build build --target zene UpgradeExtendedNoteRangeTest -j2` | 0 | `build-5.log` |
| 4b GREEN; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 0 | `test-5.log`: 1/1 passed |
| Collateral: build the load/upgrade family; cwd worktree | `cmake --build build --target DataFileFormatTest DataFileSaveIntegrityTest DataFileContainerRecoveryTest LegacyPatternUpgradeTest -j2` | 0 | `build-6.log` |
| Collateral: cwd `build/tests` | `ctest -R 'DataFile\|Upgrade\|SongLoad' --output-on-failure` | 0 | `test-7.log`: 5/5 passed (incl. UpgradeExtendedNoteRangeTest) |
| Final GREEN on the committed source; cwd worktree | `cmake --build build --target zene UpgradeExtendedNoteRangeTest -j2` | 0 | `build-7.log` |
| Final GREEN; cwd `build/tests` | `ctest -R UpgradeExtendedNoteRangeTest --output-on-failure` | 0 | `test-8.log`: 1/1 passed |

`test-6.log` (exit 8) is not a product result: that family run happened before the four
DataFile binaries existed, and CTest reported them "Not Run". `build-6.log` then built them and
`test-7.log` is the real run.

`submit_check.py` (`submit-1.log`) reports PASS for commits, clean tree, report and tests, and one
FAIL - `gates (feature_check.py)` - whose cause is the lane guard above, not this change.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=1
(`gate-1.log`): it aborted before printing a table because its own baseline-cache step runs
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568...`, which the lane guard refuses
(`bunny-guard: '...' is not allowed in a Bunny lane`). I did not work around it, and I did not
write that cache by hand either: the shared cache tree is dirty (`git -C ... status` shows
modified/deleted tracked files from other lanes), so a baseline computed there would be wrong and
would poison the cache for other lanes.

The same gates run individually in this worktree (`gate-summary.txt`):

| Gate | Command | Exit | Log |
|---|---|---:|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| complexity | `bash tests/complexity-gate.sh --check` | 2 | `gate-complexity.log`: `lizard is not installed` - the script exits before measuring any tree, so it lists no new item |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log` |

Complexity by hand (lizard absent): the three new helpers are CCN 2, 2 and 2; the functions I
touched keep their branch counts (`analyzeAutomationPattern` 1 if, `fixInstrumentBaseNoteAndCollectIds`
unchanged at 9, `fixAutomationTracks` unchanged at its grandfathered 17).

## Self-check

Answers to the pre-submit check's ASK list (`submit-1.log`):

- *The regression test FAILS with the product change reverted and PASSES with it (exit codes).*
  RED EXIT=8 twice: once with the product untouched (`test-2.log`) and once with `fix.patch`
  reversed and rebuilt (`patch-1.log` `REVERSE_EXIT=0`, `build-4.log` EXIT=0, `test-4.log`
  EXIT=8). GREEN EXIT=0 after restoring the patch (`patch-2.log` `APPLY_EXIT=0`, `build-5.log`
  EXIT=0, `test-5.log` EXIT=0), and again on the committed source (`build-7.log` EXIT=0,
  `test-8.log` EXIT=0). The same three cases fail in both RED runs and pass in both GREEN runs.
- *The test is deterministic.* No wall clock, sleeps or races: it calls `UpgradeExtendedNoteRange::upgrade()`
  directly on a document it builds in memory and compares fixed attribute values (10 and 22, and
  the object ids kept in each pattern). No timestamps are involved; nothing is injected because
  nothing time- or thread-dependent is read.
- *The fix is at the cause and complete.* Every id read for this decision goes through
  `readSavedId()`: the base-note collection (`addAutomatedBaseNoteId`, `:212`) and all three
  object-id sites (`isAutomatedBaseNoteId` at `:117`, `:409`, `:437`). A malformed id means "no
  object" everywhere, so the pattern analysis, the split decision and both removal loops agree;
  the mixed-pattern test proves the two loops, and the analysis-only alternative would have failed
  its object-id expectations. No other caller in the tree reads these id spaces (search for
  `attribute("id").toUInt` finds only `:63`, inside the new helper).
- *No collateral damage.* A valid numeric id 0 is still matched (`baseNoteIdZeroStillMatchesItsAutomationObject`),
  so the check rejects malformed text only. For well-formed ids every comparison is unchanged;
  `DataFileFormatTest`, `DataFileSaveIntegrityTest`, `DataFileContainerRecoveryTest`,
  `LegacyPatternUpgradeTest` and the 21 pre-existing cases of this binary all pass (`test-7.log`).
  No saved-data format changed and the upgrade itself is untouched for valid input.
- *ALREADY-FIXED / FALSE-POSITIVE evidence.* Not applicable: the verdict is FIXED, and the RED
  runs above show the defect before the change.
- *Undo/commands.* Not applicable: no command file, no undo step, no reversibility class touched.
  The upgrade runs on a `QDomDocument` during load.
- *Audio thread.* Not applicable: no render/process/play code is touched. The added helpers run
  only inside the load-time upgrade.
- *GUI.* Not applicable: no file under `src/gui` or `include/gui` changed, so no GUI harness or
  screenshot is required.
- *Completeness through the real path.* The user path is opening an old project with an automated
  base note; the tests build exactly that document shape (`basenote` element with `id`,
  `automationpattern` with `object` children and `time` nodes). Edge cases tried: text that is not
  a number, an id above `uint`, the base note itself saved with id 0 (both as the target of a real
  object and as the false target of a malformed one), and the valid id-0 control. There is no
  agent command for this path, so none was added.
- *Portability.* `QString::toUInt(bool*)`, `QDomElement` and `std::set` only - no Qt-6-only API,
  no POSIX-only code, no `std::filesystem`. Qt 5.15 / MSVC safe.

## Other findings

- `tests/fork-sources.txt:37` describes this test's entry as "the FFmpeg stream's refused-seek
  regression", which is unrelated to `UpgradeExtendedNoteRangeTest` - a stale comment, left alone.
- `src/core/AutomationClip.cpp:1334` collects an `object` element's `id` with an unchecked
  `toInt()` (`m_idsToResolve`). It is the same "malformed text becomes 0" shape on the automation
  clip load path, outside this finding's scope; worth its own bug.
- Tooling: `feature_check.py` cannot run in a Bunny lane for a base commit without a cached
  baseline - its cache step runs `git checkout --detach` in the shared cache worktree, which the
  lane guard refuses, and that worktree is currently dirty (see Gates).
