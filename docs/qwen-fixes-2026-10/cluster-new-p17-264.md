FIXED

new-p17-264: FIXED — `automation.ramp_get` counts cleared automation as active

## Verdict evidence (REAL, fixed at the cause)

- `automation.clear` empties the clip but leaves it bound to the model:
  `src/core/ControlCommandsAutomationEdit.cpp:156-158` ("clear() empties the time
  map; the clip stays bound to the model"), `clip->clear()` at line 158.
- Before the fix, `automationRampGet` enumerated every bound clip's `objects()`
  (`src/core/ControlCommandsAutomationRamp.cpp`, loop over `clip->objects()`)
  with no `hasAutomation()` check, so a cleared clip still appeared in
  `parameters` and still bumped `count` / `sample_accurate_count` /
  `live_ramp_count`. RED run proves it: after `automation.clear`,
  `automation.ramp_get` still reported the parameter as `"sample"`
  (logs/test-1-red.log).
- Every sibling reader already treats an empty clip as not automated, and the
  fix applies the same test:
  - `automation.ramp_set` refuses an empty clip with a typed `Refused`
    (`src/core/ControlCommandsAutomationRamp.cpp:183-189`).
  - `automationParameterJson` reports `automated` only when
    `clip != nullptr && clip->hasAutomation()`
    (`src/core/ControlAutomationSupport.cpp:434`).
  - `Song::buildAutomationRamps` publishes no ramp for an empty clip
    (`src/core/Song.cpp:1715-1717`).
  - Controller-convert candidates likewise require `hasAutomation()`
    (`src/core/ControlCommandsControllerConvert.cpp:132`).

## Fix

Skip any automation clip with no points before enumerating its objects.
Round 1 did this with an inline `if (!clip->hasAutomation()) { continue; }`
inside `automationRampGet`, which raised that function's CCN 12 → 13 and was
sent back by the external check (ratchet regression; baseline must not be
re-anchored). Round 2 splits the function instead, same file, no behaviour
change beyond the same skip:

- `usableRampClip` (`src/core/ControlCommandsAutomationRamp.cpp:248-252`, CCN 3):
  returns the clip only when it is an `AutomationClip` holding points
  (`clip != nullptr && clip->hasAutomation()`); a cleared clip yields nullptr.
- `appendRampEntriesForClip` (`:257-277`, CCN 9): the former per-object loop
  (addressability, track filter, block-mode trim, counts, entry append),
  unchanged apart from accumulating into a `RampGetState` (`:233-239`).
- `automationRampGet` (`:315-339`, CCN 4, was 13 with the inline guard, 12 on
  the base): thin enumeration over `control::automationTracks()`, calling the
  two helpers above. Lizard measured these values this session
  (r2/logs/complexity-1.log: gate PASS, no REGRESSION line for this file;
  `tests/complexity-baseline.tsv` untouched — the gate merely notes the
  grandfathered entry is now dead weight).

Consequences, all intended and consistent with the siblings above: a cleared
clip contributes no `parameters` entry, no `count`, no
`sample_accurate_count`, no `live_ramp_count`, and no
`unaddressable_object_count` (an empty clip has no mode to report). No schema
change, no new control command, no audio-thread change (control-thread read
path only), no save-format change: a clip that still has points is reported
exactly as before, and undoing `automation.clear` restores both the points and
the entry (pinned by the test).

## Regression test

`tests/src/core/SampleAccurateAutomationTest.cpp`:
- new helper `reportedInMode(parameterId, mode)` (after `reportedMode`),
- new slot `clearedAutomationIsNotReportedByRampGet`: writes a curve through
  `automation.add_point`, sets sample mode via `automation.ramp_set`, records
  `count`/`sample_accurate_count`, clears via `automation.clear`, asserts the
  clip is bound but empty (`existingAutomationClip` non-null, `!hasAutomation()`),
  asserts the cleared clip's sample entry is gone and both counts drop by
  exactly one, then `control.undo` restores points and the sample entry.
  No sleeps, no wall-clock, no rendering involved in the new assertions.

Fixture note (found by a temporary diagnostic dump, logs/test-3-diag.log):
by the time this slot runs, the shared rack fixture also holds a second,
block-mode clip with 13 points bound to the same Gain parameter
(`mode=block track=trk-12 points=13`). That clip still has points, so
`ramp_get` rightly still reports it; the assertions therefore pin the cleared
clip's own (sample) entry and the count deltas rather than the parameter's
total absence. The first version of the test asserted total absence and
failed against the fix for exactly this reason (logs/test-2-green.log);
the assertions were corrected to the precise claim above — the test was not
weakened to pass vacuously: without the product fix it still fails
(logs/test-5-red4b.log).

## Commands run (exit codes; logs in the run log folder)

- RED build: `cmake --build build --target SampleAccurateAutomationTest -j4`
  → EXIT=0 (logs/build-1-red.log)
- RED test: `ctest -R SampleAccurateAutomationTest --output-on-failure`
  (from build/tests) → EXIT=8 (logs/test-1-red.log; 19 passed, 1 failed —
  `clearedAutomationIsNotReportedByRampGet`: Actual `"sample"`, Expected
  `"<absent>"` at the pre-correction assertion)
- GREEN build: same cmake command → EXIT=0 (logs/build-2-green.log)
- GREEN test (pre-correction assertions): ctest → EXIT=8
  (logs/test-2-green.log; Actual `"block"` — the fixture's second clip)
- Diagnostic build/test: EXIT=0 / EXIT=8 (logs/build-3-diag.log,
  logs/test-3-diag.log; dump line `mode=block clip=... track=trk-12 points=13`)
- GREEN build/test (corrected assertions): EXIT=0 / EXIT=0
  (logs/build-4-green.log, logs/test-4-green.log)
- 4b prove-it-catches-the-bug:
  - `git diff -- src/core/ControlCommandsAutomationRamp.cpp > .../logs/fix.patch` → EXIT=0
  - `git apply -R .../logs/fix.patch` → EXIT=0
  - rebuild → EXIT=0 (logs/build-5-red4b.log)
  - `ctest -R SampleAccurateAutomationTest --output-on-failure` → EXIT=8
    (logs/test-5-red4b.log; 19 passed, 1 failed:
    `'!reportedInMode(gain.id(), "sample")' returned FALSE. (the cleared clip
    is still reported by automation.ramp_get)`)
  - `git apply .../logs/fix.patch` → EXIT=0
  - rebuild → EXIT=0 (logs/build-6-green4b.log)
  - ctest → EXIT=0 (logs/test-6-green4b.log)
- Full binary: `cmake --build build --target zene -j4` → EXIT=0
  (logs/build-7-zene.log)
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  → EXIT=0 (logs/feature-check-1.log; all 8 rows PASS, RESULT: PASS)

Round-2 commands (log folder `new-p17-264.r2/logs`; round-1 logs above are in
`new-p17-264.r1/logs`). Round 2 changes only
`src/core/ControlCommandsAutomationRamp.cpp` (the split above); the test file
is unchanged from round 1.

- Build: `cmake --build build --target SampleAccurateAutomationTest -j4`
  → EXIT=0 (r2/logs/build-1-green.log)
- Test: `ctest -R SampleAccurateAutomationTest --output-on-failure`
  (from build/tests) → EXIT=0 (r2/logs/test-1-green.log)
- 4b (patch taken against the pre-fix base `82f94f241d`, since HEAD already
  held round 1's fix):
  `git diff 82f94f241d -- src/core/ControlCommandsAutomationRamp.cpp > r2/logs/fix.patch` → EXIT=0;
  `git apply -R r2/logs/fix.patch` → EXIT=0; rebuild → EXIT=0
  (r2/logs/build-2-red4b.log); ctest → EXIT=8 (r2/logs/test-2-red4b.log;
  19 passed, 1 failed: `'!reportedInMode(gain.id(), "sample")' returned FALSE`);
  `git apply r2/logs/fix.patch` → EXIT=0; rebuild → EXIT=0
  (r2/logs/build-3-green4b.log); ctest → EXIT=0 (r2/logs/test-3-green4b.log)
- Full binary: `cmake --build build --target zene -j4` → EXIT=0
  (r2/logs/build-4-zene.log)
- Complexity gate (the round-1 rejection):
  `bash tests/complexity-gate.sh --check` → EXIT=0
  (r2/logs/complexity-1.log; `PASS (check mode: no regressions; baseline not
  written)`, plus the informational `improved: ... automationRampGet ... is
  no longer over CCN 10` note — baseline file unchanged).
  `--scope all` → EXIT=1 with 213 pre-existing train-wide regressions in
  unrelated files (r2/logs/complexity-2-all.log); for
  `ControlCommandsAutomationRamp.cpp` it contains only the same `improved:`
  note and no REGRESSION line.
- Gates: `feature_check.py` → EXIT=0 (r2/logs/feature-check-1.log; all 8 rows
  PASS, RESULT: PASS)

## Self-check

- RED/GREEN: test fails without the product change (EXIT=8, both the initial
  RED and the 4b reverse-patch run) and passes with it (EXIT=0); the whole
  `SampleAccurateAutomationTest` family passes (ctest run above covers all
  20 slots, including the 19 pre-existing ones).
- Deterministic: the new slot drives only control commands and asserts on
  returned JSON + clip state; no sleeps, renders, or wall-clock timing.
- Cause/complete: fix is the missing `hasAutomation()` guard in the one
  enumeration that lacked it; `ramp_set`, `automationParameterJson`,
  `Song::buildAutomationRamps`, and controller-convert candidates were
  checked and already apply the same predicate. No other clip enumeration
  reports automated parameters this way (`clip->objects()` callers checked).
- Sibling commands (submit-check ASK list), each checked in source:
  `automation.ramp_set` refuses an empty clip (`ControlCommandsAutomationRamp.cpp:183-189`) — consistent;
  `automation.ramp_get` is the fixed command;
  `automation.clear` itself refuses a clip with no points (`ControlCommandsAutomationEdit.cpp:148-152`) — consistent;
  `automation.add_point` writes into the existing (possibly empty) clip via
  `automationClipForEdit` (`ControlCommandsAutomationEdit.cpp:86-94`) — unaffected, and after it the clip has points so `ramp_get` reports it again;
  `automation.move_point` requires the named point to exist in the time map
  (`ControlCommandsAutomationTools.cpp:187-190`) — consistent;
  `automation.draw_shape` draws into an editable clip (`ControlCommandsAutomationLanes.cpp:141-163`) — writes points, unaffected;
  `automation.add_trim` / `automation.lane_add` create a new lane clip
  (`ControlCommandsAutomationLanes.cpp:100-111`, registration :290-294) — structural creation, unaffected;
  `automation.lanes_set_collapsed` toggles the owner track's fold flag only
  (`ControlCommandsAutomationLanes.cpp:244-268`) — no points involved;
  `automation.last_touched` names the last touched model
  (`ControlCommandsAutomationLanes.cpp:227-237`) — no clip points involved;
  `automation.get_state` counts a parameter automated only via
  `automationParameterJson`'s `hasAutomation()` test
  (`ControlCommandsAutomation.cpp:66-76` + `ControlAutomationSupport.cpp:434`) — consistent, now agrees with `ramp_get`;
  `automation.mode_set` sets the model's runtime automation mode, no clip
  required (`ControlCommandsAutomation.cpp:157-213`) — unaffected;
  `automation.record_mode_set` toggles the clip's record flag
  (`ControlCommandsAutomation.cpp:223-277`) — flag on the clip, not a curve report; unaffected;
  `automation.editor_mode` is the automation editor's GUI edit mode
  (`src/gui/ControlCommandsAutomationMode.cpp:90`) — no points involved;
  `automation.latency_compensation` is the global latency-compensation toggle
  (`src/core/ControlCommandsW3Engine.cpp:281`) — unaffected.
- ALREADY-FIXED/FALSE-POSITIVE question: not applicable — verdict is FIXED
  (real bug, evidence above); no already-fixed/false-positive claim is made.
- Collateral: clips with points are reported byte-identically (same fields,
  same counts); no schema, snapshot, save-format, undo, or audio-thread
  behaviour changes. Empty clips were already inert in the engine and
  already refused by `ramp_set`, so no legitimate caller can depend on
  `ramp_get` listing them.
- Realtime/undo/commands: change is on the control thread read path only;
  no allocation/lock/log added to any audio path; no control command added
  (snapshot canary unmoved); undo behaviour untouched (and exercised).
- Registration/gates: no new files; both changed files were already
  registered; `feature_check.py` exits 0 with all rows PASS (above).
- Complexity ratchet (round-2 rejection): `automationRampGet` CCN is now 4 by
  lizard (base 12, round-1 inline guard 13); the two new helpers are CCN 3
  (`usableRampClip`) and 9 (`appendRampEntriesForClip`), both ≤ 10.
  `bash tests/complexity-gate.sh --check` exits 0 with no REGRESSION line for
  this file (r2/logs/complexity-1.log). `tests/complexity-baseline.tsv` was
  not edited or re-anchored; the gate's only note is that the grandfathered
  `automationRampGet` entry is now dead weight, left in place deliberately.
  The split is behaviour-preserving: same enumeration order, same filters,
  same counts (the round-1 test passes unchanged, and fails again when the
  product patch is reverted to the base, r2 4b above).

## Other findings

- None within scope. (The fixture's second block-mode clip bound to the same
  Gain parameter is pre-existing shared-fixture state, noted above; it is
  reported correctly and was not changed.)
