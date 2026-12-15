FIXED

# Cluster new-p16-148 — Advancing the controller cursor can wrap to the clip start

Finding: `src/gui/noteeditor/NoteLaneKeys.cpp` (Luna patrol, "BUG 5", historical lines 281-285).

## Verdict and evidence

**FIXED.** `ControllerKeys::step()` added the grid step in `int` before clamping:

- Before the fix, `src/gui/noteeditor/NoteLaneKeys.cpp:296-300` (now `:300-305`, the code shown below):
  ```cpp
  const int length = static_cast<int>(m_editor->clip()->length().getTicks());
  m_tick = std::clamp(m_tick + direction * std::max(1, state().gridTicks), 0, std::max(0, length - 1));
  ```
  `m_tick` is an `int` (`:364`, `int m_tick = 0;`), `direction` is `int`, and `state().gridTicks`
  is an `int` (`include/NoteEditor.h:88`). With the cursor at the clip's last tick, `m_tick +
  gridTicks` can leave `int`'s range; that is signed overflow (UB), and the wrapped, negative value
  is then clamped to 0 — the clip's start.

Reachability: the cursor reaches the clip's last tick with `End`, which is
`std::max(0, static_cast<int>(m_editor->clip()->length().getTicks()) - 1)` (`:276`); the clip's length
is a `tick_t`, i.e. `std::int32_t` (`include/LmmsTypes.h:35`). Commands bound a clip's length to
`MaxSongLength = 9999 * DefaultTicksPerBar` = 1,919,808 ticks (`include/Song.h:81`), but the **load path
does not**: `MidiClip::loadSettings` reads `len` with `toInt()` and no song-length clamp, and calls
`changeLength(len)` for any positive value (`src/tracks/MidiClip.cpp:553-561`). A project file carrying
`len="2147483646"` therefore opens a clip whose last tick is 2,147,483,645 — within one 12-tick grid
step of `INT32_MAX`, and `Right` overflowed there.

The failure was reproduced in this session before the fix (log `test-1-red.log`, EXIT=8): after `End`
the lane read `"cc:1 at 11184811.3.3.5: 64"` (tick 2,147,483,645); after `Right` it read
`"cc:1 at 1.1.1: 64"` (tick 0).

## The change

`src/gui/noteeditor/NoteLaneKeys.cpp:300-305` — `step()` does the addition in `std::int64_t` and clamps
there, then stores the bounded result back into the `int`:

```cpp
const std::int64_t last = std::max<std::int64_t>(0, static_cast<std::int64_t>(m_editor->clip()->length().getTicks()) - 1);
const std::int64_t moved = static_cast<std::int64_t>(m_tick) + static_cast<std::int64_t>(direction) * std::max(1, state().gridTicks);
m_tick = static_cast<int>(std::clamp<std::int64_t>(moved, 0, last));
```

Plus `#include <cstdint>` (`:28`). Every input that did not overflow produces exactly the same tick as
before (the widened sum equals the old `int` sum); the clamp bound is unchanged (`[0, length-1]`, and
still `[0,0]` for a zero-length clip). No command, schema, undo step or audio-path code was touched: the
handler assigns one `int` and calls `m_lane->update()` through the existing event filter.

Siblings checked (same family, all stay consistent):

- `ControllerKeys::toPoint()` (`:317-329`) sets `m_tick` from a `ControllerPoint::tick`, itself a
  `tick_t` (`include/MidiClipControllers.h:44`), so it cannot exceed the clamp range; `Home`/`End`
  (`:275-276`) assign without arithmetic. Only `step()` added to the cursor.
- `ExpressionKeys` (same file) walks notes, not ticks; the note area's own step is
  `NoteCanvas::nudgeForKey` (`src/gui/noteeditor/NoteCanvasKeys.cpp:108`), whose sum is computed by the
  `note.edit` command and validated there, not clamped in the GUI.
