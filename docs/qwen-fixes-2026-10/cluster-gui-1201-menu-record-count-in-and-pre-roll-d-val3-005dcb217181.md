FIXED

# gui-1201: Record Mode elided in the main transport

## Finding and verdict

**REAL.** On a fresh project at the shell's 1600 x 1000 working size the main transport painted the record
mode as `Overd…` instead of `Overdub` (and the CPU readout as `1…`). Reproduced this session against the
real `build/zene` binary over the control socket (`window.screenshot`), and measured field by field.

## Root cause

`src/gui/shell/TransportReadouts.cpp:120` `ReadoutField::sizeHint()` reserved the value's width from
`QFontMetrics::horizontalAdvance()`, which reports **whole pixels** (a rounded int). `paintEvent()`
(`src/gui/shell/TransportReadouts.cpp:150` inner rect, `:160` the value) then asks
`QFontMetrics::elidedText(value, Qt::ElideRight, inner.width())`, and that compares the **exact fractional**
laid-out width (Qt 6 docs, `qfontmetrics.html`: "If the string text is wider than width, returns an elided
version"). When the fractional part rounds down, a field laid out at its own `sizeHint()` is a fraction of
a pixel short of its own value and paints an ellipsis.

Measured on the running binary (instrumented paint, log `readouts.txt`; each field's own width against its
own hint, and the integer against the exact advance):

```
READOUT Rec mode width=98 inner=82 hint=98 valueAdv=82 exactAdv=82.281 elided=Overd… captionAdv=52
READOUT CPU      width=44 inner=28 hint=44 valueAdv=28 exactAdv=28.156 elided=1…     captionAdv=21
READOUT Time     width=92 inner=76 hint=92 valueAdv=76 exactAdv=75.594 elided=-      captionAdv=24
READOUT Master   width=70 inner=54 hint=70 valueAdv=54 exactAdv=53.969 elided=-      captionAdv=42
```

So this was **not** the strip squeezing the readouts: every field had exactly its size hint (width == hint
for all ten), and the strip had a wide empty stretch after LUFS (last readout ends near x=830 of 1600, the
right-hand buttons start near x=1410). The two fields whose fractional advance rounded down were the only
two that elided.

## Fix

`src/gui/shell/TransportReadouts.cpp:120-132`: `sizeHint()` now measures with `QFontMetricsF` and rounds
**up** (`std::ceil`) for both the value and the caption, so the hint is never below the exact advance the
paint compares against. `#include <QFontMetricsF>` added at `:30`. Nothing else changes: the paint, the
bindings, the drag/wheel/typed edit, the journal step and the elision fallback for a genuinely narrow field
(kept, and still proven by `DevicePanelTest::theInspectorElidesAValueTooLongForItsField`) are untouched.

Siblings of the changed function: `ReadoutField` is also used by `DeviceCard` (device panel cards),
`InspectorClipFields` (Start/Length/Offset/Key/Velocity), `InspectorPanel` (Gain) and `ModulatorCard` (Rate);
each gains at most 1 px of hint and no other code reads `sizeHint()`. Their tests pass (below).

## Verification

Reproduction driver (starts the real binary under `QT_QPA_PLATFORM=offscreen` with a control socket and
asks the product's own `window.screenshot`): `logs/repro.py`.

```
QT_QPA_PLATFORM=offscreen python3 $LOGS/repro.py repro-header.png            EXIT=0   (logs/repro-1.log)
QT_QPA_PLATFORM=offscreen python3 $LOGS/repro.py after-header.png            EXIT=0   (logs/repro-after-1.log)
```

`repro-header.png` (before) shows `REC MODE Overd…` and `CPU 1…`; `after-header.png` (after) shows
`REC MODE Overdub` and `CPU 0%`.

Regression test: `RecordModeMenuTest::theRecModeReadoutPaintsItsWholeValueAtItsOwnSizeHint`
(`tests/src/gui/RecordModeMenuTest.cpp`). It lays the readouts out at their size hint (the header's
situation), then for each of the three modes chooses it through **the field's own right-click action**
(`field->actions().at(mode)->trigger()`), lets `TransportReadouts::tick()` sync the label, and requires the
painted value to be the whole value.

### 4b - the test catches the bug (RED then GREEN, product hunks only)

```
git diff -- src/gui/shell/TransportReadouts.cpp > $LOGS/fix.patch     EXIT=0
git apply -R $LOGS/fix.patch                                          EXIT=0
cmake --build build --target RecordModeMenuTest -j4                   EXIT=0   (logs/build-4b-revert.log)
cd build/tests && ctest -R "^RecordModeMenuTest$" --output-on-failure  RED_EXIT=8 (logs/test-4b-red.log)
    FAIL!  : RecordModeMenuTest::theRecModeReadoutPaintsItsWholeValueAtItsOwnSizeHint()
             'paintedValue(field) == field->valueText()' returned FALSE.
             (the header paints "Overdub" as "Overd…" in the 98 px its own size hint asks for)
git apply $LOGS/fix.patch                                             EXIT=0
cmake --build build --target zene RecordModeMenuTest -j4              EXIT=0   (logs/build-4b-reapply.log)
cd build/tests && ctest -R "^RecordModeMenuTest$" --output-on-failure  GREEN_EXIT=0 (logs/test-4b-green.log)
```

The first RED run (before the fix was written, `logs/test-red-2.log`) failed with the same assertion,
EXIT=8.

### Family and GUI harness

```
cd build/tests && ctest -R "^(RecordModeMenuTest|DevicePanelTest|CpuDiagnosticsDialogTest|AccessibleShellSizingTest|ControlShell|ControlCpuDiagnostics)$" --output-on-failure
    EXIT=0  (logs/test-final-family.log; 6/6 passed, including ControlShell - the shell driven end to end
             over the socket - and the DevicePanelTest elision regression)
```

`RecordRemainingTest` fails on this box with `'live.ok' returned FALSE. (cannot measure the volume holding
'/home/kruzzzzy/Documents/Zene Studio')` - an unrelated environment failure (the configured working
directory does not exist here). It fails identically with the product fix reverted
(`logs/test-4b-recordremaining.log`, EXIT=8), so it is not caused by this change. See Other findings.

### Gates

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>     EXIT=0  (logs/gates-1.log)
RESULT: PASS   (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
                no-tautology, doc-figures, complexity, file-length)
```

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `logs/test-4b-red.log` EXIT=8 (message above). Restored: `logs/test-4b-green.log` EXIT=0. The same
   failure was seen before the fix existed (`logs/test-red-2.log`, EXIT=8).
2. **Deterministic: no wall-clock timing, sleeps or races.** No timer, sleep or event-loop wait in the test.
   The mode is injected through the readout's own three `QAction`s and applied by an exact count of
   `TransportReadouts::tick()` calls (15, the readouts' own once-per-15-ticks `syncRecordMode`); the widths
   come from `readouts.resize(readouts.sizeHint())` plus `layout()->activate()` (synchronous), never from a
   shown window or a window manager.
3. **Fix at the cause and complete; every caller and sibling checked.** The cause is the hint measured with
   whole pixels (`horizontalAdvance`) against the paint's fractional comparison; both value and caption are
   now rounded up. `ReadoutField`'s other users - `DeviceCard`, `InspectorClipFields` (Start/Length/Offset/
   Key/Velocity), `InspectorPanel` (Gain), `ModulatorCard` (Rate) - only receive a hint that is 0-1 px larger,
   never smaller, and no other code reads `sizeHint()`; `DevicePanelTest` (which drives those fields) passes.
   The elision fallback for a field the layout does make narrower is unchanged and its regression
   (`DevicePanelTest::theInspectorElidesAValueTooLongForItsField`) still passes.
4. **No collateral damage.** No serialisation, project data or command changes: this is layout geometry
   only, so old projects load exactly as before and no data round-trips differently. No new limit or check
   rejects another caller. `AccessibleShellSizingTest` (the 1600 px shell sizing bound) passes, and
   `ControlShell` (the shell rendered and driven end to end) passes.
5. **Verdict is not ALREADY-FIXED or FALSE-POSITIVE** - n/a; the code evidence above shows the defect was
   present at `src/gui/shell/TransportReadouts.cpp:120` before the change.

One incident, for honesty: an intermediate build failed with `invalid use of incomplete type 'class
QLayout'` (EXIT=2, `logs/build-final-1.log`) after an include was trimmed, and the `ctest` run right after it
reported a pass from the stale binary. The include was restored (`#include <QLayout>`), the target rebuilt
(`logs/build-final-2.log` EXIT=0) and the test re-run against the fresh binary
(`logs/test-final-2.log` EXIT=0). No result in this report comes from that stale run.

## Other findings

- `RecordRemainingTest::theReadoutShowsTheCommandTheAgentsAreShown` fails on this machine because
  `record.remaining` refuses with "cannot measure the volume holding '/home/kruzzzzy/Documents/Zene
  Studio'" (that path does not exist, and the test runs without a throwaway HOME). Pre-existing and
  environment-dependent; proven unrelated by the identical failure with the product fix reverted.
