FIXED

# Cluster gui-1129-session-surround-panner-for-a-channel-sh-34b5e30a245f: LFE and Spread sliders have no visible numerical readouts

## Verdict: REAL

The Surround Panner window built its two sliders with `percentSlider()` and put the bare
`QSlider` in the form, so the window showed a handle and nothing else. Before this change
`src/gui/SurroundPanner.cpp` had:

- `percentSlider(double, QWidget*)` — a `QSlider` with range 0..100 and a value, no label;
- `Controls::lfe` / `Controls::spread` as plain `QSlider*`;
- `form->addRow(tr("LFE"), controls.lfe)` and `form->addRow(tr("Spread"), controls.spread)`.

The `QLabel` in that file was the destination notice only, so there was no widget anywhere in
the window whose text was the LFE or the Spread number. `/0.5.0` showed the same thing I could
drive: the handles moved and `mixer.surround_pan` received the value, but nothing on screen
said `45 %`.

## Fix (at the cause)

`src/gui/SurroundPanner.cpp:230-262` — a percent control is now a slider **and** its readout:

- `PercentControl` (`:231-235`) holds the slider and its `QLabel`.
- `percentControl()` (`:238-251`) builds both, names the readout
  (`surroundLfeValue` / `surroundSpreadValue`), and connects `QSlider::valueChanged` to a
  `describe` lambda that writes `"%1 %"` — the percent spelling the tree already uses
  (`src/gui/XyPad.cpp:94`, `src/gui/noteeditor/LaneScale.cpp:46`).
- `percentRow()` (`:254-262`) is the form row: slider, then number, no margins.
- `showSurroundPanner()` (`:362-376`) builds the two controls and adds the rows; the sliders
  keep their accessible names (`:367-368`) and `connectControls` now passes
  `controls.lfe.slider` / `controls.spread.slider` to the unchanged `commitOnChange`.

The readout follows the handle while it is dragged (it is wired to `valueChanged`, not to the
commit), and the commit path is untouched: still one `mixer.surround_pan` call per release or
keyboard step, so undo stays one honest step. Nothing is added to the audio path: the whole
change is inside the dialog's constructor on the GUI thread.

## Regression tests (`tests/src/gui/SurroundPannerTest.cpp`)

| Case | Line | What it pins |
| --- | --- | --- |
| `bothSlidersShowTheirValues` | `:227` | both readouts exist, are visible, and show the stored `lfe` / `spread` (`10 %`, `20 %`) |
| `theReadoutsShowBothEndsOfTheRange` | `:247` | `0 %` at the bottom, `100 %` at the top, and a value past the top (`maximum() + 50`) clamps to `100 %` |
| `aKeyboardStepMovesTheNumberAndTheSavedValue` | `:267` | a real `QTest::keyClick` on the Spread slider moves the handle to 31, the number to `31 %`, and the saved value to `0.31` — the same registered command |
| `aRouteChangeKeepsTheSliderValues` | `:295` | a route/format change plus the existing refresh timer leaves both numbers where the user put them (`40 %`, `60 %`) |

The matrix it covers: normal path (stored values), failure/clamp (`0 %`, `100 %`, past the top),
exhaustion (top of the range), reconfiguration (route + format change through the refresh hook),
and the audio thread (no audio-path file is touched; the suite's `SurroundTest`, which saves and
loads a project with a panner, still passes). Supported platforms: `QLabel`, `QSlider`,
`QHBoxLayout`, `QSlider::valueChanged` and `QFontMetrics::horizontalAdvance` (Qt 5.11+) are in
both Qt 5.15 and Qt 6; no Qt-6-only API is used.

Determinism: no sleeps and no wall-clock bounds. Values are injected through `mixer.surround_pan`
(`setPan()`, `:93`), the refresh is invoked directly on the dialog's own timer
(`QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection)`), and the user action is
`QTest::keyClick` on the real widget.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-surround-panner-for-a-channel-sh-34b5e30a245f.r1/logs/`
(`WT` = the worktree, `LOG` = that folder).

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `cmake --build WT/build --target SurroundPannerTest -j4` → `build-1-red.log` | 0 |
| RED run | `cd WT/build/tests && ctest -R '^SurroundPannerTest$' --output-on-failure` → `test-1-red.log` | 8 |
| GREEN build | `cmake --build WT/build --target zene SurroundPannerTest -j4` → `build-2-green.log` | 0 |
| GREEN run | same ctest → `test-2-green.log` | 0 (1/1) |
| family build | `cmake --build WT/build --target MixerWindowsTest SurroundTest MixingRoutingTest -j4` → `build-3-family.log` | 0 |
| family run | `ctest -R '^(SurroundPannerTest\|MixerWindowsTest\|SurroundTest\|MixingRoutingTest)$'` → `test-3-family.log` | 0 (4/4) |
| 4b: patch | `git diff -- src/gui/SurroundPanner.cpp > LOG/fix.patch && git apply -R LOG/fix.patch` | 0 (`git status --porcelain` then listed only the test file) |
| 4b: rebuild | `cmake --build WT/build --target zene SurroundPannerTest -j4` → `build-4-reverted.log` | 0 |
| 4b: RED | `ctest -R '^SurroundPannerTest$' --output-on-failure` → `test-4-red.log` | 8 |
| 4b: reapply | `git apply LOG/fix.patch` | 0 (`git status --porcelain`: both files) |
| 4b: rebuild | `cmake --build WT/build --target zene SurroundPannerTest -j4` → `build-5-reapplied.log` | 0 |
| 4b: GREEN | `ctest -R '^SurroundPannerTest$' --output-on-failure` → `test-5-green.log` | 0 |
| GUI harness (socket) | `QT_QPA_PLATFORM=offscreen PYTHONPATH=WT/tests python3 LOG/gui-screenshot.py WT/build/zene LOG/gui-3` → `gui-harness-3.log` | 0 |
| GUI dialog shot | `SURROUND_PANNER_PROOF_PNG=LOG/surround-panner-dialog.png QT_QPA_PLATFORM=offscreen ./SurroundPannerTest aKeyboardStepMovesTheNumberAndTheSavedValue` (cwd `WT/build/tests`) → `gui-dialog-1.log` | 0 |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py WT` → `gates-1.log` | 0 |

