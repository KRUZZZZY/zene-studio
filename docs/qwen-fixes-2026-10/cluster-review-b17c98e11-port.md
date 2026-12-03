FIXED

# Cluster review-b17c98e11-port: over-cap project markers lost with only a console warning

## Decision: REAL

`ProjectMarkers::load` (src/core/ProjectMarkers.cpp, the loop before line 241) keeps at most
`ProjectMarkers::MaxMarkers` (512, include/ProjectMarkers.h:60) markers. Commit b17c98e11b
("a marker list over the 512 cap is dropped in silence") only added a `qWarning`. A `qWarning`
goes to stderr, so a user who loads a project with 513 markers still gets 512 with nothing in
the UI, and the next save writes the smaller list. The loss was still silent to the user.

The codebase already reports this kind of over-cap loss to the user: the warp-marker loader at
src/core/Clip.cpp:793-798 sends the same "N found, this build keeps M, the rest will not be
saved again" loss through `Song::collectError` (src/core/Song.cpp:3168). That is the load-error
report the user sees after a project loads. Project markers are loaded inside
`Song::loadProject` through the ProjectSection registry (src/core/SongSections.cpp:191-196),
after `clearErrors()` (src/core/Song.cpp:2125), so that report is in scope here.

## Fix

src/core/ProjectMarkers.cpp:
- `reportMarkersLeftOut` (line 103) keeps the existing `qWarning` and now also calls
  `Engine::getSong()->collectError(...)` with the number found, the cap and the number left
  out. The call is null-guarded.
- `markerElementCount` (line 88) counts only the direct `<marker>` children, which are the
  elements `load()` reads. The old `elementsByTagName` call also counted nested descendants, so
  the reported number left out could have been wrong.
- `load()` calls both at line 241. The cap is unchanged: an over-long list is still repaired,
  not refused. Lists at or under the cap report nothing, so existing projects load exactly as
  before.

Scope: this runs only on the UI-thread load path, never on the audio thread. There are no new
commands and no undo change. Both files are fork files and are already registered
(tests/fork-sources.txt:2188 and :2944).

## Regression tests (tests/src/core/ProjectMarkersTest.cpp)
- `aMarkerListOverTheCapIsReportedToTheUser` loads 513 markers and checks three things: 512
  are kept, `Song::hasErrors()` is true, and `errorSummary()` names both 513 and 512.
- `aMarkerListAtTheCapReportsNothing` is the boundary case: 512 markers load with no error
  reported.

## Commands and EXIT codes (logs in ~/.config/kads/zene/state/runs/review-b17c98e11-port.r6/logs)
RED, test written before the fix:
- `cmake --build build --target ProjectMarkersTest -j4 > 01-build-red.log 2>&1` gave EXIT=0
- `cd build/tests && ctest -R '^ProjectMarkersTest$' --output-on-failure > 02-test-red.log 2>&1`
  gave EXIT=8. The failure was
  `FAIL! aMarkerListOverTheCapIsReportedToTheUser() 'Engine::getSong()->hasErrors()' returned FALSE`.

GREEN:
- `cmake --build build --target zene ProjectMarkersTest -j4 > 03-build-green.log 2>&1` gave EXIT=0
- `cd build/tests && ctest -R 'ProjectMarkers' --output-on-failure > 04-test-green.log 2>&1`
  gave EXIT=0 (100% tests passed out of 1).

Step 4b, proving the test catches the bug:
- `git diff -- src/core/ProjectMarkers.cpp > logs/fix.patch && git apply -R logs/fix.patch` gave EXIT=0
- `cmake --build build --target ProjectMarkersTest -j4 > 05-build-reverted.log` gave EXIT=0
- `ctest -R '^ProjectMarkersTest$' --output-on-failure > 06-test-reverted.log` gave **EXIT=8**:
  13 passed and 1 failed, the failure being `aMarkerListOverTheCapIsReportedToTheUser`.
- `git apply logs/fix.patch` gave EXIT=0
- `cmake --build build --target zene ProjectMarkersTest -j4 > 07-build-reapplied.log` gave EXIT=0
- `ctest -R '^ProjectMarkersTest$' --output-on-failure > 08-test-reapplied.log` gave **EXIT=0**.

Gates:
- `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > 09-feature-check.log 2>&1`
  gave **EXIT=1. The step was BLOCKED; the gates did not fail.** The script's own baseline
  checkout was refused by the lane guard, so no PASS/FAIL table was produced:
  `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane`
  followed by `CalledProcessError ... returned non-zero exit status 97`. The brief says a
  refused command is reported, not worked around, so the gates are unverified this session.
  Manual checks: the new functions are straight-line or a single loop (CCN 1-2). File lengths
  are 261 lines for src/core/ProjectMarkers.cpp and 470 for tests/src/core/ProjectMarkersTest.cpp,
  both under 500. Registration was already present.

Delegation: Sonnet wrote the two regression tests and ran the RED build and test (logs 01-02).
Haiku ran the GREEN build and test and the step 4b revert/reapply sequence (logs 03-08). I wrote
the product fix (about 30 lines in one file), reviewed both diffs, ran the gate and wrote this
report. DeepSeek was not needed.

## Self-check
- Verdict backed by evidence: yes. RED gave EXIT=8 (06-test-reverted.log) and GREEN gave
  EXIT=0 (08-test-reapplied.log).
- Callers and siblings: `ProjectMarkers::load` has one product caller,
  src/core/SongSections.cpp:195. The sibling warp loader (Clip.cpp:793) already uses
  collectError, and this fix matches it.
- Collateral: none at or under the cap. The `qWarning` stays, so the older test
  `aMarkerListOverTheCapIsReportedNotSilentlyTruncated` is unchanged and still passes.
- Realtime and undo: load runs on the UI thread only; there is no new command and no undo change.
- Deterministic: yes. The test builds the `<markers>` element in memory (`markersElement`, with
  513 or 512 specs), calls `ProjectMarkers::load` directly and reads `Song::errorSummary()`.
  It has no clock, no sleeps, no threads and no files.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable. The verdict is REAL, and the code shown
  above is the cause: before this fix, the only report was a stderr `qWarning`.
- Gates: BLOCKED by the lane guard, as described above. `submit_check.py`
  (logs/10-submit-check.log, EXIT=1) lists `FAIL gates (feature_check.py)` as its only FAIL.
  It fails because feature_check.py cannot run in this lane, not because a gate found anything.
  Every other submit_check item is PASS.

## Other findings
- feature_check.py checks out its baseline tree with `git checkout`, which the lane guard
  refuses, so this lane cannot run the gate.
