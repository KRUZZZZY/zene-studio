FIXED

# new-p12-71 - the A/B compare button appears when only one slot is stored

## Verdict
REAL, fixed. The compare button on a device card was shown whenever either A/B
slot existed (`state.abDefined`), although its tooltip and accessible name promise
a comparison ("Hearing A - click to compare A and B"; "Compare A and B on %1,
hearing %2" - `src/gui/shell/DeviceCardState.cpp:213-214`). With only one slot
stored there is nothing to compare against, so the button should only appear once
both slots exist.

`plugin.ab` toggle itself does have defined behaviour with a missing slot - it
stores the current settings in the heard slot and copies them into the other when
empty (`src/core/ControlCommandsDeviceCopy.cpp:399-406`, registered description at
`:599-602`) - so clicking never failed. But the button's contract ("click to
compare A and B") was not met with one slot, and the finding's fix direction
("Show or enable the compare button only when both slots exist") was applied:
`refreshStateLine` now sets visibility from `state.hasA && state.hasB`
(`src/gui/shell/DeviceCardState.cpp:211`). The state line still says which single
slot is stored ("Hearing A (only A stored)" - `abText`,
`src/gui/shell/DeviceCardState.cpp:56-60`, unchanged), and the action menu's
always-available "Toggle A/B" entry (`src/gui/EffectDeviceMenu.cpp:231`) and
`plugin.blend` (which refuses with fewer than two slots,
`src/core/ControlCommandsDeviceParams.cpp:378` via `abSlotValues`) are untouched:
the command-level behaviour is unchanged, only the misleading button is gated.

## Fix
- `src/gui/shell/DeviceCardState.cpp:211`: `m_ab->setVisible(state.abDefined)` →
  `m_ab->setVisible(state.hasA && state.hasB)`. The adjacent comment at :160 now
  reads "shown once both A/B slots are stored". Nothing else in the file changed:
  the state line, the JSON `state` reply and `abDefined` (still true with one slot,
  so the line and `ab` field are unchanged) behave exactly as before.
- Siblings checked: the action menu's "Toggle A/B" entry dispatches the same
  command with copy-on-first-toggle semantics and is deliberately not gated
  (it is a command, not a promise of a stored pair); `plugin.blend` already
  requires both slots. Registration lists unchanged (modified files are already
  listed; `feature_check` PASS confirms).

## Regression test
`tests/src/gui/DevicePanelTest.cpp`:
- new slot `theCompareButtonNeedsBothSlots()` (:1421): stores A only → button
  hidden, line "(only A stored)"; stores B → button visible, line
  "(A and B stored)"; clicks the real button and verifies `plugin.ab get` reports
  current "a" and the journal serial advanced by exactly 1 (one undo step).
- `theCardsStayInPlaceAndSayTheirState()` updated for the corrected contract:
  after storing only B the button stays hidden (was: shown), then storing A shows
  it and the line reads "Hearing A".

Deterministic: no sleeps or wall-clock; visibility is asserted on the widget after
an explicit `refreshActivity()`, and the click is synchronous. Added
`#include "ProjectJournal.h"` for `topStepSerial()` (incomplete-type error on
first build, `logs/build-1.log` EXIT=2; fixed, `logs/build-2.log` EXIT=0).

## Commands and EXIT codes (logs under ~/.config/kads/zene/state/runs/new-p12-71.r1/logs/)
- RED: `cmake --build build --target DevicePanelTest -j4` → build-2.log EXIT=0;
  `ctest -R DevicePanelTest --output-on-failure` → test-red1.log EXIT=8 (2 failed:
  "only A stored: the compare button must stay hidden" at DevicePanelTest.cpp:1445
  and the updated existing test at :1408; 37 passed).
- GREEN: rebuild → build-3.log EXIT=0; ctest → test-green1.log EXIT=8 (one failure:
  the toggle expectation in my new test was backwards - toggle switches to the
  other slot, so current is "a" not "b"; corrected the test, no product change).
  Rebuild → build-4.log EXIT=0; ctest → test-green2.log EXIT=0 (39 passed).
- 4b proof: `git diff -- src/gui/shell/DeviceCardState.cpp > logs/fix.patch`
  (EXIT=0); `git apply -R logs/fix.patch` (EXIT=0); rebuild → build-5-revert.log
  EXIT=0; ctest → test-red-reverted.log EXIT=8. `git apply logs/fix.patch`
  (EXIT=0); rebuild → build-6-restored.log EXIT=0; ctest → test-green-restored.log
  EXIT=0.
- `cmake --build build --target zene -j4` → build-7-zene.log EXIT=0.
- Core sanity: `cmake --build build --target DeviceAbUndoTest` → build-8-core.log
  EXIT=0; `ctest -R DeviceAbUndoTest` → test-core.log EXIT=0 (plugin.ab undo/recall
  behaviour unchanged).
- Gates: `python3 .../feature_check.py <worktree>` → feature-check-1.log EXIT=0
  (RESULT: PASS, 2 changed files; complexity/file-length: no new item).
- GUI harness: `QT_QPA_PLATFORM=offscreen python3 tmp/driver-new-p12-71.py
  build/zene <logs>` → gui-drive-1.log EXIT=1 (state-string checks read the wrong
  JSON path; screenshots already correct), fixed driver → gui-drive-2.log EXIT=0.
  Screenshots inspected by eye: `ab-one-slot.png` (sha256
  7bca18adbad211ea256c30f7e9c003d8e501f2c91924c13dfd545ffe4fa5e36f) - Amplifier card
  shows "Hearing A (only A stored)" and no compare button; `ab-both-slots.png`
  (sha256 f91e776606a2e87d46ccf93a854c35198033818bebca797f67dbf2a115758b84) - the
  "B" compare button is in the card header and the line reads "Hearing B
  (A and B stored)".

## Self-check
- Regression test FAILS without the product change and PASSES with it: yes -
  test-red-reverted.log EXIT=8 without, test-green-restored.log EXIT=0 with
  (same commands, `git apply -R` / `git apply` of `logs/fix.patch`, both EXIT=0).
- Deterministic: yes - widget visibility asserted after explicit `refreshActivity()`
  calls and a synchronous `QToolButton::click()`; no sleeps, no wall-clock, no
  races. The GUI driver uses `time.sleep(0.5)` only to let the real app repaint
  before screenshotting, not for assertions.
- Fix at the cause and complete: yes - the single visibility decision in
  `refreshStateLine` is the cause. Siblings checked: the action menu's "Toggle A/B"
  (deliberately unchanged - command semantics), `plugin.blend` (already requires
  both slots), the state line and `window.get_state` JSON (unchanged `abDefined`
  semantics, so one-slot devices still report `ab` and "(only A stored)").
- No collateral damage: yes - reads and commands are untouched; old projects and
  saved data unaffected (A/B slots are session-only, never persisted); no limit
  added. `DeviceAbUndoTest` still passes (EXIT=0); `feature_check` PASS.
- Realtime/undo/commands: nothing added runs on the audio thread - the change is a
  boolean in a GUI refresh; no new command, so the ControlCommandsSnapshot canary
  is unmoved; the toggle path is still one undo step (asserted in the test via
  `topStepSerial() == before + 1`).
- ALREADY-FIXED/FALSE-POSITIVE? No - verdict is FIXED; see the evidence above.
- Qt 5.15/MSVC portability: no new API - the test uses `QToolButton`, `QLabel`,
  `ProjectJournal::topStepSerial()` (all long-standing); the product change is one
  boolean expression.

## Other findings
- The action menu's "Toggle A/B" entry is always enabled, including when no slot
  is stored; that is intentional (toggle copies current settings into both slots
  on first use, per the registered description) and is not changed here.
