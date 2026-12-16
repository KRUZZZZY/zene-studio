FIXED

# Cluster 4308 — trackpad (pixel-only) wheel events did nothing in most NoteCanvas branches

Finding (Luna patrol, BUG 6): both note-editor wheel handlers read `angleDelta()` only and ignore
`pixelDelta()`, so a trackpad sending pixel-only wheel events could not scroll or zoom the note view.

## Verdict: REAL, partially pre-fixed — the reported plain/Ctrl gesture was already fixed, the residual branches were not

The scout's ALREADY-FIXED reading is correct for the plain vertical scroll and Ctrl zoom only
(commit `b0ad8dd9a5`): at base, `wheelView` already had `pixels = amount == 0 ? event->pixelDelta().y() : 0`
and used it at the Ctrl and plain branches, and `NoteKeyboardView::wheelEvent` already fell back to
`pixelDelta().y()` (`src/gui/noteeditor/NoteEditorParts.cpp:171-175` at base). The existing test
`aTrackpadWheelScrollsAndZoomsWhereAMouseWheelDoes` (`tests/src/gui/NoteEditorTest.cpp:494-515`)
passes at base and pins exactly those branches.

Every other branch still read angle deltas only, so the same pixel-only gesture did nothing there
(base line numbers, read this session before editing):

| Branch | Base evidence | Effect of a pixel-only event |
|---|---|---|
| dispatch / Alt-on-note gate | `src/gui/noteeditor/NoteCanvasKeys.cpp:171-174` — `amount` from `angleDelta()` only, gate `amount != 0` | Alt+trackpad-wheel over a note never reached `wheelOnNote` |
| Alt off-note row height | `:221` — `g.setRowHeight(g.rowHeight() + (amount > 0 ? 1 : -1))` with `amount == 0` for pixels | always shrank rows by 1, whatever the pixel direction |
| Shift / horizontal scroll | `:222-224` — condition `Shift \|\| angleDelta().x() != 0`, body uses `amount` (0 for pixels) | Shift+pixel-Y and plain pixel-X (sideways swipe) moved `scrollTicks` by 0 |

The new regression test failed at base on its first assertion (`g.scrollTicks() < 100` returned
FALSE for Shift+pixel-Y, `test-1.log` / `test-5.log`), which is the residual bug. Verdict: FIXED
(residual), not ALREADY-FIXED, because the title's behaviour — trackpad scrolling/zooming doing
nothing — was still reproducible in those branches.

## Fix (product code, 1 file: `src/gui/noteeditor/NoteCanvasKeys.cpp`)

One effective-delta derivation at the cause, in `NoteCanvas::wheelEvent` (`:169-184` after the fix):
angle first, then pixels, per axis (vertical first, mirroring the existing angle Y-then-X priority),
never both — so no double-counting when a platform sends both. That single `amount` now feeds the
Alt-on-note gate and `wheelOnNote`'s existing notch accumulator (`amount / kWheelNotchAngle`,
`:192`), preserving the one-`note.edit`-per-whole-notch undo behaviour exactly.

`wheelView` (`:213-232` after the fix) reads that effective amount for Ctrl zoom, Alt row height
(sign now follows the pixel direction) and the sideways scroll; a pure pixel-X event
(`sidewaysPixel`, `:220`) now takes the sideways branch like an angle-X event. Plain vertical
scrolling keeps each unit's existing scale: angle notch → `amount / 2`, pixel delta → its pixels
(`:231`), so the already-fixed plain/Ctrl behaviour is unchanged pixel-for-pixel. No header changed
(the only caller of `wheelView` is `wheelEvent`); `zene` and the test target were rebuilt.

Siblings checked: `NoteKeyboardView::wheelEvent` (`src/gui/noteeditor/NoteEditorParts.cpp:171-177`)
already handled `pixelDelta().y()` and has no other branches — left untouched, still consistent
(horizontal wheel input does nothing there for angle deltas either, by the same contract). These are
the only two `wheelEvent` handlers under `src/gui/noteeditor/`. No control command was added or
removed; nothing on the audio thread changed (GUI-thread event handling only, no allocation/lock/log
added); no saved data or project format is touched.

## Regression test

`aTrackpadWheelDrivesEveryBranchPixelOnly` in `tests/src/gui/NoteEditorTest.cpp` (after
`aTrackpadWheelScrollsAndZoomsWhereAMouseWheelDoes`), using `QCoreApplication::sendEvent` with
pixel-only `QWheelEvent`s (`pixelDelta` set, `angleDelta (0,0)`), no sleeps or timing:

| Path | Assertion |
|---|---|
| Shift + pixel-Y `(0,60)` | `scrollTicks` decreases from 100 (was: unchanged) |
| plain pixel-X `(60,0)` sideways swipe | `scrollTicks` decreases from 100 (was: unchanged) |
| Alt off-note pixel-Y `(0,60)` then `(0,-60)` | `rowHeight` +1 then −1 (was: −1 for both) |
| Alt on-note pixel-Y `(0,120)` | velocity 100 → 105, one notch through the existing accumulator (was: unchanged) |

