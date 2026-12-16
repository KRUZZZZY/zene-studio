FIXED

# cluster gui-1129-session-c-surround-send-panner-d-val1-34b5e30a245f-port - "Port: Surround sliders show no value readout"

## Verdict: FIXED

Round 2 closed this lane ALREADY-FIXED because the visible readout was already on the branch. That
was incomplete: a reset dropped the commit that also made each slider say its value on hover and to
a screen reader, so the two regressions for that half were missing too. This round hand-ports the
dropped commit onto the current structure, keeps the readout the train already carries, and proves
the new cases fail without the new hunk and pass with it.

### What the reset dropped, and what `ec5a7a77ee` already covered

- The fix for this cluster was committed on the un-ported lane
  (`bugs/qwen-gui-1129-session-c-surround-send-panner-d-val1-34b5e30a245f`) as
  `3be1276ecde12f2921255430093a96693adf47cb`, whose parent is `34b5e30a24`. It is **not** an
  ancestor of this lane's HEAD: `git merge-base --is-ancestor 3be1276ecd HEAD` → `ANCESTOR_EXIT=1`,
  and `git branch -a --contains 3be1276ecd` lists only that sibling lane.
- This port lane was cut from `050/m0-train-62` at `8e48d6bd35`; `git reflog` shows
  `HEAD@{2026-12-04}: reset: moving to HEAD` at `8e48d6bd35`, which is why `3be1276ecd` never came
  across.
- What did come across, from the train, is `ec5a7a77ee6106fac5504034b9e3ee4d4da963ff` (an ancestor
  of HEAD, `ANCESTOR_EXIT=0`): the visible `QLabel` readout, spelled `"%1 %"`, named
  `surroundLfeValue` / `surroundSpreadValue`, with four cases
  (`bothSlidersShowTheirValues`, `theReadoutsShowBothEndsOfTheRange`,
  `aKeyboardStepMovesTheNumberAndTheSavedValue`, `aRouteChangeKeepsTheSliderValues`).
- What was missing on this branch: `QSlider::toolTip()` and `QSlider::accessibleDescription()` were
  never set, so hovering a send slider said nothing and a screen reader had no value — the
  `D-VAL1` half of `3be1276ecd`, and its two cases.

## Fix (at the cause)

`src/gui/SurroundPanner.cpp:247-253` — the one `describe` lambda inside the existing
`percentControl()` now writes the same text to all three places that must agree:

```cpp
const auto describe = [slider, readout] {
    const QString text = QObject::tr("%1 %").arg(slider->value());
    readout->setText(text);
    slider->setToolTip(text);
    slider->setAccessibleDescription(text);
};
```

- The format stays this branch's `"%1 %"` (`:249`), **not** the dropped commit's `"%1%"`.
- `withReadout()` / `percentReadout()` from `3be1276ecd` are **not** reintroduced: the readout stays
  in `percentControl()` (`:238-257`) with `percentRow()` (`:259-268`) and the object names at
  `:369-370`, and the rows are added at `:380-381`.
- `describe()` runs once at construction (`:255`), so the initial value is on the tooltip before any
  change, and `QSlider::valueChanged` re-runs it (`:254`), so a drag, a click, a keyboard step and a
  programmatic `setValue` all keep label, tooltip and description identical.
- GUI thread only, inside the dialog constructor and a valueChanged slot: nothing is added to the
  audio path, and no command, undo step or save field changes.

## Regression tests (`tests/src/gui/SurroundPannerTest.cpp`)

| Case | Line | What it pins |
| --- | --- | --- |
| `aSliderShowsItsValueWithAUnit` | `:339` | stored `lfe 0.45` / `spread 0.3` show `45 %` / `30 %` in the labels, in `toolTip()` and in `accessibleDescription()`, for both sliders |
| `aSliderReadoutFollowsTheHandle` | `:361` | a real `QTest::mouseClick` past the handle steps the value (55), the label and the tooltip follow; while the handle is held at 80 the label and tooltip read `80 %` before any commit; `checkSliderEnds()` (`:119`) pins `0 %` / `100 %` |
| helpers | `:113` `readoutText()`, `:119` `checkSliderEnds()` | one spelling of the number, both ends of the range |

Matrix: normal path (stored values), failure/blank (the tooltip asserted non-empty at two values),
exhaustion (`0 %`, `100 %` via `checkSliderEnds`), reconfiguration (unchanged: the route-change case
`:310` still passes and leaves the numbers alone), audio thread (no audio-path file touched;
`SurroundTest`, which saves and loads a project carrying a panner, passes), platforms
(`QLabel`, `QSlider`, `QToolTip`/`QWidget::setToolTip`, `QWidget::setAccessibleDescription`,
`QTest::mouseClick` exist in Qt 5.15 and Qt 6; no Qt-6-only API).

