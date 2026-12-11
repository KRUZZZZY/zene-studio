FIXED

# Cluster new-p14-351 — chosen icons on pattern-store tracks are not saved

## Verdict and evidence

REAL, fixed. Before the fix, `src/core/TrackLooks.cpp:41-44` (historical
numbering) defined the only existence check as

```cpp
bool songHasTrack(int id)
{
	return Engine::getSong() != nullptr && Engine::getSong()->findTrackById(id) != nullptr;
}
```

and both gates on writing used it: `shouldPersist()` (then lines 74-81) and
`save()` (then lines 83-95) skipped every icon whose id was not a Song-container
track. A pattern-store track therefore never satisfied either gate.

That the icon is nonetheless meaningful for a pattern-store track is visible in
the display and load paths, which are shared and container-agnostic:

- `src/gui/tracks/PatternTrackView.cpp:46` creates the same
  `TrackLabelButton` the song editor uses.
- `src/gui/tracks/TrackLabelButton.cpp:226` asks `applyTrackIcon` for the
  track's chosen icon, and `src/gui/TrackIcons.cpp:62` reads it back from
  `TrackLooks::instance().icon(track->id())` for any track.
- `TrackLooks::load` (now `src/core/TrackLooks.cpp:101-113`) accepts an icon
  for any numeric track id, with no container check.

So an icon loaded from (or set on) a pattern-store track displays in its
header, then a save dropped it and a reopen lost it — exactly the finding.
The sibling section `TrackKeyNames` already encodes the correct contract at
`src/core/TrackKeyNames.cpp:42-46`: a track exists if it is in the Song **or**
the pattern store.

## The fix

`src/core/TrackLooks.cpp` only (plus the regression test and its registration):

- `src/core/TrackLooks.cpp:44-48`: `songHasTrack` becomes `trackExists`, which
  also accepts `Engine::patternStore()->findTrackById(id)`, each container
  null-checked (this keeps the old null guard and adds the same guard for the
  pattern store, rather than copying `TrackKeyNames`' unchecked
  `Engine::getSong()` dereference).
- Both call sites go through it: `shouldPersist()` at
  `src/core/TrackLooks.cpp:82` and `save()` at `src/core/TrackLooks.cpp:92`.

Deleted/never-existing tracks are still excluded: the check is existence in
either live container, so an undo-restored track still resolves after the undo,
and a ghost id is still never written. `load()`, the on-disk `<track-looks>`
format, and `setIcon` are unchanged, so old projects load and re-save exactly
as before (byte-for-byte when no live track has an icon).

## Regression test

New `tests/src/core/TrackLooksPatternStoreTest.cpp` (deterministic; no timing,
no sleeps):

- `aPatternStoreTracksIconIsSaved`: creates a track only in the pattern store
  (asserts `Engine::getSong()->findTrackById(id) == nullptr`), sets icon
  `"drums"`, and asserts `shouldPersist()`, that `save()` writes it, and that
  `clear()` + `load()` of the saved element brings it back.
- `aSongTracksIconIsSavedAndAGhostTracksIconIsNot`: a song track's icon still
  saves, an icon for an id in neither container is not written, and that ghost
  alone does not make `shouldPersist()` true (no collateral change).

Registered in `tests/CMakeLists.txt` beside `TrackKeyNamesLoadTest`, in
`tests/fork-sources.txt` and `tests/all-sources.txt`, with the CMakeLists
reason in `tests/upstream-modifications.txt`.

## Evidence (commands and EXIT codes)

