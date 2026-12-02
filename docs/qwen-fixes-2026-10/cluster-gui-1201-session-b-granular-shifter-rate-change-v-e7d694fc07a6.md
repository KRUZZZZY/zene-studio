FIXED

# gui-1201 session B — the Granular Pitch Shifter's name drawn across the knob labels (V03)

Cluster: `gui-1201-session-b-granular-shifter-rate-change-v-e7d694fc07a6` (finding 050/m0-train-58, chunk-05, V03)
File: `src/gui/EffectView.cpp` (upstream-inherited; ledger entries added in `tests/upstream-modifications.txt`)

## What the defect was, and why

`EffectView` is the effect tile the rack draws (`EffectRackView::update()` builds one per effect and stacks them).
It was a fixed 215 x 60 card, and its own `paintEvent` drew the effect's name on the bottom strip
(`p.drawText(5, 54, …)`, shadow at 55 — the finding's line 236; at this branch's base the pair is at
`src/gui/EffectView.cpp:240-241`), while the W/D and DECAY knobs sit at y 5 and draw their labels at the bottom of
their own rectangles.

- In the normal mode a knob is 37 px tall — the brightness-26 artwork is 27 x 27 px and `Knob::updateFixedSize()`
  adds its 10 px label strip — so its bounds end at 42 and the name's ink (measured: `5,44 178x14`) clears them.
- Accessible mode sizes every knob to at least `tokens::targetSize()` (`44` here,
  `src/gui/widgets/Knob.cpp:179-189`), so the same knob's bounds end at 49 and the name's ink still started at 44:
  **two rows of text drawn over each other**, "Granular Pitch Shifter" straight through "W/D" and "DECAY".

Reproduced on the real binary before touching the code (`build/zene`, `ui/density="accessible"`,
`plugin.load` the Granular Pitch Shifter onto the Master channel, `window.set_view mix`, `window.screenshot`):
`logs/evidence/mixer-before.png` (sha256 `382218de…a8de342`) — visible in the crop
`logs/scratch/card-before.png`.

Verdict: **REAL**. The root cause is the tile, not the plug-in: the card's size was a constant while the height of
what it contains is a knob decision.

## The fix (at the cause, one file)

`src/gui/EffectView.cpp`:

- `titleBaselineFor(knobBottom)` — the name's baseline is `max(54, knobBottom + 12)`: the inherited 54 while the
  knobs end at 42 (12 px under them), lower when they reach further down (accessible mode: 49 → 61).
- `cardHeightFor(knobBottom)` — the card is `max(60, baseline + 6)`: the inherited 60 px, or as tall as the strip
  the name needs (accessible mode: 67).
- `knobBottomOf(wetDry, autoQuit)` — the bounds come from the knobs' own `geometry()`, so any future change to a
  knob's target, font or label moves the name with it instead of re-introducing the overlap.
- The constructor sizes the card **after** the knobs exist (`EffectView.cpp:116`); `paintEvent` uses the same rule
  for the text (`EffectView.cpp:284-290`) and draws the artwork 1:1 at 60 px, stretched over the taller card
  otherwise (`EffectView.cpp:270-277`); `mouseMoveEvent`'s drag-out threshold is `height()` (`EffectView.cpp:257`),
  which is the same 60 in the normal mode and the real bottom in accessible mode.

Normal mode is unchanged by construction: `max(54, 42+12) = 54`, `max(60, 54+6) = 60`, artwork still drawn at
`(0,0)` 1:1 — pinned by the test's normal-mode branch (`QCOMPARE(view->height(), EffectView::DEFAULT_HEIGHT)`).

## Regression test

`tests/src/gui/EffectRackAddTest.cpp` (the existing effect-rack GUI test; no new test file, so no new registration):

- `theTileKeepsItsNameClearOfTheKnobs` — builds a rack with two placeholder effects (`DummyEffect`, the tile the
  product makes for a missing plug-in, so no plug-in module is needed), then **measures** where the tile draws the
  name: it renders the tile twice through its own `paintEvent`, changing only the model's display name, and takes
  the rectangle of the pixels that differ (`paintedNameRect` → `differingPixels`). It asserts that rect is not
  empty, stays inside the card, and intersects neither knob's rectangle (a knob draws its label inside its own
  rect), then that the mode's height rule holds and that the rack's two tiles do not overlap.