`test-1-red.log` and `test-4-red.log` fail exactly the four new cases
(`'lfeValue != nullptr' returned FALSE` / `'spreadValue != nullptr' returned FALSE`) and pass the
three cases that were already there; `test-2-green.log` and `test-5-green.log` pass all seven.

## GUI evidence

- `LOG/surround-panner-dialog.png` — the dialog as rendered after `QTest::keyClick` on Spread,
  showing `LFE 20 %` and `Spread 31 %` beside their sliders, 652×345. sha256
  `18acb664c50ced076561f30e200dd8e9b7e57ccab971b2f1fea192f38ccfd192`. Taken by the regression
  run above (the same `grab().save()` seam `tests/src/gui/BitInvaderViewLengthTest.cpp:103-107`
  already uses).
- `LOG/gui-3/mix.png` — the control socket's `window.screenshot` of the Mix view, 1600×1000,
  driven by `gui-screenshot.py` over the socket (`mixer.add_channel` → `track.add {output}` →
  `mixer.channel_format 5.1` → `mixer.surround_pan {lfe 0.4, spread 0.6}` → `window.set_view
  mix`). sha256 `00c2b9b70f3f0b16487e15d9d83001495c7b8c9c6fd3622c7b854701385c1205`.

The panner dialog has no control command of its own — its only entry point is the mixer strip's
Surround menu (`src/gui/MixerHardwareMenu.cpp:159`), and no `mixer.*` / `window.*` command opens
it — so the socket cannot open the dialog. That is why the dialog's own rendering comes from the
QTest run and the socket screenshot shows the Mixer that hosts the entry point.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Proven
  twice: the first RED run (`test-1-red.log`, EXIT 8) and the 4b reversed-patch run
  (`test-4-red.log`, EXIT 8, four cases `'lfeValue != nullptr'` / `'spreadValue != nullptr'`
  FALSE). Restored: `test-5-green.log`, EXIT 0. `git diff`/`git apply`/`git apply -R` each
  exited 0.
- **Deterministic.** No wall-clock bound, sleep or race: the stored values are injected through
  `mixer.surround_pan` before the window opens, the refresh is invoked with
  `QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection)` on the dialog's existing
  timer, and the user step is a synchronous `QTest::keyClick` on the real `QSlider`.
- **At the cause and complete.** `percentSlider()` had exactly two call sites, both in
  `showSurroundPanner`, and both now use `percentControl`; `connectControls` was updated to
  `controls.lfe.slider` / `controls.spread.slider`; `Controls` is the only holder of the two
  sliders. The other caller of the dialog,
  `src/gui/MixerHardwareMenu.cpp:159` (`showSurroundPanner(channelId)`), and the second test that
  opens it, `tests/src/gui/MixerWindowsTest.cpp:448,467,538`, are unchanged and pass
  (`test-3-family.log`, 4/4).
- **No collateral damage.** Only two GUI labels are added. No save, load, undo, limit or command
  changed, so an old project loads and renders exactly as before and new projects save nothing
  new: `SurroundTest` (project save/load of the panner) and `MixingRoutingTest` pass. No limit was
  added, so no caller can be rejected by one.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is FIXED. The code that shows
  it was REAL is the removed `percentSlider()` and the old `form->addRow(tr("LFE"), controls.lfe)`
  row — the only widgets with text in that window are the destination label and (now) the two
  readouts.
- **Audio thread, undo, commands.** The commit changes only `src/gui/SurroundPanner.cpp`,
  `tests/src/gui/SurroundPannerTest.cpp` and this report (`git show --stat HEAD`); the dialog is
  built on the GUI thread, and nothing new runs per period, allocates on the audio thread, locks,
  waits or logs. Undo is untouched (no command added, no `ControlCommandsSnapshot` change).
- **Registration and gates.** Both changed files are already in `tests/fork-sources.txt`
  (`src/gui/SurroundPanner.cpp:2463`, `tests/src/gui/SurroundPannerTest.cpp:3330`), so no list
  edit is needed; `feature_check.py` printed 8 PASS rows and `RESULT: PASS` (`gates-1.log`,
  EXIT 0). No new function is over CCN 10 (`percentControl`, `percentRow` and the four test slots
  are straight-line code).

## Other findings

- The Mix view does not redraw after `mixer.add_channel`: driving `mixer.add_channel` (ch-9) and
  then `track.add {output: ch-9}` over the socket and calling `window.set_view mix` produced a
  screenshot byte-identical to the one taken before the channel existed (same sha256,
  `gui-harness-3.log`), so the new strip is not in the panel. Not part of this finding, not fixed
  here.
- The dialog's sliders do not follow the model: `refreshRoute()` updates the pad and the
  destination text only, so a `mixer.surround_pan` from another surface leaves the handles and now
  the numbers stale until the dialog is reopened. Pre-existing behaviour; changing it would be a
  different fix.