- Not changed, different cluster and file (same latent class, reported under *Other findings*):
  `AutomationEditor::moveKeyPoint` (`src/gui/editors/AutomationEditorKeys.cpp:150`) and
  `CompSwipeStrip`'s key cursor (`src/gui/CompSwipeStrip.cpp:473`, a subtraction from a bounded tick).

## Test matrix

| path | case | expected |
| --- | --- | --- |
| normal | `Right`/`Left` inside the clip at grid 12 | the cursor moves exactly one grid step (asserted by `Left` after `End`; the existing `theControllerLaneEditsPointsAtItsCursor` covers `0 -> 12`) |
| failure | cursor at `length-1` = 2,147,483,645, `Right` with grid 12 | the cursor stays at the end — the pre-fix code landed on tick 0 |
| exhaustion | `Home` then `Left`, and `Right` at the end | both stay where they are; no negative tick |
| reconfiguration | controller lane chosen/cleared and `setGridTicks(12)` on the same editor | the lane handler follows the chosen lane and the new grid (`value()` reports `cc:1 at ...`) |
| audio thread | `step()` runs only from the lane's GUI key filter | no allocation, lock, wait, I/O or signal: one `int64` subtraction/add, `std::clamp`, one `int` store, then `QWidget::update()` as before |
| platform | pure `<algorithm>`/`<cstdint>` arithmetic, no Qt-6-only API | builds with Qt 5.15/MSC too; nothing platform-specific added |