Determinism: no sleeps, no wall-clock bound, no race. Values are injected through
`mixer.surround_pan` before the window opens; the drag seam is `setSliderDown(true)` +
`setValue(80)`; the user action is a synchronous `QTest::mouseClick`.

## Commands and EXIT codes

`$LOG` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-c-surround-send-panner-d-val1-34b5e30a245f-port.r4/logs`
(`WT` = the worktree). The product change is already committed (`e93f41f47b`), so the 4b patch is the
committed diff `git diff 3573fdf97d..HEAD -- src/gui/SurroundPanner.cpp`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| proof seam, build | `cmake --build build --target SurroundPannerTest -j4` | 0 | `01-build-proof.log` |
| proof seam, first capture attempt | `./SurroundPannerTest aSliderReadoutFollowsTheHandle` with `SURROUND_PANNER_PROOF_PNG` | 1 — the top-level lookup missed Qt's parented tip (`'saveTooltipProof(...)' returned FALSE`) | `02-gui-proof.log` |
| proof seam, tip looked up by class | same run | 1 — the tip exists but the offscreen platform never maps it (`widget QTipLabel visible=0`) | `04-gui-proof2.log` |
| proof seam, fixed | same run | 0 — image written | `06-gui-proof3.log` |
| 4b: patch | `git diff 3573fdf97d..HEAD -- src/gui/SurroundPanner.cpp > $LOG/fix.patch` (19 lines) | 0 (`DIFF_EXIT=0`) | `07-revert-apply.log` |
| 4b: reverse | `git apply -R $LOG/fix.patch` (`git status --porcelain` → ` M src/gui/SurroundPanner.cpp`, ` M tests/src/gui/SurroundPannerTest.cpp`) | 0 (`REVERSE_APPLY_EXIT=0`) | `07-revert-apply.log` |
| 4b: rebuild | `cmake --build build --target zene SurroundPannerTest -j4` | 0 | `08-build-reverted.log` |
| 4b: RED | `cd build/tests && ctest -R '^SurroundPannerTest$' --output-on-failure` | **8** — both new cases fail | `09-test-reverted.log` |
| 4b: reapply | `git apply $LOG/fix.patch` (`git status --porcelain` → only the test file) | 0 (`FORWARD_APPLY_EXIT=0`) | `10-restore-apply.log` |
| 4b: rebuild | same build | 0 | `11-build-restored.log` |
| 4b: GREEN | same ctest | **0** (1/1) | `12-test-restored.log` |
| family | `ctest -R '^(SurroundPannerTest\|MixerWindowsTest\|SurroundTest\|MixingRoutingTest)$' --output-on-failure` | **0** (4/4) | `13-test-family.log` |
| proof capture (final) | `SURROUND_PANNER_PROOF_PNG=$LOG/surround-panner-tooltip.png ./SurroundPannerTest aSliderReadoutFollowsTheHandle` | 0 | `14-gui-proof.log` |
| gates | `FEATURE_CHECK_LOG_DIR=$LOG/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 — eight PASS rows, `RESULT: PASS` | `15-feature-check.log` |
| commit | `git add tests/src/gui/SurroundPannerTest.cpp <this report> && git commit` | 0 | `16-commit.log` |
| completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-c-surround-send-panner-d-val1-34b5e30a245f-port` | 0 — `RESULT: PASS - submit` | `17-submit-check.log` |

## GUI evidence

`$LOG/surround-panner-tooltip.png`, 652×345, sha256
`96534b72c5c286b7d1491dd0a849b55062b40bddf2f9a0cb3603c5d042bb655d`. It shows the tooltip this change
adds: the bubble reading `80 %` that Qt opens for the LFE slider, drawn above the slider whose handle
sits at 80, with `LFE  80 %` and `Spread  30 %` beside the handles underneath. I opened the image and
read the bubble.

Round 3's picture was sent back because it showed only the pre-existing labels. The seam now drives the
tooltip itself: `saveTooltipProof()` (`tests/src/gui/SurroundPannerTest.cpp:146`) calls
`QToolTip::showText()` with the slider's own `toolTip()` text, takes Qt's real `QTipLabel` through
`liveTooltip()` (`:132`), shows it (the offscreen platform creates the tip but never maps it) and
composes the two real windows at the handle — the dialog `grab()` plus the tip `grab()`. It is written
only when `SURROUND_PANNER_PROOF_PNG` is set, so ordinary runs are unchanged, and the tooltip's text and
the accessible description stay asserted by `QCOMPARE` in the test itself
(`QCOMPARE(lfe->toolTip(), "80 %")`, `QCOMPARE(lfe->accessibleDescription(), "45 %")`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** With only the
  19-line product hunk reversed (`07-revert-apply.log`, `REVERSE_APPLY_EXIT=0`, test file untouched by
  the patch), `09-test-reverted.log` is EXIT 8: `aSliderShowsItsValueWithAUnit` and
  `aSliderReadoutFollowsTheHandle` fail. Restored (`FORWARD_APPLY_EXIT=0`), `12-test-restored.log` is
  EXIT 0 (1/1) and the family `13-test-family.log` is EXIT 0 (4/4). The test-first RED — the two cases
  failing before any product change — was recorded in round 3 (`..r3/logs/02-test-red.log`, EXIT 8).
- **Deterministic.** No sleep, no wall-clock bound: `mixer.surround_pan` injects 0.45 / 0.3 before the
  window opens, the drag uses `setSliderDown(true)` + `setValue(80)`, and the user step is a synchronous
  `QTest::mouseClick` on the real `QSlider`. The proof seam runs only when `SURROUND_PANNER_PROOF_PNG` is
  set, and its single `processEvents()` is a synchronous flush, not a wait.
- **At the cause and complete.** The label, the tooltip and the accessible description are written by one
  lambda from one string (`:247-253`), so they cannot disagree; `describe()` also runs once at
  construction, so the initial value is not blank. `percentControl()` has exactly two call sites, both in
  `showSurroundPanner` (`:369-370`), and they are the only two send sliders. The dialog's caller
  `src/gui/MixerHardwareMenu.cpp:159` and the other test that drives the window
  (`tests/src/gui/MixerWindowsTest.cpp:448,467,538`) are unchanged and pass (`13-test-family.log`, 4/4).
  `withReadout`/`percentReadout` from the dropped commit are not reintroduced, and the format stays
  `"%1 %"`.
- **No collateral damage.** No save, load, undo, limit or command changes: the diff is one lambda, two
  test cases and the env-gated proof seam. `SurroundTest` (project save/load of the panner),
  `MixingRoutingTest` and `MixerWindowsTest` pass. No file grew over the ratchet
  (`src/gui/SurroundPanner.cpp` 396 lines, `tests/src/gui/SurroundPannerTest.cpp` 441) and the gates
  report no new complexity item.
- **Realtime, undo, commands.** The added product lines run in the dialog constructor and in a
  `valueChanged` slot on the GUI thread: no allocation, lock, wait or log on the audio path, no new
  command (so `ControlCommandsSnapshot` is untouched), and the commit path is unchanged — one
  `mixer.surround_pan` call per release or keyboard step.
- **ALREADY-FIXED / FALSE-POSITIVE:** not this verdict — it is FIXED. The code that carries the fix is
  `src/gui/SurroundPanner.cpp:247-253` (one text to label, tooltip and accessible description), put in
  the window by the rows at `:380-381`; the half that was still missing came from `3be1276ecd`, which is
  not an ancestor of HEAD (`git merge-base --is-ancestor` → 1).
- **Proof fits the claim, and the picture shows the fix.** The `regression-test` artifact for
  `tests/src/gui/SurroundPannerTest.cpp` names both cases with `red_exit` 8 (`09-test-reverted.log`) and
  `green_exit` 0 (`12-test-restored.log`); the `screenshot` artifact is the new
  `surround-panner-tooltip.png` (sha256 `96534b72c5c286b7d1491dd0a849b55062b40bddf2f9a0cb3603c5d042bb655d`),
  which shows the tooltip value itself, with a `code-reference` at `src/gui/SurroundPanner.cpp:251`.
  Round 3's label-only screenshot is replaced, not kept.

## Other findings

- Running the `ctest -R` family before building its targets reports `SurroundTest` /
  `MixingRoutingTest` as **Not Run**; after building them the family is 4/4. Not a test defect, but a
  lane can read two false failures.
- The dialog's sliders still do not follow the model: `refreshRoute()` updates the pad and the
  destination text only, so a `mixer.surround_pan` from another surface leaves the handles, the numbers
  and now the tooltips stale until the dialog is reopened. Pre-existing, outside this finding, not
  changed here.