- `theNameStaysOffTheKnobsInAccessibleMode` — accessible mode is captured at process start, so this runs the slot
  above in a fresh process with `ZENE_TEST_ACCESSIBLE=1` (the `KnobAccessibleTargetSizingTest` shape) and asserts
  its exit code. No skip anywhere: each mode asserts its own real property.

Logs (`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-b-granular-shifter-rate-change-v-e7d694fc07a6.r1/logs`):

| # | command | exit | log |
|---|---|---|---|
| 1 | `cmake --build build --target amplifier granularpitchshifter -j4` (the plug-in the finding names, for the screenshots) | 0 | `build-01-plugins.log` |
| 2 | `cmake --build build --target EffectRackAddTest -j4` (test first, no product change) | 0 | `build-02-red.log` |
| 3 | `cd build/tests && ZENE_TEST_ACCESSIBLE=1 ./EffectRackAddTest theTileKeepsItsNameClearOfTheKnobs` — **RED** | **1** | `test-01-red-accessible.log` |
| 4 | `cmake --build build --target zene EffectRackAddTest -j4` | 0 | `build-03-green.log` |
| 5 | `cd build/tests && ZENE_TEST_ACCESSIBLE=1 ./EffectRackAddTest theTileKeepsItsNameClearOfTheKnobs` — GREEN | 0 | `test-02-green-accessible.log` |
| 6 | `cd build/tests && ./EffectRackAddTest` (whole file, standard mode + the accessible child) | 0 | `test-04-green2-whole-file.log` |
| 7 | `ctest -R "EffectRackAddTest\|RackDeferredLifetimeTest\|EffectEditorTeardownTest\|MixerZonesTest\|MixerSelectionIdentityTest\|DesignTokensTest\|KnobKeyboardTest\|EffectHostingMenuTest" --output-on-failure` — 8/8 passed | 0 | `test-06-ctest-family.log` |

RED output (step 3), verbatim:

```
FAIL!  : EffectRackAddTest::theTileKeepsItsNameClearOfTheKnobs() '!name.intersects(knob->geometry())' returned FALSE.
   (the name 5,44 178x14 is drawn over the lmms::gui::Knob's rectangle 18,5 44x44 (label "W/D"))
FAIL!  : EffectRackAddTest::theTileKeepsItsNameClearOfTheKnobs() 'view->height() > EffectView::DEFAULT_HEIGHT' returned FALSE.
   (accessible mode's 44 px knobs still sit on the 60 px card)
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 3287ms
```

### 4b — the proof that the test catches the bug

```
git diff -- src/gui/EffectView.cpp > <logs>/fix.patch            EXIT=0   (patch-01-record.log, 114 lines)
git apply -R <logs>/fix.patch                                    EXIT=0
cmake --build build --target zene EffectRackAddTest -j4          EXIT=0   (build-06-reversed.log)
cd build/tests && ZENE_TEST_ACCESSIBLE=1 ./EffectRackAddTest theTileKeepsItsNameClearOfTheKnobs
                                                                 EXIT=1   (test-07-reversed-accessible.log)
cd build/tests && ./EffectRackAddTest                            EXIT=1   (test-08-reversed-whole-file.log: the parent's
                                                                          driver slot fails on the child's exit code)
git apply <logs>/fix.patch                                       EXIT=0
cmake --build build --target zene EffectRackAddTest -j4          EXIT=0   (build-07-restored.log)
cd build/tests && ./EffectRackAddTest                            EXIT=0   (test-09-restored-whole-file.log, 8 passed)
```

## GUI artifact — the changed entry point driven and seen

- Real binary, accessible mode (`<ui density="accessible"/>` in the config), the folder's own driver
  `logs/scratch/drive_effect_card.py`: `mixer.get_state` → `plugin.load {target: "ch-1", device: "dev-1"}`
  ("Granular Pitch Shifter") → `window.set_view {view: "mix"}` → `window.screenshot`. Command and replies in
  `repro-05-drive-after.log` (EXIT=0). Result: `logs/evidence/mixer-after.png` (sha256 `32a5f631…59a8ad`) — the
  card is now 67 px tall, "W/D  DECAY" on its own row and "Granular Pitch Shifter" below them
  (crop: `logs/scratch/card-after.png`). The pre-fix capture of the same interaction is `mixer-before.png`.
