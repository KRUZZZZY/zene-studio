FIXED

## Verdict: REAL (a defect in the test, not in the product)

`tests/src/core/ClipSerialisationTest.cpp:128-134` (at the base commit `8e48d6bd35`) neutralised
**every** numeric `id` attribute in a serialised clip:

```cpp
static const QRegularExpression idPattern("id=\"[0-9]+\"");
out.replace(idPattern, "id=\"N\"");
```

A clip element carries two different ids: its own STABLE id, written by `Clip::saveState()`
(`src/core/Clip.cpp:177`, `element.setAttribute("id", m_id)` under `ProjectIds::isDocumentElement`)
and taken back by `Clip::restoreState()` (`src/core/Clip.cpp:231`, `setId(id)`), and the
`<journallingObject id="..."/>` child, whose id is per object and which no two clips can share
(`src/core/JournallingObject.cpp:90-93`). The contract separates them explicitly:
`docs/specs/SPEC-stable-ids.md:22` (R2, the id is an attribute on the object's own element, read
back on load) and `:30` (R6, "The journal id is not the stable id").

The regex rewrote both, so the two round-trip comparisons (`:268` and `:306`) could not see a
difference in the clip's own id, and the file's own comment claimed a strength it did not have
(`:36-39`, "The comparisons below neutralise the id and then compare byte for byte, which is the
strongest available form"). That is exactly what the finding describes.

Impact, measured rather than assumed (this is the one part of the finding I could not reproduce):
with the regression the finding names - `Clip::restoreState()` no longer handing the id back - the
**unmodified** test already fails, because an id drift also changes the content fingerprint
(`src/core/ProjectIds.cpp:133-170` hashes every attribute except `rev`/`writer`, so the id is in it)
and `ProjectIds::writeRevision()` (`:336-351`) then stamps `rev`/`writer` onto the re-saved element,
which the same comparisons do see. So the escape was latent, not live: see the RED-nuance row below
and `logs/test-5-mutant-oldtest.log` (2 slots fail on the old test). The value of the fix is that the
id is now compared and asserted **by itself**, so that detection no longer depends on the revision
feature, and the project boundary - which no slot in the file checked at all - is covered.

## Fix (test only; no product code changed)

`tests/src/core/ClipSerialisationTest.cpp`:

- `:141-146` `withoutJournallingIds()` now rewrites only
  `<journallingObject id="N"` - the clip element's `id` stays in the compared bytes.
- `:36-40` the file header says what the comparison actually does.
- `:284` and `:324`: each round-trip slot asserts the clip element's id **by value**
  (`QCOMPARE(element2.attribute("id").toInt(), clip->id())`) beside the byte comparison.
- `:337-364` new slot `aRestoredClipsStableIdIsWrittenBackOnTheNextSave` (element boundary): a fresh
  clip wears a different id, `restoreState()` hands the authored one back, and the next save writes
  it again - the exact inverse of the regression.
- `:683-703` new slot `aClipsStableIdSurvivesAProjectSaveAndReopen` (project boundary): the clip's id
  is set to 1000, the project is saved, the file states `id="1000"`, and the clip that comes back
  from `Song::loadProject()` answers with 1000. 1000 is a value the loader cannot re-derive: a load
  resets the counter (`src/core/Song.cpp:2188`, `ProjectIds::reset()` + `beginLoad()`), so a
  one-clip document would otherwise come back with a small number. The slot is last in the class on
  purpose; it leaves its own project loaded.

Sibling kept consistent (the same copy-pasted helper):

- `tests/src/core/ClipWarpPersistenceTest.cpp:117-128` same journalling-only normalisation, and its
  two comparison slots (`:196`, `:237`) assert the clip element's id by value.

Registration: both files are already listed in `tests/fork-sources.txt`
(`tests/src/core/ClipSerialisationTest.cpp` at line 2848), so no list file changed. No header, no
command, no product file: `git diff --stat` is two test files.

## Test matrix (step 3)

| Path | Where it is proven |
|---|---|
| Normal round trip, element boundary | `untrimmedClipSerialisesExactlyAsBefore`, `trimmedWindowRoundTrips`, `aRestoredClipsStableIdIsWrittenBackOnTheNextSave` |
| Normal round trip, project boundary | `aClipsStableIdSurvivesAProjectSaveAndReopen`; `wholeProjectWithAWindowRoundTrips` (window values, unchanged) |
| Failure (the finding's regression: restore drops the id) | RED run: 4 slots fail, including `restored->id()` 14 vs 12 and `reloaded->id()` 42 vs 1000 (log `test-8-red.log`) |
| Exhaustion | not applicable: the stable id is a per-project counter with no cap, and the assertions compare equality, not a bound. `ProjectIds` saturation is covered by the existing `StableTrackIdsTest`/`control-stable-ids*.py`, untouched here |
| Reconfiguration (legacy element with no `id`) | unchanged product code; `Clip::restoreState()`'s `noteLoadAssignment()` branch (`src/core/Clip.cpp:234-236`) is untouched, and `Song::loadProject`'s id-less clip path (`src/core/Song.cpp:2344-2346`) with `ids_assigned` is covered end to end by `tests/control-stable-ids.py` |
| Audio thread | no product code changed; no allocation, lock, log or signal added to any render path; the only edits are in QtTest sources |
| Supported platforms | `QDomDocument`, `QRegularExpression`, `QString` and QtTest only - no Qt-6-only API, no `windows.h` name, no `std::filesystem`, no absolute POSIX path assertion |

## Determinism (no timing, no sleeps)

The slots use only fixed injected values and the engine's own synchronous calls: a generated WAV of
`kRate * kSeconds` frames, `setSampleStartFrame`/`setSamplePlayLength` frame numbers, `setId(1000)`,
and `Song::saveProjectFile`/`loadProject` on a `QTemporaryDir`. No `QTest::qWait`, no clock, no
thread, no socket. Ids are compared for equality against values the test authored.

## Commands and their EXIT codes (all logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/2721.r1/logs`)

| # | Command | Exit |
|---|---|---|
| 1 | `cmake --build build --target ClipSerialisationTest -j4` (baseline, before any edit) | 0 (`build-1-baseline.log`) |
| 2 | `ctest -R '^ClipSerialisationTest$' --output-on-failure` (baseline, unmodified test) | 0 (`test-1-baseline.log`) |
| 3 | build + test after the first cut of the hardened test | 8 (`test-2-hardened.log`) - intermediate: the project-boundary slot was not last, so `wholeProjectWithAWindowRoundTrips`' `firstSampleClip()` found that slot's clip. Moved the slot to the end of the class |
| 4 | `cmake --build ... -j4` then `ctest -R '^ClipSerialisationTest$'` (hardened test, product untouched) | 0 and 0 (`build-3-hardened.log`, `test-3-hardened.log`) |
| 5 | `./build/tests/ClipSerialisationTest` (per-slot evidence) | 0, "Totals: 14 passed" (`test-4-slots.log`) |
| 6 | mutant of the named regression (`git diff -- src/core/Clip.cpp > logs/mutant.patch`: `setId(id)` -> `(void)id`), build, `ctest` with the **old** test | 0 and 8 (`build-4-mutant-oldtest.log`, `test-5-mutant-oldtest.log`) - the RED nuance above |
| 7 | same mutant, build, `ctest` with the **new** test | 0 and 8 (`build-5-red.log`, `test-6-red-mutant-newtest.log`) |
| 8 | same mutant, first `kAuthoredId` cut | build 2 (`build-6-red.log`, `clipId` not declared in the new slot) and `test-7-red.log` re-ran the stale binary - recorded, not used as evidence |
| 9 | same mutant, build, `ctest` with the final new test | 0 and **8** (`build-7-red.log`, `test-8-red.log`): 4 slots fail |
| 10 | `git apply -R logs/mutant.patch` | 0 |
| 11 | build, `ctest` (product restored, new test) | 0 and **0** (`build-8-green.log`, `test-9-green.log`) |
| 12 | build both test targets, `ctest -R '^(ClipSerialisationTest\|ClipWarpPersistenceTest)$'` (family, sibling included) | 0 and 0 (`build-9-family.log`, `test-10-family.log`) |
| 13 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, all eight rows PASS (`gates-1.log`) |

The mutant is the finding's own regression, applied to the product and reverted before the commit;
the tree committed here contains no product change (`git diff --stat` names the two test files).

## Gates

```
feature-check kads-2721 (base 8e48d6bd3, 2 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Both new slots measure CCN 1 (`lizard`), well under the target of 10; neither file is new, so the
file-length ratchet does not move.

## Self-check

**1. The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
This fix is test-only - the product already preserved the id - so the negative control is the
regression the finding names, injected into `src/core/Clip.cpp` (`setId(id)` -> `(void)id`) and
reverted with `git apply -R` before committing. With it: `ctest -R '^ClipSerialisationTest$'` =
**8**, 4 slots fail (`test-8-red.log`):
`aRestoredClipsStableIdIsWrittenBackOnTheNextSave` (`restored->id()` 14 vs 12),
`aClipsStableIdSurvivesAProjectSaveAndReopen` (`reloaded->id()` 42 vs 1000), plus the two hardened
round-trip slots. Without it: **0** (`test-9-green.log`), and the family run **0**
(`test-10-family.log`). Full command list with every exit code above, including the two intermediate
builds that failed for their own reasons (rows 3, 8).

**2. The test is deterministic.** No wall clock, no sleeps, no threads, no sockets: the slots inject
`setSampleStartFrame`/`setSamplePlayLength` frame values, `setId(1000)`, and use
`Song::saveProjectFile`/`Song::loadProject` against a `QTemporaryDir`; the WAV is generated from a
fixed formula. Assertions compare ids for equality with values the test authored.

**3. The fix is at the cause and complete.** The cause is the helper's regex, and it now matches only
the journalling child. Every use of it was checked: two slots in
`ClipSerialisationTest.cpp` (`:285`, `:326`) and two in the sibling `ClipWarpPersistenceTest.cpp`
(`:196`, `:237`); the sibling's own copy of the helper was changed the same way, and that test was
rebuilt and re-run (row 12, exit 0). No other file defines or calls a `withoutJournallingIds`-style
normaliser (`grep` over `tests/`: two definitions, both fixed).

**4. No collateral damage.** No product file changed, so old projects load and render exactly as
before; the clip's legacy (id-less element) path `Clip::restoreState()`/`Song::loadProject` is
untouched. The assertions narrow nothing: they add equality checks on a value the product already
writes, and no limit, validator or command was added. The engine-level id behaviour stays covered by
`control-stable-ids.py` / `control-stable-ids-slice2.py`, unmodified.

**5. Code and contract for the "not real" direction.** Not claimed: the verdict is REAL. The
counter-evidence I did measure - the revision pair currently absorbs an id-only drift
(`src/core/ProjectIds.cpp:133-170`, `:336-351`) - is reported above rather than hidden, and it is
why the RED run has a nuance the finding did not state.

## Other findings (not fixed here)

- `tests/src/core/ClipWarpPersistenceTest.cpp` carried the same masked helper. Fixed in this commit
  as the sibling of the changed file (see above) - listed here so the extra test file is explained.
- `ProjectIds::writeRevision` (`src/core/ProjectIds.cpp:336`) is a second detector of an id drift,
  through the `rev`/`writer` attributes. That is not a defect; it is the reason the mask was latent.