The regression target and its dependencies exist: `CanvasKeyboardTest` is a registered ctest target
(#475, built at `build/tests/CanvasKeyboardTest`), `NoteEditorState::gridTicks`,
`MidiClip::changeLength`/`setAutoResize`, `ControllerLaneView` (`setObjectName("noteControllerLane")`)
and `a11y::canvasValue` are all present and used by the neighbouring slots.

## Regression test

`tests/src/gui/CanvasKeyboardTest.cpp:405` — slot `aGridStepPastTheLastTickStaysAtTheEnd()`. It drives
the real lane widget with `QTest::keyClick` (the same path a user's key press takes: the lane's event
filter claims it and `ControllerKeys::handle`/`move`/`step` run), against a clip whose length is
`tick_t::max() - 1` — the state `MidiClip::loadSettings` produces from such a file — and asserts the
lane's accessible value (`a11y::canvasValue`, i.e. `ControllerKeys::value()`) is unchanged by a step
past the end, changes on a step back, and is unchanged by `Left` at tick 0. Deterministic: no timing,
sleeps, threads or injected clock; only Qt key events and the resulting readout.

Round 2 adds the capture seam to the same slot (not a second test): `captureWidget()` writes
`<name>.png` into `ZENE_LANE_CAPTURE_DIR` when it is set and does nothing otherwise, between the key
presses and the assertion, so the reverted run still produces the pictures of the wrapped cursor. The
slot keeps its three assertions and its single pass/fail result; the seam is evidence, not a check.

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-148.r1/logs`.

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target CanvasKeyboardTest -j4` | `build-1-red.log` | 0 |
| 2 | `cd build/tests && ctest -R CanvasKeyboardTest --output-on-failure` | `test-1-red.log` | 8 (RED: FAIL!, actual `"cc:1 at 1.1.1: 64"`, expected `"cc:1 at 11184811.3.3.5: 64"`) |
| 3 | `cmake --build build --target CanvasKeyboardTest zene -j4` | `build-2-green.log` | 0 |
| 4 | `cd build/tests && ctest -R CanvasKeyboardTest --output-on-failure` | `test-2-green.log` | 0 (`100% tests passed`) |
| 5 | `cd build/tests && ./CanvasKeyboardTest aGridStepPastTheLastTickStaysAtTheEnd` | `test-3-green-slot.log` | 0 (`PASS : CanvasKeyboardTest::aGridStepPastTheLastTickStaysAtTheEnd()`) |
| 6 | `git diff -- src/gui/noteeditor/NoteLaneKeys.cpp > .../logs/fix.patch` | — | 0 (`DIFF_EXIT=0`, 29 lines) |
| 7 | `git apply -R .../logs/fix.patch` | — | 0 (`APPLY_R_EXIT=0`) |
| 8 | `cmake --build build --target CanvasKeyboardTest -j4` | `build-3-red-reverted.log` | 0 |
| 9 | `cd build/tests && ctest -R CanvasKeyboardTest --output-on-failure` | `test-4-red-reverted.log` | 8 (FAIL!, same actual/expected as #2) |
| 10 | `git apply .../logs/fix.patch` | — | 0 (`APPLY_EXIT=0`) |
| 11 | `cmake --build build --target CanvasKeyboardTest zene -j4` | `build-4-green-reapplied.log` | 0 |
| 12 | `cd build/tests && ctest -R CanvasKeyboardTest --output-on-failure` | `test-5-green-reapplied.log` | 0 (`100% tests passed`) |
| 13 | `cmake --build build --target NoteEditorTest ItemListPanelTest ItemListButtonsTest LaneReadoutTest -j4` | `build-5-family.log` | 0 |
| 14 | `cd build/tests && ctest -R "CanvasKeyboardTest\|NoteEditorTest\|LaneReadoutTest\|ItemList" --output-on-failure` | `test-7-family.log` | 0 (`100% tests passed out of 5`) |
| 15 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-3.log` (final run; `gates-1.log` before the report existed) | 0 — `PASS fork-sources`, `PASS all-sources-reproduce`, `PASS no-upstream-regression`, `PASS check-namespace`, `PASS no-tautology`, `PASS doc-figures`, `PASS complexity` (no new item in your files), `PASS file-length`; `RESULT: PASS` |

Note: an earlier family run (`test-6-family.log`, EXIT=8) said `***Not Run` for the four tests: their
binaries were not built in this build tree. Command #13 built them, and #14 is the run that counts.

Step 4b is #6-#12: with the product hunk reverted the test fails (EXIT=8, cursor on tick 0); restored,
it passes (EXIT=0). The test file itself was never reverted.

### Round 2: the same proof, with the fix already committed

The fix is committed now, so `git diff` is empty: the first attempt of this round produced a 0-line
patch and `git apply -R` refused it (`run-round2.out`: `DIFF_EXIT=0 lines=0`, `APPLY_R_EXIT=128`,
`APPLY_EXIT=128`), and the "reverted" run in it actually ran the fixed code (EXIT=0). That attempt is
kept in the log folder and is **not** the negative control. The patch is now the fix commit's product
hunk, `logs/run-round2-4b.sh` is the whole sequence, and `run-round2-4b.out` holds its output:

| # | command | log | EXIT |
| --- | --- | --- | --- |
| R1 | `git diff 28d22e9cbe^ 28d22e9cbe -- src/gui/noteeditor/NoteLaneKeys.cpp > logs/fix.patch` | `fix.patch` (29 lines) | 0 |
| R2 | `git apply -R logs/fix.patch` | output `M src/gui/noteeditor/NoteLaneKeys.cpp` | 0 |
| R3 | `cmake --build build --target CanvasKeyboardTest -j4` | `build-6-reverted.log` | 0 |
| R4 | `cd build/tests && ZENE_LANE_CAPTURE_DIR=logs/captures-reverted ./CanvasKeyboardTest aGridStepPastTheLastTickStaysAtTheEnd` | `test-6-capture-reverted.log` | **1** — FAIL!, Actual `"cc:1 at 1.1.1: 64"`, Expected `"cc:1 at 11184811.3.3.5: 64"`; the captures are written before the assertion (proof-3, proof-4) |
| R5 | `git apply logs/fix.patch` | output `M tests/src/gui/CanvasKeyboardTest.cpp` only | 0 |
| R6 | `cmake --build build --target CanvasKeyboardTest zene -j4` | `build-7-green.log` | 0 |
| R7 | `cd build/tests && ZENE_LANE_CAPTURE_DIR=logs/captures-green-slot2 ./CanvasKeyboardTest aGridStepPastTheLastTickStaysAtTheEnd` | `test-7-green-slot.log` | 0 (`PASS : CanvasKeyboardTest::aGridStepPastTheLastTickStaysAtTheEnd()`) |
| R8 | `cd build/tests && ctest -R CanvasKeyboardTest --output-on-failure` | `test-8-green-ctest.log` | 0 (`100% tests passed`) |

The build of the test before the round-2 test edit is `build-2.log`/`build-3.log` (EXIT=0 each) and the
first round-2 captures are `test-1-capture-fixed.log`/`captures-fixed` (EXIT=0).

## GUI evidence

### Round 2: the driven cursor, photographed

Round 1 was sent back because the GUI capture showed the controller lane but not the cursor stepping at
the clip's near-maximum endpoint. The capture is now taken **by the regression test itself**, after the
key presses, from the same widget the app uses (`ControllerLaneView`, the real `NoteEditor`, the real
lane event filter) on the same offscreen platform:

- `tests/src/gui/CanvasKeyboardTest.cpp` — `captureWidget()` (anonymous namespace) grabs a widget and
  writes `<name>.png` into `ZENE_LANE_CAPTURE_DIR` when that variable is set, and does nothing when it is
  unset (the ctest run is unchanged). It is the pattern `BitInvaderViewLengthTest.cpp:103-108` already
  uses (`BITINVADER_PROOF_PNG`).
- The slot presses `End` (cursor on the clip's last tick, 2,147,483,645), focuses the lane so the cursor
  mark is painted (`CanvasKeyCursor::paintEvent` draws it while the parent has focus,
  `src/gui/AccessibleCanvas.cpp:190-198`), scrolls the view to the clip's last ticks and captures; then
  presses `Right` (the bug's key), captures the end view and the start view, and only then asserts. The
  captures therefore exist in the failing run too.

| artifact | run | what it shows |
| --- | --- | --- |
| `logs/proof-1-fixed-cursor-at-end.png` (sha256 `c1c79f5b…`) | fix applied | the lane scrolled to the clip's last ticks: the cursor mark is a vertical focus ring at x ≈ 594, i.e. the cursor **stayed on the last tick** after `Right` |
| `logs/proof-2-fixed-no-cursor-at-start.png` (sha256 `0fca2145…`) | fix applied | the same lane scrolled to tick 0: **no mark at the clip's start** — the cursor did not go there |
| `logs/proof-3-buggy-cursor-at-start.png` (sha256 `8afa7bce…`) | fix reverted | the same lane at tick 0 after the same keys: **the mark sits on the clip's start** — the wrap |
| `logs/proof-4-buggy-no-cursor-at-end.png` (sha256 `0fca2145…`) | fix reverted | at the clip's end: no mark, because the cursor left it (byte-identical to `proof-2`, which is the same empty lane view) |

Driver command and exit codes: `logs/run-round2-4b.sh` (the whole sequence in one script, every step
echoed with its exit code — see the round-2 table below). Images are written into
`logs/captures-green-slot2/` (fixed) and `logs/captures-reverted/` (reverted); the `proof-*.png` files are
copies of those, verified identical with `cmp`.

Why not `window.screenshot`: the control socket has no command that synthesises a Qt key event, so the
live app cannot be put into the driven state. Checked in the shipped command surface
(`tools/mcp-zene-control/zene_control/commands_snapshot.json`): ids matching `press|click|focus|event|input`
are only `events.get_state`, `events.subscribe`, `events.unsubscribe`, `meter.input`, `meter.inputs`,
`note.expression_*`, and the `window.*` group has no key command (`window.accessibility_report`,
`window.focus_panel`, `window.command_palette`, ...). `window.screenshot` itself takes only `path` and
`window` (`main`/`active`) and renders the main or active window (`src/gui/ControlCommandsShell.cpp:419`).
The app-level Edit view of this lane, captured over the socket in round 1, is still in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-148.r1/logs/controller-lane-keys-148.png`; it shows
the surface, and the four images above show the driven state on that surface.

### Round 1: the harness and the app-level surface

- Harness for this area: `python3 tests/control-note-editor.py build/zene <shots>` — `gui-harness-1.log`,
  **EXIT=1**. The single problem was `a real instrument is available for the conversion (devices=[])`
  (this build tree's `plugin.list {kind: instrument, loadable_only: true}` answered nothing), which is
  independent of this change (it reads no product file I touched). Every other check held, and
  `shots-harness/note-editor-edit-view.png` was written. Measured with `logs/probe_plugin_list.py
  build/zene` (`gui-plugin-probe.log`, EXIT=0): `loadable_only=True: 0  all instruments: 2` both with
  and without `LMMS_PLUGIN_DIR=build/plugins` — the built instruments are simply not loadable in this
  environment, which is what the harness's conversion setup needs.
- `window.screenshot` of the changed surface: `python3 logs/drive_controller_lane.py build/zene
  logs/controller-lane-keys-148.png` — `gui-driver-1.log`, **EXIT=0**,
  `controller_lane='cc:1' width=1600`; the PNG is the Edit view with the note editor's "Mod w" controller
  lane and its CC 1 curve (`sha256 fdf26c771110a07efbf574f856065cb577a9da954e2087b445c0d939bac18d54`).

## Registration

`src/gui/noteeditor/NoteLaneKeys.cpp` is already a fork-NEW file (`tests/fork-sources.txt:2540`). The
inherited test `tests/src/gui/CanvasKeyboardTest.cpp` has a line in `tests/upstream-modifications.txt`
with this change's reason (`:6272`, the regression slot) and a second line for the round-2 capture seam
(appended after it); the list still ends with a newline and the `fork-sources` and
`all-sources-reproduce` gates pass.

## Worktree hygiene (round-2 review points)

- **Untracked `Testing/` files:** `git status --short --untracked-files=all` in the worktree lists only
  the file this round edits; there is no `Testing/` at the worktree root (`ls` of the root shows none).
  The ctest artifact directory is `build/tests/Testing`, which `.gitignore:1` (`/build*/`) excludes.
- **Log permissions:** `state/runs` is mounted **read-only** here (`mount`:
  `/dev/nvme0n1p2 on /home/kruzzzzy/.config/kads/zene/state/runs type btrfs (ro,...)`), with only this
  round's `new-p16-148.r2` bind-mounted read-write; `chmod -R a+rX` on the round-1 folder therefore
  fails with `chmod: ... Read-only file system` for every file, and the round-1 manifest stays mode
  `600`. This round's folder is world-readable: `chmod -R a+rX .../new-p16-148.r2/logs` EXIT=0, and its
  `proof.json` and PNGs are `-rw-r--r--` (verified with `stat`). The evidence a reviewer needs is in
  this round's folder for that reason.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted (#7), the
  test failed: `FAIL! : CanvasKeyboardTest::aGridStepPastTheLastTickStaysAtTheEnd() Compared values are
  not the same / Actual "cc:1 at 1.1.1: 64" / Expected "cc:1 at 11184811.3.3.5: 64"`, ctest EXIT=8
  (`test-4-red-reverted.log`). Restored (#10), rebuilt (#11), ctest EXIT=0 and the slot itself prints
  `PASS` (`test-5-green-reapplied.log`, `test-3-green-slot.log`). The first RED run before any build of
  the fix is `test-1-red.log`, EXIT=8.
- **Deterministic.** The test injects the state (`changeLength(TimePos(tick_t::max() - 1))`, grid 12)
  and drives Qt key events synchronously through `QApplication::sendEvent` inside `QTest::keyClick`; no
  wall clock, sleep, thread or real-time source is involved, and the assertion reads the lane's own value
  string, not a painted pixel.
- **Cause and completeness.** The sum is widened where it overflowed; `toPoint`, `Home`, `End` and the
  expression lane were checked and need no change (see *Siblings*). The clamp range is unchanged, so no
  other caller can be affected.
- **No collateral damage.** No loader, schema, model or saved-data path changed: the fix is one GUI key
  handler, and old projects load exactly as before (the test *uses* the loader's own state shape —
  `len` -> `changeLength` — without changing it). No limit or check was added that could reject a clip
  or a tick another caller uses. `NoteEditorTest`, `ItemListPanelTest`, `ItemListButtonsTest`,
  `LaneReadoutTest` and `CanvasKeyboardTest` all pass (#14).
- **The GUI entry point is driven, not described.** The four `proof-*.png` files are written by the
  regression slot after `QTest::keyClick(lane, Qt::Key_End)` / `Qt::Key_Right` on the real
  `ControllerLaneView`; `proof-1` (fixed) shows the cursor mark on the clip's last tick and `proof-3`
  (fix reverted, same keys) shows it on tick 0 — the wrap the finding describes. The capture seam writes
  a PNG synchronously (`QWidget::grab()`), is off unless `ZENE_LANE_CAPTURE_DIR` is set, and never
  affects the assertions: the same slot passes without it (R8, ctest) and fails with the fix reverted
  with it or without it (R4; round 1 #9).
- **Undo, commands, realtime.** No command was added or changed (no new id, so no snapshot/canary
  change), no undo step is produced by moving the cursor (it never was: `step()` writes no model), and
  `step()` runs on the GUI thread only — one `int` store, no allocation, lock, wait, I/O or signal.
- **ALREADY-FIXED / FALSE-POSITIVE item.** Not applicable: the verdict is FIXED and the evidence is the
  failing RED runs above (`test-1-red.log`, `test-4-red-reverted.log`) plus the code cited at the top
  (`src/gui/noteeditor/NoteLaneKeys.cpp:296-300` before, `:300-305` after).

Checked with `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-148`
(round 1: `logs/submit-check-3.log`; round 2, after this report's round-2 sections:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-148.r2/logs/submit-check-1.log`, EXIT=0): every
mechanical row PASS — commits on the branch, working tree clean, report, tests changed, gates — and
`RESULT: PASS - submit`.

## Other findings

- Bringing a clip of ~2^31 ticks into view by scrolling the note editor's **grid** to its end and
  repainting the whole editor does not finish: the first capture attempt (whole-editor `grab()` with
  `grid.setScrollTicks(endTick - 600)`) spun at 102 % CPU until it was stopped, while grabbing the
  controller lane alone at the same scroll finishes at once. Looks like `NoteRuler::paintEvent`'s
  `barsBetween(firstVisibleTick, lastVisibleTick)` or a sibling loop walking 11 M bars
  (`src/gui/noteeditor/NoteEditorParts.cpp:203`). Different cluster — not fixed here; the capture was
  changed to grab the lane, not the editor, and the editor-wide shot is taken at scroll 0.
- `AutomationEditor::moveKeyPoint` (`src/gui/editors/AutomationEditorKeys.cpp:150`) computes
  `tick + ticks` in `int` for the automation editor's key cursor, the same latent class as this finding;
  reachable only from an automation clip whose length is loaded near `INT32_MAX`. Different cluster and
  file — not fixed here.
- `tests/control-note-editor.py` cannot find a LOADABLE instrument in this build tree
  (`plugin.list {kind: instrument, loadable_only: true}` -> `devices=[]`, while the same call without
  `loadable_only` lists 2 — `gui-plugin-probe.log`), so its conversion checks fail regardless of this
  change (`gui-harness-1.log`, EXIT=1). Worth a look on that lane's own ticket.