After the assertions, an env-gated (`ZENE_CLUSTER_4308_SCREENSHOT`) capture drives ten more Alt
pixel wheels off-note (rows grow visibly), frames the notes, and captures the editor with the
product's own `window.screenshot` command (grab() fallback) — the repo pattern used by
`ChannelPickDialogTest`/`CommandPaletteTest`. I opened the PNG: it shows the piano roll with C5, D5
and E5 notes in enlarged rows and their velocity stems, sha256
`565ddd4aad9d948cbec4c73f5b13077f6a2270e678008edb98463cbd4b800b1c`
(`logs/screenshot-4308.png`, driver run in `test-7-screenshot.log`, exit 0).

## Commands and exit codes (from the logs in the run's log folder)

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target NoteEditorTest -j4` (new test, no fix) | 0 | `build-1.log` |
| `ctest -R '^NoteEditorTest$' --output-on-failure` (no fix) | **8** — `FAIL! aTrackpadWheelDrivesEveryBranchPixelOnly(): 'g.scrollTicks() < 100' returned FALSE`; the pre-existing trackpad test PASSes | `test-1.log` |
| `cmake --build build --target NoteEditorTest zene -j4` (fix applied) | 0 | `build-2.log` |
| `ctest -R '^NoteEditorTest$' --output-on-failure` | 0 | `test-2.log` |
| 4b: `git diff -- src/gui/noteeditor/NoteCanvasKeys.cpp > logs/fix.patch` (0), `git apply -R logs/fix.patch` (0), rebuild (0, `build-3.log`) | 0 | |
| 4b red: `ctest -R '^NoteEditorTest$' --output-on-failure` without the fix | **8** (`FAIL! ... 'g.scrollTicks() < 100'`) | `test-3.log` |
| 4b: `git apply logs/fix.patch` (0), rebuild `NoteEditorTest zene` (0, `build-4.log`), ctest | 0 | `test-4.log` |
| 4b redone after the screenshot-framing tweak to the test: `git apply -R` (0), rebuild (0, `build-5.log`), ctest without fix | **8** — same FAIL line, `Totals: 61 passed, 1 failed` | `test-5.log` |
| `git apply logs/fix.patch` (0), rebuild (0, `build-6.log`), `ctest -R '^NoteEditorTest$' --output-on-failure` | 0 | `test-6.log` |
| `ZENE_CLUSTER_4308_SCREENSHOT=logs/screenshot-4308.png build/tests/NoteEditorTest aTrackpadWheelDrivesEveryBranchPixelOnly` | 0 — PASS, PNG written | `test-7-screenshot.log` |
| `python3 .../qwen/feature_check.py <worktree>` (unpiped) | 0 — PASS on all 8 rows (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` no new item, `file-length` no new item) | `feature-check-1.log` |

Registration: `src/gui/noteeditor/NoteCanvasKeys.cpp` is already in `tests/fork-sources.txt`
(no new product file); the changed inherited test file got a reason line in
`tests/upstream-modifications.txt` (`cluster 4308: ...`), same commit, file ends with a newline.
The `fork-sources` and `all-sources-reproduce` gates pass (above).

## Self-check

- **Decision with evidence:** REAL (residual) — quoted base lines in the verdict table; the
  pre-existing plain/Ctrl fix is cited, not claimed as mine. The new test FAILs at base on the
  Shift branch (`test-1.log`, `test-5.log`).
- **Regression test fails without / passes with the fix:** round-1 step-4b loop recorded twice above —
  red exit 8 (`test-3.log`, `test-5.log`), green exit 0 (`test-4.log`, `test-6.log`), final test
  version included; round-2 loop for `aZeroDeltaScrollPhaseWheelDoesNotShrinkRows` — red exit 8
  (`4308.r2/logs/test-1.log`, `test-3.log`: rowHeight 31 vs 32), green exit 0 (`test-2.log`,
  `test-4.log`). Deterministic: synthetic `QWheelEvent` injection via `sendEvent` with injected
  deltas/phases, no sleeps, no wall clock; assertions are on grid state read immediately after the
  synchronous handler.
- **Fix at the cause, siblings consistent:** single effective-delta derivation in `wheelEvent`
  feeding both the Alt gate/`wheelOnNote` accumulator and `wheelView`; angle keeps priority so
  both-present events are not double-counted; plain-vertical unit scales preserved; keyboard
  handler checked (`NoteEditorParts.cpp:171-177`, already pixel-aware, no other branches).
  Round 2: the zero-amount guard (`NoteCanvasKeys.cpp:178`) sits at that same single derivation, so
  every branch behind it — Alt-on-note included — inherits the no-op; the keyboard handler's
  zero-delta case already subtracts 0 and needs no guard.