- GUI harness on the fixed binary: `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene <logs>/harness-shots`
  → `PASS: shell control-surface driver (every check held)`, **EXIT=0** (`harness-01-control-shell.log`; the three
  view PNGs are in `logs/harness-shots/`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → every row PASS,
  `RESULT: PASS`, **EXIT=0** — run twice, `gates-01-feature-check.log` (working tree) and
  `gates-02-feature-check.log` (the committed tree, 4 changed files; that is the table below):

```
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

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
   `test-07-reversed-accessible.log` EXIT=1 (two behavioural failures quoted above) and
   `test-08-reversed-whole-file.log` EXIT=1. Restored: `test-02-green-accessible.log` EXIT=0,
   `test-09-restored-whole-file.log` EXIT=0 (8 passed, 0 failed, 0 skipped). The one intermediate honest failure is
   kept: `test-03-green-whole-file.log` EXIT=1 showed the standard-mode card at 61 px, because the knob artwork is
   27 px (not 26) tall — the constant was corrected from 13 to 12, which is why the inherited 54/60 geometry is now
   reproduced exactly.
2. **The test is deterministic.** No wall-clock timing, no sleeps, no races: the "seam" is an injected value — the
   model's display name is set to a string and then to one space, and the two synchronous `QWidget::render()` calls
   are diffed (`paintedNameRect`); the image is pre-filled so unpainted pixels cannot differ. The accessible half
   runs in a `QProcess` whose only bound is `waitForFinished(120000)` (a bound on a child, as
   `KnobAccessibleTargetSizingTest` already uses), and asserts that child's exit code — never a timer.
3. **Cause and complete; every caller and sibling checked.** `EffectView` is constructed in exactly one place,
   `EffectRackView::update()` (`src/gui/EffectRackView.cpp:180`), which stacks the tiles by `view->height()`
   (`:237-238`) and sizes its scroll widget from them (`:244`) — it follows the taller card with no change, and the
   test's `checkTilesDoNotOverlap` pins that two taller tiles do not land on each other. The other two readers of
   the old fixed height were in the same file and were updated with it: the title baseline (`paintEvent`) and the
   drag-out threshold (`mouseMoveEvent`, `DEFAULT_HEIGHT` → `height()`). The artwork, the bypass LED, the Controls
   button and the knobs' positions are untouched, and `Knob`'s own sizing (`src/gui/widgets/Knob.cpp`) was not
   changed.
4. **No collateral damage.** With no accessible mode the card is still 215 x 60, the name's baseline is still 54,
   the artwork is still drawn 1:1 at (0,0) and the drag threshold is still 60 — asserted by the test's normal-mode
   branch. Nothing about saving, loading, the project format, undo or the command set changed (no file under
   `src/core/`, no `Control*` file, no snapshot), so old projects load and render exactly as before, and no new
   limit or check was added that could reject another caller.
5. **ALREADY-FIXED / FALSE-POSITIVE: not claimed.** The verdict is REAL: the defect is in
   `src/gui/EffectView.cpp`'s own painting/sizing and was reproduced on the pre-fix binary
   (`logs/evidence/mixer-before.png`) and by the RED run above.

Realtime, undo and commands: the change is inside a QWidget's constructor and `paintEvent` (GUI thread). Nothing on
the audio path, no allocation/lock/log added to `process`/`play` code; undo and the command surface are untouched
(no control command added, so the `ControlCommandsSnapshot` canary does not move).

## Other findings (not fixed here)

- The tile's **Controls button keeps its 50 x 20 geometry** in accessible mode (`EffectView.cpp`, unchanged
  `ctls_btn->setGeometry(150, 14, 50, 20)`): it is smaller than the 44 px target the rest of accessible mode asks
  for. Out of this finding's scope; in the screenshots it also draws as an outlined box whose label is hard to
  read, which looks like a separate contrast/stylesheet question I did not verify.
- In accessible mode the W/D and DECAY knob **rectangles overlap by 6 px horizontally** (18..62 and 56..100)
  because the tile places them by fixed centres. Their labels and artwork do not overlap, so nothing is drawn over
  anything, but the two hit areas share a 6 px column. Pre-existing, unrelated to the title, not touched.
- `QWidget::setMinimumSize: (/lmms::gui::PositionLine) Negative sizes (0,-32)` is printed by the test harness at
  teardown, before and after this change alike.