LOGS = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-351.r1/logs`
(all paths below are that folder unless stated).

| Step | Command | EXIT |
|---|---|---|
| RED build (test added, product code untouched; first attempt hit the not-yet-regenerated build tree, `build-1.log`) | `cmake --build build --target TrackLooksPatternStoreTest -j4 > LOGS/build-4.log 2>&1` | 0 |
| RED run (unfixed code) | `ctest -R TrackLooksPatternStoreTest --output-on-failure > LOGS/test-1.log 2>&1` (from `build/tests`) | 8 |
| GREEN build | `cmake --build build --target TrackLooksPatternStoreTest -j4 > LOGS/build-5.log 2>&1` | 0 |
| GREEN run | `ctest -R TrackLooksPatternStoreTest --output-on-failure > LOGS/test-2.log 2>&1` (from `build/tests`) | 0 |
| Family build (incl. `zene`) | `cmake --build build --target CustomAccessTest TrackIconsLevelBarTest TrackKeyNamesLoadTest zene -j4 > LOGS/build-6.log 2>&1` | 0 |
| Family run | `ctest -R "TrackLooksPatternStoreTest\|TrackKeyNamesLoadTest\|CustomAccessTest\|TrackIconsLevelBarTest" --output-on-failure > LOGS/test-3.log 2>&1` (from `build/tests`) | 0 (4/4 passed) |
| 4b: strip fix | `git diff -- src/core/TrackLooks.cpp > LOGS/fix.patch && git apply -R LOGS/fix.patch` | 0 |
| 4b: rebuild without fix | `cmake --build build --target TrackLooksPatternStoreTest -j4 > LOGS/build-7.log 2>&1` | 0 |
| 4b: run without fix | `ctest -R TrackLooksPatternStoreTest --output-on-failure > LOGS/test-4.log 2>&1` (from `build/tests`) | 8 |
| 4b: reapply fix | `git apply LOGS/fix.patch` | 0 |
| 4b: rebuild with fix | `cmake --build build --target TrackLooksPatternStoreTest -j4 > LOGS/build-8.log 2>&1` | 0 |
| 4b: run with fix | `ctest -R TrackLooksPatternStoreTest --output-on-failure > LOGS/test-5.log 2>&1` (from `build/tests`) | 0 |
| Rebuild `zene` with fix reapplied | `cmake --build build --target zene -j4 > LOGS/build-9.log 2>&1` | 0 |
| Gates, first run (new test still untracked, so the `git ls-files` recipe in `tests/all-sources.txt` did not derive it) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gate-1.log 2>&1` | 1 |
| Gates, after `git add` of the new test | same command, `> LOGS/gate-2.log 2>&1` | 0 |
| Gates, rerun after committing (7 files incl. this report) | same command, `> LOGS/gate-3.log 2>&1` | 0 |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-351 > LOGS/submit-1.log 2>&1` | 0 (`RESULT: PASS - submit`; its ASK items are answered in Self-check above) |

RED failing assertion (`test-1.log`, and again in `test-4.log` with the fix
reverted), while the song/ghost control slot passed:

```
FAIL!  : TrackLooksPatternStoreTest::aPatternStoreTracksIconIsSaved() 'TrackLooks::instance().shouldPersist()' returned FALSE. ()
   Loc: [../../tests/src/core/TrackLooksPatternStoreTest.cpp(115)]