- **No collateral damage:** angle-delta behaviour is unchanged in every branch (same amount, same
  formulas); no save format, command schema or limit touched; the full `NoteEditorTest` family
  passes (62 slots, exit 0) including `anAltWheelMovesTheVelocityAsFarAsTheNotchesWent` which pins
  the mouse-notch accumulator.
- **Realtime / undo / commands:** GUI-thread wheel handling only; no new allocation, lock, log or
  audio-thread code; Alt-on-note still emits at most one `note.edit` per accumulated whole notch
  (120 pixel units = one notch, the same numeric convention the pre-existing fix used for zoom);
  no control command added (snapshot canary unmoved — `no-tautology`/`complexity` gates pass).
- **GUI proof:** screenshot artifact above, captured by driving the canvas widget itself with
  pixel-only wheel events (`window.screenshot`, fallback `grab()`), opened and checked this session.
  `zene` rebuilt green (`build-6.log`).
- **Not verified:** a physical trackpad was not used; the claim rests on Qt's documented
  pixelDelta/angleDelta split exercised through synthetic events. TSan does not run on this box;
  no threaded code changed, so the realtime reasoning is static.

## Round 2 (reviewer send-back): zero-delta ScrollBegin/ScrollEnd must be no-ops

At round-1 HEAD (`5ce11f00d6`), a wheel event with both deltas zero reached the Alt off-note
branch in `wheelView`, whose `(amount > 0 ? 1 : -1)` sign turned `amount == 0` into a row-height
step down — so each null ScrollBegin/ScrollEnd shrank the rows by 1. Fix, in
`NoteCanvas::wheelEvent` (`src/gui/noteeditor/NoteCanvasKeys.cpp:175-178`): after deriving the one
effective `amount`, `if (amount == 0) { event->accept(); return; }` — `amount` is zero exactly when
`angleDelta()` and `pixelDelta()` are both `(0,0)`, so the guard makes those events no-ops before
dispatch in every branch (Alt sign, Ctrl zoom, Shift/sideways and plain scroll alike), without
emitting `stateChanged`. The keyboard handler (`NoteEditorParts.cpp:171-177`) needs no guard: with
both deltas zero it subtracts 0 from `scrollY`, already a no-op, and it has no Alt branch.

New regression slot `aZeroDeltaScrollPhaseWheelDoesNotShrinkRows`
(`tests/src/gui/NoteEditorTest.cpp`, after `aTrackpadWheelDrivesEveryBranchPixelOnly`): sends
Alt-modifier `QWheelEvent`s off-note at (300,100) with `pixelDelta (0,0)`, `angleDelta (0,0)`,
`phase = Qt::ScrollBegin` then `Qt::ScrollEnd`, asserting `rowHeight` unchanged after each. At
round-1 HEAD it fails on the first event (32 → 31); with the guard both pass. Deterministic:
synthetic `sendEvent`, injected phase/deltas, no sleeps or wall clock.

Round-2 commands (log folder `4308.r2/logs`, copied exit codes):

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target NoteEditorTest -j4` (new slot, no guard) | 0 | `build-1.log` |
| `ctest -R '^NoteEditorTest$' --output-on-failure` (no guard) | **8** — `FAIL! aZeroDeltaScrollPhaseWheelDoesNotShrinkRows()`, Actual rowHeight 31; `Totals: 62 passed, 1 failed` | `test-1.log` |
| `cmake --build build --target NoteEditorTest zene -j4` (guard added) | 0 | `build-2.log` |
| `ctest -R '^NoteEditorTest$' --output-on-failure` | 0 | `test-2.log` |
| 4b: `git diff -- src/gui/noteeditor/NoteCanvasKeys.cpp > 4308.r2/logs/fix.patch` (0), `git apply -R` (0), rebuild (0) | 0 | `build-3.log` |
| 4b red: ctest without the guard | **8** — Actual rowHeight 31, Expected 32 | `test-3.log` |
| 4b: `git apply fix.patch` (0), rebuild `NoteEditorTest zene` (0), ctest | 0 | `build-4.log`, `test-4.log` |
| `ZENE_CLUSTER_4308_SCREENSHOT=4308.r2/logs/screenshot-4308.png build/tests/NoteEditorTest aTrackpadWheelDrivesEveryBranchPixelOnly` | 0 — PASS, PNG re-captured, same sha256 `565ddd4a…b800b1c`, opened and checked this session | `test-5-screenshot.log` |

## Other findings

- Other editors still read `angleDelta()` only (`src/gui/ArrangerNavigator.cpp:195`,
  `src/gui/SampleSelectionView.cpp:284`, `src/gui/editors/PianoRoll.cpp:4223`,
  `src/gui/editors/AutomationEditor.cpp:1581` at base). They are outside this finding's named files
  and were not changed here; if the train wants full parity, the same one-line effective-delta
  derivation applies per handler.
