FIXED

# Cluster new-p16-301-port: an invalid automation curve enum loads as Bend

Finding (Luna patrol): "Port: An invalid curve enum loads as Bend". Verdict: REAL,
fixed at the cause in `AutomationNode`.

## Evidence

- The enum is `AutomationNode::Curve { Clip, Hold, Linear, Smooth, Bend }`
  (`include/AutomationNode.h:159`), saved as an integer attribute only when not
  Clip (`saveCurve`, `src/core/AutomationNode.cpp:137-142`) and read back by
  `loadCurve` on project load (`AutomationClip::loadSettings`,
  `src/core/AutomationClip.cpp:1314`, after saving at `:1250`).
- The cause (pre-fix `loadCurve`, formerly `src/core/AutomationNode.cpp:136`):
  `std::clamp(value, 0, static_cast<int>(Curve::Bend))`. Any out-of-range value
  above 4 (5, 999, a future enumerator from a newer file) clamped onto 4, i.e.
  Bend, instead of falling back to the default. Bend is not a neutral fallback:
  `AutomationClip::valueAt` (`src/core/AutomationClip.cpp:927-932`) routes Bend
  to `bendValueAt` (an exponential segment), while Clip uses the clip's own
  progression. A corrupt or hand-edited `curve="999"` therefore silently
  reshaped the segment. Negative values clamped to Clip by accident.
- `AutomationNode::setCurve` also stored any cast enumerator unchecked, unlike
  its sibling `AutomationClip::setProgressionType`
  (`src/core/AutomationClip.cpp:253-265`), which validates before storing.

## Fix

`src/core/AutomationNode.cpp:121-148` (post-fix):

- `setCurve` now range-checks the enumerator: below Clip or above Bend falls
  back to `Curve::Clip` with bend 0. Valid values, including the Bend boundary
  and the existing bend clamp to -1..1, behave exactly as before.
- `loadCurve` no longer clamps; it parses the attribute (missing/garbage still
  parses to 0 = Clip, as before) and delegates to the validating `setCurve`, so
  the load path and every other caller share one guard.

Callers/siblings checked (all pass a `Curve` into the same `setCurve`):
`src/core/ControlCommandsAutomationLanes.cpp:221` (the `automation.set_curve`
command; an unknown name would arrive as `indexOf`'s -1 — the command's enum
schema at `:316` is validated before the handler, and the central guard now
covers it regardless), `src/core/AutomationClipTransforms.cpp:112,142,373`,
`src/core/ControlCommandsAutomationTools.cpp:140` and
`src/gui/editors/AutomationPointEdit.cpp:97` (all re-apply an existing node's
`curve()`/`bend()`, now guaranteed in range). No new control command, so the
ControlCommandsSnapshot canary is untouched. The change is a range check on an
int copy in load/edit paths: no allocation, locking, logging or waiting, and
nothing new on the audio thread (`valueAt` only reads the result under the
clip mutex as before). No header change, so no includer rebuilds beyond the
normal relink of `zene` and the test.

Registration: `src/core/AutomationNode.cpp` was already listed in
`tests/upstream-modifications.txt:1395`; that entry now also names this cluster.
No new product file, so `tests/fork-sources.txt` is unchanged.

## Regression test

`tests/src/core/AutomationThinTest.cpp`, `anInvalidCurveEnumLoadsAsClipNotBend`
(deterministic: synchronous DOM attribute writes, no timing/sleeps/races).
It covers:

- normal/boundary: `curve="4"` with `bend="0.5"` still loads as Bend/0.5;
  `setCurve(Bend, 2.f)` still clamps bend to 1.f; `setCurve(Hold)` unaffected;
- failure: `curve="5"`, `curve="999"` and `curve="-1"` load as Clip (bend 0),
  not Bend; a missing attribute (legacy node) still loads as Clip;
- sibling path: `setCurve(static_cast<Curve>(-1))` and `(999)` fall back to Clip;
- end-to-end load: a clip saved with Bend, its `<time curve="999">` tampered,
  restores as Clip and `valueAt(50)` follows the clip's Linear progression (50),
  not the Bend shape (< 50).

The test first lived in `AutomationLanesTest.cpp`; the file-length gate then
reported that file at 540 code lines (over 500). It was moved to
`AutomationThinTest.cpp` (the other existing automation-clip test file, which
already exercises a custom Hold segment) and re-proven RED/GREEN there. The
final RED/GREEN evidence below is for the Thin location.

Prerequisite found while running the family: `AutomationLanesTest` needs the
built `tripleoscillator` module (`LMMS_TEST_PLUGIN_DIR=build/plugins`); without
it 8 unrelated subtests fail with "Plugin not found". Building the
`tripleoscillator` target (log `build-2.log`, EXIT=0) makes the whole family
pass. No product code changed for this.

