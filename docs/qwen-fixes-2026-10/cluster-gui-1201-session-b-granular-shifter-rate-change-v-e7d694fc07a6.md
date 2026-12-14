FIXED

# gui-1201 session B — the Granular Pitch Shifter's name drawn across the knob labels (V03)

Cluster: `gui-1201-session-b-granular-shifter-rate-change-v-e7d694fc07a6` (finding 050/m0-train-58, chunk-05, V03)
Product file: `src/gui/EffectView.cpp` (upstream-inherited; ledger entry in `tests/upstream-modifications.txt`)

Round 1 was sent back for the proof manifest, not the fix: one artifact path was written relative (so the check
looked for `<worktree>/gates-02-feature-check.log`) and the manifest was in the round-1 log folder. This round
re-ran every step from scratch with the logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-b-granular-shifter-rate-change-v-e7d694fc07a6.r2/logs`
and the manifest at `…r2/logs/proof.json`, every path absolute and every `sha256` computed from the file on disk.

## What the defect is, and why

`EffectView` is the effect tile the rack draws (`EffectRackView::update()` builds one per effect and stacks them).
It was a fixed 215 x 60 card whose own `paintEvent` drew the effect's name on the bottom strip
(`p.drawText(6, 55, …)` shadow, `p.drawText(5, 54, …)` text — the finding's line 236; at this branch's base the
pair is `src/gui/EffectView.cpp:240-241`), while the W/D and DECAY knobs sit at y 5 and draw their labels at the
bottom of their own rectangles.

- Normal mode: a knob is 37 px tall (the brightness-26 artwork is 27 x 27 px and `Knob::updateFixedSize()` adds
  its 10 px label strip), so its bounds end at 42 and the name's ink (measured: `5,44 178x14`) clears them.
- Accessible mode sizes every knob to at least `tokens::targetSize()` (`src/gui/widgets/Knob.cpp:179-189`), 44 px
  here, so the same knob's bounds end at 49 while the name still started at 44: **two rows of text drawn over each
  other** — "Granular Pitch Shifter" straight through "W/D" and "DECAY".

Reproduced on the real binary before the fix (`build/zene`, `<ui density="accessible"/>`, `plugin.load` the
Granular Pitch Shifter onto the Master channel, `window.set_view mix`, `window.screenshot`):
`…r2/logs/evidence/mixer-before.png` (sha256 `022abdf9…a455e4f1`), crop `…r2/logs/scratch/card-before.png`.

Verdict: **REAL**. The cause is the tile, not the plug-in: the card's height was a constant while the height of the
things inside it is a knob's decision.

## The fix (one file, at the cause)

`src/gui/EffectView.cpp`:

- `titleBaselineFor(knobBottom)` — the name's baseline is `max(54, knobBottom + 12)`: the inherited 54 while the
  knobs end at 42, lower when they reach further down (accessible mode: 49 → 61).
- `cardHeightFor(knobBottom)` — the card is `max(60, baseline + 6)`: the inherited 60 px, or as tall as the strip
  the name needs (accessible mode: 67).
- `knobBottomOf(wetDry, autoQuit)` — the bounds come from the knobs' own `geometry()`, so a change to a knob's
  target, font or label moves the name with it instead of re-introducing the overlap.
- The constructor sizes the card after the knobs exist (`:116`); `paintEvent` uses the same rule for the text
  (`:284-290`) and draws the artwork 1:1 at 60 px, stretched over the taller card otherwise (`:270-277`);
  `mouseMoveEvent`'s drag-out threshold is `height()` (`:257`) — the same 60 in normal mode.

Normal mode is unchanged by construction (`max(54, 42+12) = 54`, `max(60, 54+6) = 60`, artwork still at `(0,0)`
1:1) and the test pins it (`QCOMPARE(view->height(), int{EffectView::DEFAULT_HEIGHT})`).

## Regression test

`tests/src/gui/EffectRackAddTest.cpp` (the existing effect-rack GUI test — no new test file, so no new
registration):

- `theTileKeepsItsNameClearOfTheKnobs` builds a rack with two placeholder effects (`DummyEffect`, the tile the
  product makes for a device whose plug-in is missing, so no plug-in module is needed) and **measures** where the
  tile draws the name: it renders the tile twice through its own `paintEvent`, changing only the model's display
  name (a string, then one space), and takes the rectangle of the pixels that differ (`paintedNameRect` →
  `differingPixels`). It asserts that rectangle is not empty, stays inside the card, and intersects neither knob's
  rectangle (a knob draws its label inside its own rect), then that the mode's height rule holds and the rack's two
  tiles do not overlap.
- `theNameStaysOffTheKnobsInAccessibleMode` runs the slot above in a fresh process with `ZENE_TEST_ACCESSIBLE=1`
  (the `KnobAccessibleTargetSizingTest` shape) and asserts its exit code, because accessible mode is captured once
  at process start. No skip anywhere: each mode asserts its own property.

## Commands and EXIT codes (all logs in `…r2/logs`)

| # | command | exit | log |
|---|---|---|---|
| 1 | `git diff e7d694fc07 HEAD -- src/gui/EffectView.cpp > fix.patch` (product file only) | 0 | `patch-01-record.log` |
| 2 | `git apply -R fix.patch` (fix reversed in the working tree) | 0 | `patch-01-record.log` |
| 3 | `cmake --build build --target zene EffectRackAddTest -j4` | 0 | `build-01-reversed.log` |
| 4 | `cd build/tests && ZENE_TEST_ACCESSIBLE=1 ./EffectRackAddTest theTileKeepsItsNameClearOfTheKnobs` — **RED** | **1** | `test-01-red-accessible.log` |
| 5 | `cd build/tests && ./EffectRackAddTest` — **RED** (whole file; the driver slot fails on the child) | **1** | `test-02-red-whole-file.log` |
| 6 | `python3 drive_effect_card.py "$PWD" evidence before` — the defect on the reverted binary | 0 | `repro-01-before.log` |
| 7 | `git apply fix.patch` (fix restored) | 0 | `patch-01-record.log` |
| 8 | `cmake --build build --target zene EffectRackAddTest -j4` | 0 | `build-02-restored.log` |
| 9 | `cd build/tests && ZENE_TEST_ACCESSIBLE=1 ./EffectRackAddTest theTileKeepsItsNameClearOfTheKnobs` — GREEN | 0 | `test-03-green-accessible.log` |
| 10 | `cd build/tests && ./EffectRackAddTest` — GREEN, 8 passed, 0 failed, 0 skipped | 0 | `test-04-green-whole-file.log` |
| 11 | `ctest -R "EffectRackAddTest\|RackDeferredLifetimeTest\|EffectEditorTeardownTest\|MixerZonesTest\|MixerSelectionIdentityTest\|DesignTokensTest\|KnobKeyboardTest\|EffectHostingMenuTest" --output-on-failure` — 8/8 | 0 | `test-05-ctest-family.log` |
| 12 | `python3 drive_effect_card.py "$PWD" evidence after` — the fixed state | 0 | `repro-02-after.log` |
| 13 | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene harness-shots` (GUI harness) | 0 | `harness-01-control-shell.log` |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-01-feature-check.log` |

RED output (step 4), verbatim:

```
FAIL!  : EffectRackAddTest::theTileKeepsItsNameClearOfTheKnobs() '!name.intersects(knob->geometry())' returned FALSE.
   (the name 5,44 178x14 is drawn over the lmms::gui::Knob's rectangle 18,5 44x44 (label "W/D"))
FAIL!  : EffectRackAddTest::theTileKeepsItsNameClearOfTheKnobs() 'view->height() > EffectView::DEFAULT_HEIGHT' returned FALSE.
   (accessible mode's 44 px knobs still sit on the 60 px card)
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 3557ms
```

4b, as one sequence (steps 1–10 above): reversed → `test-01` **EXIT=1**, `test-02` **EXIT=1**; restored →
`test-03` **EXIT=0**, `test-04` **EXIT=0** (8 passed, 0 failed, 0 skipped).

## GUI artifact — the changed entry point driven and seen

- Driver (scratch, `…r2/logs/scratch/drive_effect_card.py`): `mixer.get_state` → `plugin.load {target: "ch-1"
  (Master), device: "dev-1" (Granular Pitch Shifter)}` → `window.set_view {view: "mix"}` → `window.screenshot`.
  Before (reverted binary): `evidence/mixer-before.png`, sha256 `022abdf9badefcc7a2cc73d96c3ad38d85d38c2a5addb87a7c3405e0a455e4f1`.
  After (fixed binary): `evidence/mixer-after.png`, sha256 `df481bfc09212d10895df5e7dc3b0d7221d9d7d115d0b3c959dc1cb10fb53d14`
  — the card is 67 px tall, "W/D  DECAY" on one row and "Granular Pitch Shifter" below them
  (crops: `scratch/card-before.png`, `scratch/card-after.png`).
- GUI harness on the fixed binary: `PASS: shell control-surface driver (every check held)`, **EXIT=0**
  (`harness-01-control-shell.log`; three view PNGs in `harness-shots/`).

## Gates

`…r2/logs/gates-01-feature-check.log`, **EXIT=0** (base `e7d694fc0`, 4 changed files):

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
   `test-01-red-accessible.log` **EXIT=1** and `test-02-red-whole-file.log` **EXIT=1** (the two behavioural
   failures are quoted above). Restored: `test-03-green-accessible.log` **EXIT=0** (3 passed) and
   `test-04-green-whole-file.log` **EXIT=0** (8 passed, 0 failed, 0 skipped). The reversal is the product hunk only
   (`fix.patch`, `git diff e7d694fc07 HEAD -- src/gui/EffectView.cpp`, sha256 `33d24308…5bdd69`), applied and
   reversed with `git apply` (both EXIT=0, `patch-01-record.log`).
2. **The test is deterministic.** No wall-clock timing, no sleeps, no races. The seam is an injected value: the
   model's display name is set to a string and then to one space, and two synchronous `QWidget::render()` calls of
   the same widget are diffed (`paintedNameRect`); the image is pre-filled so pixels the widget does not paint
   cannot differ. The accessible half runs in a `QProcess` whose only bound is `waitForFinished(120000)` — a bound
   on a child process, as `KnobAccessibleTargetSizingTest` already uses — and the parent asserts that child's exit
   code; nothing waits on a timer.
3. **Cause and complete; every caller and sibling checked.** `EffectView` is constructed in exactly one place,
   `EffectRackView::update()` (`src/gui/EffectRackView.cpp:180`), which stacks the tiles by `view->height()`
   (`:237-238`) and sizes its scroll widget from them (`:244`) — it follows the taller card with no change, and
   `checkTilesDoNotOverlap` pins that two taller tiles do not land on each other. The other two readers of the old
   constant were in the same file and moved with it: the title baseline (`paintEvent`) and the drag-out threshold
   (`mouseMoveEvent`, `DEFAULT_HEIGHT` → `height()`). The artwork, bypass LED, Controls button and knob positions
   are untouched; `Knob`'s own sizing was not changed.
4. **No collateral damage.** In normal mode the card is still 215 x 60, the baseline is still 54, the artwork is
   still drawn 1:1 at (0,0) and the drag threshold is still 60 — asserted by the test's normal-mode branch and by
   the whole-file green run, whose other four slots (the device picker, the chain LED, the track resolver) still
   pass. Nothing about saving, loading, the project format, undo or the command set changed (no `src/core/` file, no
   `Control*` file, no snapshot), so old projects load and render exactly as before; no new limit or check was
   added that could reject another caller.
5. **ALREADY-FIXED / FALSE-POSITIVE: not claimed.** The verdict is REAL: the defect is `EffectView`'s own painting
   and sizing, reproduced on the reverted binary in this session (`evidence/mixer-before.png`) and by the RED run.

Realtime, undo and commands: the change is inside a QWidget constructor and `paintEvent` (GUI thread). Nothing on the
audio path, no allocation/lock/log added to `process`/`play` code; undo and the command surface are untouched (no
control command added, so the `ControlCommandsSnapshot` canary does not move).

## Other findings (not fixed here)

- The tile's **Controls button keeps its 50 x 20 geometry** in accessible mode (unchanged
  `ctls_btn->setGeometry(150, 14, 50, 20)`), smaller than the 44 px target the rest of accessible mode asks for.
  Out of this finding's scope; in the screenshots it also draws as an outlined box whose label is hard to read,
  which looks like a separate contrast/stylesheet question I did not verify.
- In accessible mode the W/D and DECAY knob **rectangles overlap by 6 px horizontally** (18..62 and 56..100) because
  the tile places them by fixed centres. Their labels and artwork do not overlap, so nothing is drawn over
  anything, but the two hit areas share a 6 px column. Pre-existing, unrelated to the title, not touched.
- `QWidget::setMinimumSize: (/lmms::gui::PositionLine) Negative sizes (0,-32)` is printed by the test harness at
  teardown, before and after this change alike.
