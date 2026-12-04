ALREADY-FIXED

# cluster gui-1129-session-c-surround-send-panner-d-val1-34b5e30a245f-port - "Port: Surround sliders show no value readout"

## Verdict: ALREADY-FIXED

The finding is the surround panner's LFE and Spread sliders showing a handle and no number. That is
real against the pre-fix code, but the fix is already in this branch: this port lane is cut from
`050/m0-train-62` and that history contains the fix commit
`ec5a7a77ee6106fac5504034b9e3ee4d4da963ff` ("fix(gui): Show the LFE and Spread values in the surround
panner", cluster `gui-1129-session-surround-panner-for-a-channel-sh-34b5e30a245f`), with its four
regression cases. Nothing product-side is left to change, so this commit adds this report only.

## Evidence

1. The fix commit is an ancestor of this worktree's HEAD:

   ```
   $ git merge-base --is-ancestor ec5a7a77ee HEAD ; echo ANCESTOR_EXIT=$?
   ANCESTOR_EXIT=0
   $ git rev-parse HEAD
   8e48d6bd35c7c62202d5d0f880e43926500f4e15
   ```

2. The readout exists in the current product code (`src/gui/SurroundPanner.cpp`):

   - `:231-235` — `struct PercentControl { QSlider* slider; QLabel* readout; }`; `:234` is the
     `QLabel* readout` member.
   - `:238-251` — `percentControl()` builds the slider **and** its label (`:243` `new QLabel`), names
     it (`:244` `setObjectName(name)`), and keeps the text in step with the handle via
     `QSlider::valueChanged` (`:247-248`), spelling the value `"%1 %"` (`:249`).
   - `:254-262` — `percentRow()` is the form row: slider, then number (`:259-260`).
   - `:363-364` — `showSurroundPanner()` builds the two controls with the names
     `surroundLfeValue` / `surroundSpreadValue`.
   - `:374-375` — `form->addRow(tr("LFE"), percentRow(controls.lfe, dialog))` and the same for
     Spread, so both numbers are in the window.

3. The pre-fix code that made the finding REAL is gone. `git show ec5a7a77ee^:src/gui/SurroundPanner.cpp`
   had `QSlider* percentSlider(double value, QWidget* parent)` at `:229` ending in `return slider;` —
   a bare handle with no label — and the form added the bare sliders. No other widget in that window
   carries the LFE or Spread number.

4. The regression suite for it is on the branch, `tests/src/gui/SurroundPannerTest.cpp`:
   `bothSlidersShowTheirValues` (`:227`), `theReadoutsShowBothEndsOfTheRange` (`:247`),
   `aKeyboardStepMovesTheNumberAndTheSavedValue` (`:267`), `aRouteChangeKeepsTheSliderValues`
   (`:295`). Both files are already registered (`tests/fork-sources.txt:2481`, `:3377`;
   `include/SurroundPanner.h` at `:1484`).

## What I ran (all logs in `$LOG`, `$LOG` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-c-surround-send-panner-d-val1-34b5e30a245f-port.r2/logs`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build at HEAD | `cmake --build build --target zene SurroundPannerTest MixerWindowsTest -j4` | 0 | `01-build-head.log` |
| suite at HEAD | `cd build/tests && ctest -R '^SurroundPannerTest$' --output-on-failure` | 0 (1/1) | `02-test-head.log` |
| family, first try | `ctest -R '^(SurroundPannerTest\|MixerWindowsTest\|SurroundTest\|MixingRoutingTest)$'` | 8 — `SurroundTest`, `MixingRoutingTest` were **Not Run** (binaries not built yet) | `03-test-family-head.log` |
| build the two missing family targets | `cmake --build build --target SurroundTest MixingRoutingTest -j4` | 0 | `04-build-family-extra.log` |
| family at HEAD | same four-test `ctest -R` | 0 (4/4) | `05-test-family-head.log` |
| dialog render | `SURROUND_PANNER_PROOF_PNG=$LOG/surround-panner-dialog.png ./SurroundPannerTest aKeyboardStepMovesTheNumberAndTheSavedValue` | 0 | `06-gui-panner-proof.log` |

## Step 4b: the suite fails without the landed product change, passes with it

The product change for this bug is `ec5a7a77ee`'s hunk, so the patch was taken from it:

```
$ git diff ec5a7a77ee^ ec5a7a77ee -- src/gui/SurroundPanner.cpp > $LOG/fix.patch   # 100 lines, EXIT 0
$ git apply -R --check $LOG/fix.patch ; echo REVERSE_CHECK_EXIT=$?
REVERSE_CHECK_EXIT=0
```

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| reverse the fix | `git apply -R $LOG/fix.patch` (`git status --porcelain` → ` M src/gui/SurroundPanner.cpp`) | 0 | `07-revert-apply.log` |
| rebuild | `cmake --build build --target zene SurroundPannerTest -j4` | 0 | `08-build-reverted.log` |
| RED run | `cd build/tests && ctest -R '^SurroundPannerTest$' --output-on-failure` | **8** — 4 failed, 5 passed | `09-test-reverted.log` |
| reapply the fix | `git apply $LOG/fix.patch` (`git status --porcelain` and `git diff --stat` both empty) | 0 | `10-restore-apply.log` |
| rebuild | same build command | 0 | `11-build-restored.log` |
| GREEN run | `ctest -R '^(SurroundPannerTest\|MixerWindowsTest)$' --output-on-failure` | **0** (2/2) | `12-test-restored.log` |
| gates | `FEATURE_CHECK_LOG_DIR=$LOG/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 — eight PASS rows, `RESULT: PASS` | `13-feature-check.log` |
| commit | `git add <this report> && git commit` (report only) | 0 | `14-commit.log` |
| completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-c-surround-send-panner-d-val1-34b5e30a245f-port` | 0 — `RESULT: PASS - submit`, no FAIL | `16-submit-check-final.log` |

The RED run fails exactly the four readout cases, at the assertions that ask for the labels:

```
FAIL!  : SurroundPannerTest::bothSlidersShowTheirValues() 'lfeValue != nullptr' returned FALSE. (the panner shows no LFE value)
FAIL!  : SurroundPannerTest::theReadoutsShowBothEndsOfTheRange() 'lfeValue != nullptr' returned FALSE. ()
FAIL!  : SurroundPannerTest::aKeyboardStepMovesTheNumberAndTheSavedValue() 'spreadValue != nullptr' returned FALSE. ()
FAIL!  : SurroundPannerTest::aRouteChangeKeepsTheSliderValues() 'lfeValue != nullptr' returned FALSE. ()
```

## Test matrix the four cases pin

- Normal path: stored `lfe`/`spread` render as `10 %` / `20 %`, the labels are visible.
- Failure/clamp: `0 %`, `100 %`, and `setValue(maximum() + 50)` clamps to `100 %`.
- Exhaustion: the top of the 0..100 range.
- Reconfiguration: a route change and a format change through the dialog's own refresh hook leave
  both numbers where the user put them (`40 %`, `60 %`).
- User path: a real `QTest::keyClick` on the Spread slider moves the handle to 31, the number to
  `31 %`, and `mixer.surround_pan` saves `0.31`.
- Audio thread: no audio-path file is touched; `SurroundTest` (project save/load of the panner),
  `MixingRoutingTest` and `MixerWindowsTest` pass.
- Platforms: `QLabel`, `QSlider`, `QHBoxLayout`, `QSlider::valueChanged`,
  `QFontMetrics::horizontalAdvance` — Qt 5.15 and Qt 6 both have them; no Qt-6-only API.

## GUI evidence

`$LOG/surround-panner-dialog.png`, 652×345, sha256
`18acb664c50ced076561f30e200dd8e9b7e57ccab971b2f1fea192f38ccfd192`. It is the panner window as
rendered by the regression run after `QTest::keyClick(spread, Qt::Key_Right)`: both rows show their
numbers, `LFE  20 %` and `Spread  31 %`, beside the handles. I opened the image and read those
labels. The dialog has no control command that opens it (its only entry point is the mixer strip's
Surround menu, `src/gui/MixerHardwareMenu.cpp:159`), so the socket cannot open it and the render
comes from the QTest run.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `09-test-reverted.log`, EXIT 8, the four cases above. Restored: `12-test-restored.log`, EXIT 0,
  2/2. `git apply -R` and `git apply` each exited 0, and `git status --porcelain` was empty after the
  restore (`10-restore-apply.log`).
- **Deterministic.** No sleep, no wall-clock bound, no race: values are injected through
  `mixer.surround_pan` before the window opens, the dialog's refresh is driven by
  `QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection)` on its existing timer, and
  the user step is a synchronous `QTest::keyClick`. The PNG seam is off unless
  `SURROUND_PANNER_PROOF_PNG` is set.
- **At the cause and complete.** `percentSlider()` had exactly two call sites, both in
  `showSurroundPanner`, and both are `percentControl` now; `Controls` (`:265`) is the only holder of
  the two sliders and `connectControls` passes `controls.lfe.slider` / `controls.spread.slider` to the
  unchanged `commitOnChange`. The only product caller of the window,
  `src/gui/MixerHardwareMenu.cpp:159`, and the other test that drives it,
  `tests/src/gui/MixerWindowsTest.cpp:448,467,538`, are unchanged and pass (`05-test-family-head.log`,
  4/4).
- **No collateral damage.** Nothing in this commit changes product code: no save, load, undo, limit
  or command is touched, so old projects load and render exactly as before. `SurroundTest` (which
  saves and loads a project carrying a panner), `MixingRoutingTest` and `MixerWindowsTest` pass.
- **ALREADY-FIXED evidence.** `src/gui/SurroundPanner.cpp:243-250` (the `QLabel` readout and its
  `valueChanged` wiring), `:363-364` (the labels' object names) and `:374-375` (the form rows); the
  fix commit `ec5a7a77ee6106fac5504034b9e3ee4d4da963ff` is an ancestor of HEAD
  (`git merge-base --is-ancestor`, EXIT 0). I did not add a fifth test: the four that ship with the
  fix already cover the readout, and a duplicate would be noise. Instead I proved they catch the bug
  by reversing the landed hunk (above).
- **Realtime, undo, commands.** This session adds no product code; the fix being present is a GUI
  dialog built on the GUI thread. No command was added, so `ControlCommandsSnapshot` is untouched,
  and the commit path is still one `mixer.surround_pan` call per release or keyboard step.

## Other findings

- `03-test-family-head.log` shows the `ctest -R` family reporting `SurroundTest` and
  `MixingRoutingTest` as **Not Run** until their targets are built in this worktree; the second run
  after building them is 4/4 (`05-test-family-head.log`). Not a defect in the tests, but a lane that
  runs the family before building it will read two false failures.
- The dialog's sliders do not follow the model: `refreshRoute()` updates the pad and the destination
  text only, so a `mixer.surround_pan` from another surface leaves the handles, and the numbers,
  stale until the dialog is reopened. Pre-existing and outside this finding; not changed here.