## Commands and exit codes

Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-301-port.r2/logs/`.
Builds ran from the worktree root; every `ctest` ran from `build/tests`.
Timeouts were 2700000 ms throughout.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| build plugin prerequisite | `cmake --build build --target tripleoscillator -j4 > .../build-2.log 2>&1` | build-2.log | 0 |
| RED (first location, AutomationLanesTest; only the new test failed, at the `curve="5"` check) | `ctest -R AutomationLanesTest --output-on-failure > .../test-2.log 2>&1` | test-2.log | 8 |
| GREEN (first location) | `ctest -R AutomationLanesTest --output-on-failure > .../test-3.log 2>&1` | test-3.log | 0 |
| gates, first attempt (test in AutomationLanesTest) | `python3 .../feature_check.py <worktree> > .../feature-check.log 2>&1` | feature-check.log | 1 — FAIL file-length: `AutomationLanesTest.cpp (540)` over 500 code lines; all other gates PASS |
| 4b revert proof | `git diff -- src/core/AutomationNode.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | fix.patch | 0 |
| 4b rebuild without fix | `cmake --build build --target AutomationThinTest -j4 > .../build-7.log 2>&1` | build-7.log | 0 |
| **4b RED: test must fail without the fix** | `ctest -R AutomationThinTest --output-on-failure > .../test-7.log 2>&1` | test-7.log | **8** — `FAIL! AutomationThinTest::anInvalidCurveEnumLoadsAsClipNotBend() Compared values are not the same`; the other 5 subtests pass |
| 4b restore fix | `git apply .../logs/fix.patch` | — | 0 |
| 4b rebuild with fix (+ zene, + sibling test binaries) | `cmake --build build --target AutomationThinTest AutomationLanesTest zene -j4 > .../build-8.log 2>&1` | build-8.log | 0 |
| sibling rebuild | `cmake --build build --target AutomationLaneChildrenTest AutomationWriteToEndTest -j4 > .../build-9.log 2>&1` | build-9.log | 0 |
| **4b GREEN: test must pass with the fix (whole family)** | `ctest -R 'AutomationThinTest\|AutomationLanesTest\|AutomationLaneChildrenTest\|AutomationWriteToEndTest' --output-on-failure > .../test-9.log 2>&1` | test-9.log | **0** — `100% tests passed out of 4` (AutomationLanesTest #352, AutomationLaneChildrenTest #353, AutomationWriteToEndTest #356, AutomationThinTest #357) |
| gates, final | `python3 .../feature_check.py <worktree> > .../feature-check-2.log 2>&1` | feature-check-2.log | **0** — all 8 gates PASS, `RESULT: PASS` |

## Self-check

Answers to the completion check's ASK items (`submit-check-1.log`, run before
this report existed; the remaining FAILs there were the not-yet-written report,
uncommitted tree and empty commit — all resolved by this commit):

1. **The regression test FAILS with the product change reverted and PASSES with
   it.** Yes. Reverted: `git apply -R fix.patch` (EXIT=0), rebuild EXIT=0,
   `ctest -R AutomationThinTest` EXIT=8 with the single failure
   `anInvalidCurveEnumLoadsAsClipNotBend` (test-7.log). Restored:
   `git apply fix.patch` (EXIT=0), rebuild EXIT=0, the 4-binary family run
   EXIT=0, 100% passed (test-9.log).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** Yes.
   It writes DOM attributes and calls `loadCurve`/`setCurve`/`restoreState`
   synchronously and compares enum/bend/value. No timers, sleeps, threads or
   wall-clock values; no injected timestamp is needed because time enters only
   as fixed tick literals.
3. **The fix is at the cause and complete: every caller and sibling was
   checked.** Yes. The cause is the clamp in `loadCurve` plus the unchecked
   store in `setCurve`; both are in `AutomationNode.cpp` and both are fixed.
   Every `setCurve` caller was enumerated (see Evidence): the command handler
   (`ControlCommandsAutomationLanes.cpp:221`), the clip transforms
   (`AutomationClipTransforms.cpp:112,142,373`), the automation tools
   (`ControlCommandsAutomationTools.cpp:140`) and the GUI point edit
   (`AutomationPointEdit.cpp:97`). All go through the one validating setter.
   `saveCurve` needs no change: with the setter guarding, `m_curve` (defaulted
   to Clip, `include/AutomationNode.h:190`) can only hold a valid enumerator.
4. **No collateral damage: old projects load as before; no limit hits
   legitimate callers.** Yes. Valid saved values 0 (or absent), 1, 2, 3, 4 load
   exactly as before, and the test pins the Bend boundary and legacy missing
   attribute. The only values whose behaviour changes are out-of-range ones
   (>4), which previously became Bend; they never occur in files written by
   this version (`saveCurve` writes only the stored, now-validated enumerator).
   Negative values already fell back to Clip. The guard is not a cap on any
   legitimate input domain: -1 from `indexOf` is reachable only when the
   name is not in `curveNames()`, which the command schema already refuses.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: verdict FIXED.
   The bug was reproduced first (RED, EXIT=8, in both test locations) before
   any product change.

Other procedure items: realtime — the added check is two integer comparisons
in `setCurve`, called from load/edit paths, none per audio period; undo/commands
— no command added or changed, no checkpoint added, undo behaviour untouched;
the load path is the same single `loadCurve` call per node as before. TSan was
not run locally (not available on this box, per the brief); the change adds no
shared state, no locking change and no new thread interaction — it only maps an
out-of-range input copy to the enum's default before storing.

## Other findings

- None fixed here. Noted while checking siblings: `automation.draw_shape`
  (`src/core/ControlCommandsAutomationLanes.cpp:160`) also casts a
  `QStringList::indexOf` result to an enum, but its `shape` argument is a
  schema enum over the same list (`:301`), so an unknown name is refused before
  the handler; unlike the curve case it does not surface as a wrong-but-valid
  shape on load. Left unchanged as out of scope for this finding.
