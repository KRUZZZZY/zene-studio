FIXED

# Cluster new-p12-74 - Changing a Draggable's pixmap can move its visual handle off the model value

## Verdict and what was real

REAL, at `src/gui/widgets/Draggable.cpp` (the patrol's line 56 is `setPixmap`'s
signature at `:56`, its body at `:57-67`):

- `Draggable.cpp:51-54` - `sizeHint()` is `m_pixmap.size()`, so the widget's size
  hint changes when the pixmap does.
- `Draggable.cpp:56-67` before this fix - `setPixmap()` assigned `m_pixmap` and
  called `update()`, nothing else: no `updateGeometry()` (a layout that owns the
  handle was never told its size hint changed) and no `handleMovement()` (the
  handle stayed where the old pixmap's centre put it).
- `Draggable.cpp:123-140` - `handleMovement()` centres the handle on the model
  value by `m_pixmap.height() / 2` (vertical, `:134`) or `m_pixmap.width() / 2`
  (horizontal, `:138`). After a replacement of another size those two disagree
  with the rect the widget still has.
- `Draggable.cpp:88` - `paintEvent()` draws the pixmap into `rect()`, so the rect
  must be the pixmap's size for the handle to be painted at its own size and
  centred on the value.

All three parts of the reported defect are in the code, and the fix has to
restore all three. The patrol's suggested "call `handleMovement()` and
`updateGeometry()`" is two of them: without taking the widget to the pixmap's
size, the re-centred handle still sits off the value, because the painted centre
is `pos + rect().height() / 2` and no owner resizes an absolutely positioned
handle (the only in-tree user, `plugins/SlewDistortion/SlewDistortionControlDialog.cpp:93-140`,
places its six `Draggable`s with `move()` and never resizes them). Case 1 of the
regression below asserts the centre, so it fails with the two-call version too.

`Draggable::setPixmap` has no in-tree caller: every `->setPixmap(` in `src/` and
`plugins/` is a `QLabel`/`PixmapButton` setter (`src/gui/MixerChannelView.cpp:94,115`,
`src/gui/clips/ClipView.cpp:173`, `src/gui/widgets/TextFloat.cpp:124`, ...), and
`plugins/SlewDistortion/SlewDistortionControlDialog.cpp:98-140` only calls
`setDefaultValPixmap`. The API is exported (`include/Draggable.h:36`,
`LMMS_EXPORT`), the defect is in its contract, and no user gesture on this branch
reaches it today - which is why the regression is a widget-level one.

## The fix

`src/gui/widgets/Draggable.cpp:56-67`:

```cpp
void Draggable::setPixmap(const QPixmap& pixmap)
{
	m_pixmap = pixmap;
	resize(m_pixmap.size());   // paintEvent draws into rect(): the rect follows the pixmap
	updateGeometry();          // sizeHint() is the pixmap's size: tell an owning layout
	handleMovement();          // re-centre on the model value at the new size
	update();
}
```

`setDefaultValPixmap` (`:69-75`) is deliberately unchanged: it swaps the pixmap
that is *painted* when the value is the default, `sizeHint()` is not derived from
it, and its one consumer passes an image of the same size (28x15 `handle` and
`handle_zero`). Case 4 pins that it stays paint-only.

## Test matrix (all in `tests/src/gui/KnobKeyboardTest.cpp`)

| Path | Case | What it asserts |
|---|---|---|
| normal | `changingADraggablesPixmapRecentersTheHandle` | 10x10 -> 10x30 at value 50: `sizeHint` and `size` are 10x30, `pos().y()` 45 -> 35, centre 50; value 100 then centres at 80 (`pos().y()` 65) on the taller handle |
| reconfiguration (owner) | `changingADraggablesPixmapRenotifiesItsLayout` | a `QBoxLayout` that counts `setGeometry` is asked to lay out again by the swap, and the row it gives the handle is the new size hint's height |
| sibling direction | `changingAHorizontalDraggablesPixmapRecentersTheHandle` | a 10x10 -> 30x10 swap centres by width (`pos()` (45,7) -> (35,7)); the row is untouched |
| failure / exhaustion | `anEmptyPixmapLeavesTheHandleOnTheValue` | `QPixmap()` is legal: `sizeHint`/`size` 0x0, `pos().y()` 50 (no half-height); a real pixmap restores the 35 offset; `setDefaultValPixmap` moves and resizes nothing |
| GUI artifact | `aReplacedPixmapIsDrawnOnTheValueAtItsOwnSize` | two handles for the same value in a painted window: the built 10x10 and the replaced 10x30 both centred on y 50, the replacement drawn at its own size; the window is captured to `$QWEN_CAPTURE_DIR` |
| audio thread | none | `Draggable` is a GUI widget; the diff touches no render, process, play-handle or engine file, adds no command and moves no snapshot. Nothing allocates, locks, waits or logs on the audio thread |
| platforms | build requirement | only Qt 5-compatible API (`QWidget::resize`, `updateGeometry`, `QBoxLayout`, `QEvent::LayoutRequest`, `QPixmap::fill`, `QDir`, `QFileInfo`, `QTemporaryDir`); no Qt-6-only call, so the Qt 5.15 / MSVC hosted builds compile it (not run on this box) |

Determinism: no clock, sleep or thread is involved. The seam is Qt's own: a
replacement pixmap either posts a `LayoutRequest` (drained with
`QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest)`) or it does
not, and the layout's `setGeometry` count says which.

## Commands and exit codes (logs in the run's log folder)

Builds: `cmake --build build ...` from the worktree; tests: `ctest` from
`build/tests`. Every log is
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-74.r1/logs/<name>`.

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED build | `cmake --build build --target KnobKeyboardTest -j4` | `build-red-1.log` | 0 |
| RED | `ctest -R '^KnobKeyboardTest$' --output-on-failure` | `test-red-1.log` | 8 (41 passed, 5 failed - the five new cases) |
| GREEN build | `cmake --build build --target KnobKeyboardTest zene -j4` | `build-green-1.log` | 0 |
| GREEN | `ctest -R '^(KnobKeyboardTest\|KnobAccessibleTargetSizingTest\|KnobAccessibleNullItemTest)$' --output-on-failure` | `test-green-1.log` | 8 (4 of 5 new cases pass; the layout case compared a stretchy box's size) |
| test refinement | `cmake --build build --target KnobKeyboardTest -j4` | `build-green-2.log` | 0 |
| test refinement | same ctest | `test-green-2.log` | 8 (the corrected case still compared the stretched width) |
| test refinement | same ctest | `build-green-3.log` / `test-green-3.log` | 0 / 0 (3/3) |
| 4b patch | `git diff -- src/gui/widgets/Draggable.cpp > .../logs/fix.patch` | `fix.patch`, `step4b-red.log` | 0 |
| 4b reverse | `git apply -R .../logs/fix.patch` | `step4b-red.log` | 0 |
| 4b RED build | `cmake --build build --target KnobKeyboardTest -j4` | `build-red-3.log` | 0 |
| 4b RED | `ctest -R '^KnobKeyboardTest$' --output-on-failure` | `test-red-3.log` | 8 (all five new cases FAIL) |
| 4b restore | `git apply .../logs/fix.patch` | `step4b-green.log` | 0 |
| 4b GREEN build | `cmake --build build --target KnobKeyboardTest zene -j4` | `build-green-5.log` | 0 |
| 4b GREEN | `QWEN_CAPTURE_DIR=<logs> ctest -R '^(KnobKeyboardTest\|KnobAccessibleTargetSizingTest\|KnobAccessibleNullItemTest)$' --output-on-failure` | `test-green-5.log` | 0 (3/3) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 (all eight rows PASS) |
| GUI harness | the Qt GUI test above, which captured its window | `test-green-5.log` | 0 |

The four-step 4b cycle is recorded verbatim: `step4b-red.log` holds
`PATCH_EXIT=0`, `REVERSE_EXIT=0`, `BUILD_EXIT=0`, `TEST_EXIT=8`, and
`step4b-green.log` holds `RESTORE_EXIT=0`, `BUILD_EXIT=0`, `TEST_EXIT=0`. The
RED log's failures are `changingADraggablesPixmapRecentersTheHandle`,
`changingADraggablesPixmapRenotifiesItsLayout` ("the replacement pixmap did not
notify the layout"), `changingAHorizontalDraggablesPixmapRecentersTheHandle`,
`anEmptyPixmapLeavesTheHandleOnTheValue` and
`aReplacedPixmapIsDrawnOnTheValueAtItsOwnSize`.

Gates table (`gates-1.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS,
doc-figures PASS, complexity "no new item in your files", file-length "no new
item in your files", `RESULT: PASS`.

## GUI evidence

`logs/draggable-pixmap-swap.png`, 240x100, 4986 bytes, sha256
`3ea5b9f7683334a325ddc5785f485e7061af3d6881712182b4ade04e6f108e2d`, written by
`aReplacedPixmapIsDrawnOnTheValueAtItsOwnSize` in the 4b GREEN run. The picture
shows the state the fix produces: the green line is the model value (50 -> y 50);
the small blue square on the left is the handle with the pixmap it was built
with; the tall green rectangle on the right is the same handle after
`setPixmap` with a 10x30 pixmap, drawn at its own size and still centred on the
line (its top is 15 px above it, the unswapped one's 5 px).

The changed entry point is a widget API, not a menu, key or field, and the
control socket's `window.screenshot` cannot reach it: this suite starts no
`GuiApplication`, so `window.screenshot` answers `noInterface` (it needs a main
window, `src/gui/ControlCommandsShell.cpp:405-407`), and no command drives
`Draggable::setPixmap` - there is no in-tree caller at all. The harness is
therefore the Qt GUI test, which captured the window it drove with
`QWidget::grab()` and printed the mechanism
(`QINFO ... captured the replaced handle with QWidget::grab() -> ...` in
`test-green-5.log`). This is the fallback `tests/src/gui/CommandPaletteTest.cpp:603-614`
takes for the same reason, and it is the only way to photograph the changed
entry point on this branch.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it.** `step4b-red.log`: patch 0, reverse 0, build 0, `ctest` 8 with all five
  new cases failing (`test-red-3.log`). Restored: `step4b-green.log`: restore 0,
  build 0, `ctest` 0 with 3/3 tests (`test-green-5.log`). The first RED run, before
  any product change existed, is `test-red-1.log` (EXIT 8, the same five cases).
- **The test is deterministic.** No wall-clock wait, sleep, `QTRY_*` or thread.
  The oracle is geometry after an explicit `QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest)`
  drain, and the layout notification is observed as a `setGeometry` call count on
  a `QVBoxLayout` subclass. Model values, pixmap sizes and point endpoints are
  literals in the test.
- **The fix is at the cause and complete.** `handleMovement()` now centres by the
  new size, `updateGeometry()` notifies an owning layout (the widget's
  `sizeHint()` is the pixmap's size), and `resize()` keeps `rect()` - what
  `paintEvent` draws into - equal to the pixmap. Callers and siblings were
  checked: `setPixmap` has no in-tree caller (every `->setPixmap(` in `src/` and
  `plugins/` is a label/button setter), the only in-tree `Draggable` user
  (`plugins/SlewDistortion`) never calls it, and the sibling setter
  `setDefaultValPixmap` stays paint-only, which case 4 pins. No header changed,
  so no other target needed a rebuild beyond `zene` and the test.
- **No collateral damage.** The constructor's behaviour, paint, mouse mapping,
  keyboard/accessibility code and `setDefaultValPixmap` are untouched, and no
  saved data, model, schema, command id or reversibility class changed: the
  Draggable is built by its owner, never serialised by it. No limit or refusal
  was added, so nothing that legitimately exceeds one is rejected. The only
  behaviour that changes is a `setPixmap()` call, which had no caller.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the code evidence above is
  what makes this REAL.
- **Undo and realtime.** The diff is four GUI calls in one widget setter. No
  undo step, journal entry, command or snapshot changes (the
  `ControlCommandsSnapshot` canary is untouched), and nothing added runs on the
  audio thread.

## Registration

`tests/upstream-modifications.txt` - the existing `src/gui/widgets/Draggable.cpp`
entry gains the cluster new-p12-74 clause, and a
`tests/src/gui/KnobKeyboardTest.cpp` entry names the five cases. Both files are
inherited, so neither belongs in `tests/fork-sources.txt`.

## Other findings

- `Draggable`'s constructor (`src/gui/widgets/Draggable.cpp:36-49`) does not take
  the widget to the pixmap's size either, while `paintEvent` (`:88`) stretches
  the pixmap into `rect()`. Its one in-tree user places the six handles with
  `move()` and never resizes them
  (`plugins/SlewDistortion/SlewDistortionControlDialog.cpp:93-140`). Outside this
  finding (no pixmap replacement is involved) and visible in the SlewDistortion
  dialog; worth its own report.
- `setDefaultValPixmap` accepts a pixmap of a different size from `m_pixmap` and
  paints it into `m_pixmap`'s rect, i.e. stretched (`:82-85`). Left as it is:
  the one consumer passes same-size images and nothing reported it.
