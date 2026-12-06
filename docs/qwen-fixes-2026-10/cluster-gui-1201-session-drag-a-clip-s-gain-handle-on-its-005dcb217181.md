FIXED

# Cluster gui-1201-session-drag-a-clip-s-gain-handle-on-its-005dcb217181: Clip Gain inspector reads the sample's amplification

## Verdict: REAL

Evidence (code):
- `src/gui/shell/InspectorPanel.cpp:428` (before the fix) bound the Inspector's Gain readout to
  `guarded->sample().amplification()`, the source SampleBuffer's amplification.
- The writers edit a different value: `clip.set_gain` and the waveform gain handle write `ClipEdits::gain`
  (`include/ClipEdits.h:106`, read via `Clip::clipEdits()`, `include/Clip.h:176`). The Gain menu entry already reads
  that value (`src/gui/ClipEditsMenu.cpp:67-71`, `Clip gain (%1 dB)...` at line 234). So the menu said +24.0 dB while the
  Inspector stayed at 0.0 dB.
- The typed-edit half of the same field already writes `clip.set_gain` (InspectorPanel.cpp:432), so only the display was wrong.

Fix: the readout reads `guarded->clipEdits().gain` (`src/gui/shell/InspectorPanel.cpp:429`). One-line change; the field is
polled by `syncToggles()` through `m_liveFields`, so an undo or script edit shows too. Siblings checked: that was the only
`amplification()` read in `src/gui/shell`. No audio-thread, command, undo or save-format change.

Regression test: `DevicePanelTest::theInspectorGainReadoutFollowsTheClipGain` (tests/src/gui/DevicePanelTest.cpp). It runs
`clip.set_gain` +24 dB on a sample clip, checks the Inspector Gain readout shows `24.0 dB` live and after a rebuild, and `0.0 dB`
again after `control.undo`. It uses only existing API (no helper added by the fix) and no timing.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-drag-a-clip-s-gain-handle-on-its-005dcb217181.r1/logs)
- RED (no fix): `cmake --build build --target DevicePanelTest -j4 > build-1.log` EXIT=0; `cd build/tests && ctest -R DevicePanelTest --output-on-failure > test-1.log` EXIT=8:
  `Actual (gain->accessibleDescription()): "0.0 dB"` / `Expected: "24.0 dB"` at DevicePanelTest.cpp:750 (37 passed, 1 failed).
- GREEN (fix): build-2.log EXIT=0; `ctest -R DevicePanelTest` test-2.log EXIT=0 (1/1).
- 4b: `git diff -- src/gui/shell/InspectorPanel.cpp > fix.patch && git apply -R fix.patch` EXIT=0; build-3.log EXIT=0;
  ctest test-3.log EXIT=8 (same assertion fails, 37 passed / 1 failed); `git apply fix.patch` EXIT=0; build-4.log EXIT=0; ctest test-4.log EXIT=0.
- GUI harness: `cmake --build build --target zene -j4 > build-5.log` EXIT=0; `python3 -I inspector_gain_driver.py build/zene <worktree> inspector-gain-24db.png > driver-1.log` EXIT=0
  (real headless zene: sample clip, `clip.set_gain` +24 dB, `window.select` clip, `window.screenshot`). The screenshot shows the Inspector CLIP section with GAIN 24.0 dB
  (sha256 2177ff7ed51fa85fac7e6b000ff96dc730535ae90e818ce1f4d3d616ef5b2340). The driver is kept in the log folder, not in the repo.
- Gates: `python3 .../feature_check.py <worktree> > gates-1.log` EXIT=0, RESULT: PASS (all 8 rows PASS).

## Not verified
- The literal mouse drag of the waveform handle and the envelope-point/undo steps of the sweep's script were not driven; the drag writes the same `ClipEdits::gain` through
  `clip.set_gain` (ClipWaveformEditTest covers that), and the test and screenshot drive that command.
- Local TSan unavailable; the change is a GUI-thread read of one float, no new shared state.

## Self-check
- Red/green: with the product change reverted the test fails (ctest EXIT=8, test-3.log, `"0.0 dB"` vs `"24.0 dB"`); with it, it passes (EXIT=0, test-2.log and test-4.log). The test builds on the unfixed base, so the failure is the behaviour assertion.
- Deterministic: no timers or sleeps; the test calls `clip.set_gain`, `ReadoutField::refresh()` and `InspectorPanel::rebuild()` synchronously on fixed values (0 dB, +24 dB).
- Complete: `amplification()` was the only such read in the Inspector (fff search of src/gui/shell); the menu (ClipEditsMenu.cpp:67-71) and the typed edit (InspectorPanel.cpp:432) already used the clip gain, so display, menu and write now agree.
- No collateral: display-only change; no saved data, command, schema, undo or audio-thread code touched; no limit added.
- Not an ALREADY-FIXED/FALSE-POSITIVE verdict.

Delegation: Haiku ran the red build/test, then the green build/test and the revert/re-apply proof (4b); I verified the diff, exit codes and log contents, wrote the fix, test, driver and report.