```

Gate table (`gate-2.log`), all PASS: `fork-sources`, `all-sources-reproduce`,
`no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`,
`complexity` (no new item in your files), `file-length` (no new item in your
files); `RESULT: PASS`, EXIT=0.

## Files committed

- `src/core/TrackLooks.cpp` — the fix (already registered in
  `tests/fork-sources.txt` / `tests/all-sources.txt`).
- `tests/src/core/TrackLooksPatternStoreTest.cpp` — new regression test.
- `tests/CMakeLists.txt` — registers the test (reason in
  `tests/upstream-modifications.txt`).
- `tests/fork-sources.txt`, `tests/all-sources.txt` — registration.
- `tests/upstream-modifications.txt` — reason for the CMakeLists change.
- `docs/qwen-fixes-2026-10/cluster-new-p14-351.md` — this report.

## Self-check

- Regression test catches the bug: with the product fix reverted
  (`git apply -R fix.patch`, rebuilt) the test fails — `test-4.log`, EXIT=8,
  `shouldPersist() returned FALSE` in
  `TrackLooksPatternStoreTest::aPatternStoreTracksIconIsSaved`; with the fix
  applied (rebuilt) it passes — `test-5.log`, EXIT=0. Same pair originally:
  RED `test-1.log` EXIT=8, GREEN `test-2.log` EXIT=0.
- Deterministic: the test drives the public `TrackLooks::setIcon` /
  `shouldPersist` / `save` / `load` seam directly against the in-memory
  Engine containers and a `QDomDocument`; track creation is synchronous.
  No wall-clock timing, `qWait`, sleeps, timers, threads or network; the only
  inputs are the fixed icon names (`"drums"`, `"guitar"`, `"ghost-icon"`) and
  a ghost id derived as highest live id + 100000.
- Cause and completeness: the only callers of the old `songHasTrack` were
  `shouldPersist()` and `save()` in the same file, and both now go through
  `trackExists` (TrackLooks.cpp:82 and :92), so the existence check and the
  save walk cannot disagree. Siblings examined: `TrackKeyNames` (already
  pattern-store aware; the model for this fix), `TrackVersions` and
  `TrackSpacers` (same Song-only pattern — see Other findings, left for a
  follow-up with its own evidence). The display caller
  (`TrackIcons.cpp:62` via `TrackLabelButton`) and `load()` needed no change.
- No collateral damage: no limit was added — the existence check only widened
  from one container to both, and still excludes ids in neither (ghost slot
  of the new test). `load()` and the file format are untouched, so old
  projects load and re-save as before; `CustomAccessTest` (song-track icon
  save/load round trip, no-icon project writes no `<track-looks>`) passes in
  the family run.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable — verdict is FIXED
  on this branch, per the RED run above.
- Realtime: the changed code runs only inside `shouldPersist()`/`save()`
  (project save, UI thread). No allocation, lock, log or Qt call was added to
  any audio-thread path; `findTrackById` over the pattern store is the same
  walk `TrackKeyNames` already does at save time.
- Undo/commands: no command added, removed or changed; `track.set_icon` and
  its one-step undo are untouched, so the ControlCommandsSnapshot canary is
  unaffected. `CustomAccessTest::anIconIsSavedOnlyWhenSet` passes in the
  family run above.
- Old projects: `load()` and the `<track-looks>` format are unchanged; a
  project with no element still loads with no icons, and `shouldPersist()`
  is still false when no live track (either container) has an icon — the
  ghost slot of the new test and `CustomAccessTest` cover this.
- No skips: the new test contains no `QSKIP`/`QEXPECT_FAIL` or any other skip;
  both slots run and are reported in `test-2.log`/`test-5.log`.
- Registration/gates: see the gate table above (EXIT=0, all PASS, after the
  test file was staged so the `all-sources.txt` recipe derives it).
- GUI: the product change is `src/core/TrackLooks.cpp` only; no `src/gui`
  entry point changed, so no GUI harness/screenshot applies. The display path
  (`TrackIconsLevelBarTest`) was run as part of the family and passed.
- State-sequence: no file matching `Song*`/`*Record*`/`*Undo*`/`*Transport*`/
  `Take*`/`AudioEngine*` was changed, so no state-sequence artifact applies.

## Other findings

- The same Song-only existence pattern exists in two sibling sections,
  outside this finding's scope and not changed here: `TrackVersions`
  (`src/core/TrackVersions.cpp:46-49`, used by its `shouldPersist`/`save` at
  lines 119-147) and `TrackSpacers::live` (`src/core/TrackSpacers.cpp:55-64`).
  Whether pattern-store tracks are displayable/editable in those features
  needs its own evidence before widening them; proposed as a follow-up, not
  folded into this icon fix.
- Setting an icon *on* a pattern-store track via the command surface is a
  separate path: `control::resolveTrack`
  (`src/core/ControlEditSupport.cpp:133-164`) searches only the Song, so
  `track.set_icon` cannot address a pattern-store track id today (the same
  limitation exists for `key_names.*`). This fix keeps the round trip honest
  for icons that are present (loaded from a file or set through
  `TrackLooks::setIcon`); widening command resolution is a shared-helper
  change with much wider blast radius and is not part of this finding.
