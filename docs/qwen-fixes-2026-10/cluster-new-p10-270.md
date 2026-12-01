FIXED

# Cluster new-p10-270: Inserting after a note can overflow its position calculation

**Verdict: FIXED** (the finding is REAL; the sum is now made in a wider type and range-checked before it reaches `note.add`)

## The finding and what the code did

`NoteCanvas::insertAfterCursor()` computed the new note's position as the cursor note's end:

```cpp
// src/gui/noteeditor/NoteCanvasAccess.cpp:207 (before this fix)
const int start = cursor != nullptr ? static_cast<int>(cursor->pos().getTicks() + cursor->length().getTicks())
	: std::max(0, NoteGrid::snap(static_cast<int>(m_state.grid.firstVisibleTick()), m_state.gridTicks));
```

`TimePos::getTicks()` returns `tick_t`, and `tick_t` is `std::int32_t` ([include/LmmsTypes.h:35](../../include/LmmsTypes.h#L35)). So the finding's wording is exact: the position and the length are *added as `int` ticks*, and near the top of the range that addition is a signed integer overflow (undefined behaviour) whose result was handed to `note.add` as the new note's position. `note.add` accepts positions `0..MaxSongLength` only ([src/core/ControlCommandsNotes.cpp:77](../../src/core/ControlCommandsNotes.cpp#L77), `MaxSongLength = 9999 * 192` at [include/Song.h:81](../../include/Song.h#L81)), so the wrapped value is refused by the schema validator and `NoteEditor::run` returns an empty reply: the canvas returned early and Insert did nothing, with no word to the user. The RED run below shows the wrapped value in the command's own refusal:

```
QWARN : CanvasKeyboardTest::insertRefusesAPositionPastTheLastTickInsteadOfWrapping()
        note.add refused: position: -2.14748e+09 is below the minimum 0
```

Two states produce it, and both are reachable:

- a note whose end leaves `tick_t`: the model and the MIDI importer take any tick - `Note n(ticks, noteEvt->get_start_time() * ticksPerBeat, ...)` then `ch->addNote(n)` with no clamp ([plugins/MidiImport/MidiImport.cpp:416-423](../../plugins/MidiImport/MidiImport.cpp#L416)) - so `pos + length` can overflow;
- a note that ends past `MaxSongLength`: reachable through `note.add` itself (position `MaxSongLength` is allowed with any length) and through `note.edit` (a length up to `MaxSongLength` on a note near the end). No overflow there, but the end is still not a tick `note.add` takes, so Insert did nothing and said nothing.

A saved project cannot produce the first state: `Note::loadSettings` clamps the position to `0..MaxSongLength-1` and the length to `1..MaxSongLength-pos` ([src/core/Note.cpp:650-653](../../src/core/Note.cpp#L650)). That is also why nothing in old projects changes behaviour (see *Collateral damage* below).

## The fix

One helper, used by both note-insert paths:

- `notekeys::tickAfter(const Note&) -> qint64` ([include/NoteKeyNav.h:63](../../include/NoteKeyNav.h#L63), [src/gui/noteeditor/NoteKeyNav.cpp:118-124](../../src/gui/noteeditor/NoteKeyNav.cpp#L118)): sums `pos + length` in `qint64` - exact for any `tick_t` pair - and returns the end only when it is a tick `note.add` takes (`0..MaxSongLength`), otherwise `-1` ("no room"). The comparison follows the house rule already stated in [src/gui/shell/InspectorClipFields.cpp:214](../../src/gui/shell/InspectorClipFields.cpp#L214) ("note.edit accepts positions only through MaxSongLength; validate wide sums before narrowing them to int").
- `NoteCanvas::insertAfterCursor()` ([src/gui/noteeditor/NoteCanvasAccess.cpp:202-217](../../src/gui/noteeditor/NoteCanvasAccess.cpp#L202)) uses it, and on `-1` announces `No room after this note` (`a11y::announceStatus`, `Politeness::Assertive`, as the other refusals do, e.g. [src/gui/editors/AutomationEditorKeys.cpp:162](../../src/gui/editors/AutomationEditorKeys.cpp#L162)) and returns before any command runs. The no-cursor branch is the same value as before, only widened.
- The note list's sibling `EditorSource::insertAfter()` ([src/gui/noteeditor/ItemListNoteSources.cpp:151-161](../../src/gui/noteeditor/ItemListNoteSources.cpp#L151)) had the identical expression (`static_cast<int>(after->pos().getTicks() + after->length().getTicks())`); it now uses the same helper and refuses with `no room after that note`, so the two Insert paths agree.

Refusing, rather than clamping to the last tick, keeps "insert after this note" honest: the new note is where the note above ends, or it is not added. Clamping would have moved it onto `MaxSongLength`, overlapping the cursor note, and would have changed the behaviour of the reachable past-the-end case beyond the bug.

### Siblings and callers checked

| Site | Sum | Decision |
| --- | --- | --- |
| [NoteCanvasAccess.cpp:207](../../src/gui/noteeditor/NoteCanvasAccess.cpp#L207) (finding) | `pos + length` in `tick_t` | fixed with `tickAfter` |
| [ItemListNoteSources.cpp:156](../../src/gui/noteeditor/ItemListNoteSources.cpp#L156) (note list Insert - same user action) | identical | fixed with the same helper |
| [ItemListNoteSources.cpp:269](../../src/gui/noteeditor/ItemListNoteSources.cpp#L269) (`ControllerSource::insertAfter`) | controller points, no position sum | not affected |
| `NoteCanvas::commitDraw()` ([NoteCanvasInput.cpp:425-437](../../src/gui/noteeditor/NoteCanvasInput.cpp#L425)) | a click/drag position, already `int` and `std::max(0, ...)` | not affected |
| `notekeys::sounding()` ([NoteKeyNav.cpp:67-71](../../src/gui/noteeditor/NoteKeyNav.cpp#L67)) | `start + length` in `int`, for chord navigation | out of scope, listed under *Other findings* |
| `Note::endPos()` ([include/Note.h:344-348](../../include/Note.h#L344)) | `pos() + length()` in `TimePos` (int) | out of scope, listed under *Other findings* |

## Test matrix

| Path | What the test does | Result |
| --- | --- | --- |
| normal | existing `insertAddsANoteAfterTheCursor`: cursor note 192..288, Insert adds at 288, one undo removes it | passes before and after (unchanged) |
| failure (overflow) | new test, note at `2^31-100` with length 200: Insert must add nothing and must speak the refusal | FAILS without the fix, passes with it |
| exhaustion (past the last tick) | new test, note at `MaxSongLength-8` length 24: Insert adds nothing and is not moved onto `MaxSongLength` | passes before and after; pins "refuse, never relocate" |
| reconfiguration | none: the bug has no config, clip or grid state; the grid path (no cursor) is the same expression, only widened | n/a |
| audio thread | the change is a GUI key handler (`NoteCanvas::editKey`) and a pure helper reading two `TimePos` values; no allocation, lock, wait, log or signal on any render path | n/a |
| platforms | `qint64` (QtGlobal, Qt5 and Qt6), `<limits>`; no Qt-6-only API, no POSIX path, no `windows.h` name | n/a |

The test is deterministic: two `QTest::keyClick` presses on the real canvas and one command read-back; no sleeps, no wall-clock, no threads. The announcement oracle is the policy's own test seam (`a11y::lastAnnouncement()`, [include/AccessibleWidgets.h:134-137](../../include/AccessibleWidgets.h#L134)), which records the text before any assistive technology is involved.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-270.r1/logs/`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| gates before any change | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-0-baseline.log` |
| RED build (test in, product unchanged) | `cmake --build build --target CanvasKeyboardTest -- -j4` | 0 | `build-1-red.log` |
| RED run | `cd build/tests && ctest -R CanvasKeyboardTest --output-on-failure` | 8 | `test-1-red.log` |
| GREEN build | `cmake --build build --target zene CanvasKeyboardTest -- -j4` | 0 | `build-2-green.log` |
| GREEN run | `cd build/tests && ctest -R CanvasKeyboardTest --output-on-failure` | 0 | `test-2-green.log` |
| family build | `cmake --build build --target ItemListPanelTest ItemListButtonsTest NoteEditorTest NoteEditorFlTest -- -j4` | 0 | `build-3-family.log` |
| family run | `cd build/tests && ctest -R "CanvasKeyboardTest\|ItemListPanelTest\|ItemListButtonsTest\|NoteEditorTest\|NoteEditorFlTest" --output-on-failure` | 0 (5/5) | `test-4-family.log` |
| 4b: save and reverse the product hunks | `git diff -- include/NoteKeyNav.h src/gui/noteeditor/NoteKeyNav.cpp src/gui/noteeditor/NoteCanvasAccess.cpp src/gui/noteeditor/ItemListNoteSources.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `fix.patch` |
| 4b: rebuild reverted tree | `cmake --build build --target zene CanvasKeyboardTest -- -j4` | 0 | `build-5-reverted.log` |
| 4b: run reverted tree | `cd build/tests && ctest -R CanvasKeyboardTest --output-on-failure` | 8 | `test-5-reverted.log` |
| 4b: restore the fix | `git apply .../logs/fix.patch` | 0 | - |
| 4b: rebuild restored tree | `cmake --build build --target zene CanvasKeyboardTest -- -j4` | 0 | `build-6-restored.log` |
| 4b: run restored tree | `cd build/tests && ctest -R CanvasKeyboardTest --output-on-failure` | 0 | `test-6-restored.log` |
| gates with the change | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` |
| GUI harness + screenshot | `QT_QPA_PLATFORM=offscreen python3 tests/control-note-editor.py build/zene <logs>` | 1 (see below) | `gui-1-note-editor.log` |

The reverted run's failure, verbatim from `test-5-reverted.log`:

```
QWARN  : CanvasKeyboardTest::insertRefusesAPositionPastTheLastTickInsteadOfWrapping() note.add refused: position: -2.14748e+09 is below the minimum 0
FAIL!  : CanvasKeyboardTest::insertRefusesAPositionPastTheLastTickInsteadOfWrapping() 'a11y::lastAnnouncement().contains(QStringLiteral("No room"))' returned FALSE. ()
```

The gate table with the change (`gate-1.log`):

```
feature-check kads-new-p10-270 (base 3436a808b, 5 changed files; logs in .../build/feature-check)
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

**The GUI harness run failed overall (exit 1) for an environment reason, not for this change.** Every note-editor check passed, including `the Edit view renders with the note editor in the centre`, and it wrote the screenshot `note-editor-edit-view.png` (1600x1000, sha256 `124f6b492907c1be90939978228ab807ac178a4b862a77520d322e0bb58b0394`). The two failing checks are `a real instrument is available for the conversion (devices=[])`: the same run reports `plugin.list ... "loadable_count":0 "total":10`, i.e. this box has no loadable instrument plugin. That check is unrelated to the note area, and no plugin code is in this diff.

Registration: no file was added, so `tests/fork-sources.txt` does not change; every file touched is already a fork file in that list (`include/NoteKeyNav.h`, `src/gui/noteeditor/NoteKeyNav.cpp`, `src/gui/noteeditor/NoteCanvasAccess.cpp`, `src/gui/noteeditor/ItemListNoteSources.cpp`). No inherited file was modified, so `tests/upstream-modifications.txt` does not change either. Both list files still end with a newline; the fork-sources gate passed.

## Collateral damage

- Saved projects: `Note::loadSettings` already clamps a loaded note to `pos <= MaxSongLength-1` and `pos + len <= MaxSongLength` ([src/core/Note.cpp:650-653](../../src/core/Note.cpp#L650)), so for every note a project can contain, `tickAfter` returns exactly the end the old expression computed and Insert behaves as before. No file format, save path or loader changed.
- The new check cannot reject a caller that legitimately exceeds it: it only fires for an end outside `0..MaxSongLength`, which is exactly what `note.add` refuses. A note that *starts* before zero is not refused if it ends inside the range (the sum is taken wide before the range check, so `pos < 0` no longer matters).
- The no-cursor Insert path (empty selection) keeps its value (`std::max(0, NoteGrid::snap(firstVisibleTick, gridTicks))`) and never takes the refusal branch.
- Undo: the refusal runs no command, so it adds no undo step; the allowed path is one `note.add` as before.
- Realtime: nothing added runs on the audio thread (GUI key handler only).
- No control command was added or changed; `commands_snapshot.json` is untouched.

## Self-check

Asked: *The regression test FAILS with your product change reverted and PASSES with it (exit codes).*
`git apply -R fix.patch` (EXIT 0) → `cmake --build build --target zene CanvasKeyboardTest` (EXIT 0) → `ctest -R CanvasKeyboardTest` **EXIT 8** (`test-5-reverted.log`: `FAIL! ... lastAnnouncement().contains("No room") returned FALSE`, with `note.add refused: position: -2.14748e+09`). `git apply fix.patch` (EXIT 0) → rebuild (EXIT 0) → `ctest -R CanvasKeyboardTest` **EXIT 0** (`test-6-restored.log`). The first RED run, before the product change existed at all, was also EXIT 8 (`test-1-red.log`).

Asked: *The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).*
The test builds the extreme positions in the model (`m_clip->addNote(Note(TimePos(200), TimePos(2^31-100), ...))`, `TimePos(MaxSongLength-8)`) and reads the outcome from the model and from the announcement policy's test seam (`a11y::lastAnnouncement()`, which `shouldAnnounce()` records synchronously before any screen reader is involved). Two `QTest::keyClick` presses, no event loop spin, no sleeps, no threads, no timestamps.

Asked: *The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.*
The cause is the `tick_t + tick_t` sum narrowed into the `position` argument; it is now summed in `qint64` and range-checked once, in `notekeys::tickAfter`, and both Insert paths call it: `NoteCanvas::insertAfterCursor()` and the note list's `EditorSource::insertAfter()`. The other `insertAfter` in that file (controller points) and `NoteCanvas::commitDraw()` do not sum a note's end and were checked and left alone. `notekeys::sounding()` and `Note::endPos()` also add a note's start and length in `int`; they are not on the Insert path, are inherited/wide-reaching (endPos has many callers including playback), and are reported under *Other findings* rather than changed here.

Asked: *No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.*
`Note::loadSettings` clamps a loaded note to `pos <= MaxSongLength-1` and `pos + len <= MaxSongLength` ([src/core/Note.cpp:650-653](../../src/core/Note.cpp#L650)), so no project file can hold a note for which the new check changes the answer: for every loaded note `tickAfter` equals the old sum. The check only refuses ends outside `0..MaxSongLength`, which `note.add`'s schema already refused ([src/core/ControlCommandsNotes.cpp:77](../../src/core/ControlCommandsNotes.cpp#L77)); the difference is that the refusal now happens before a wrapped value is computed and is spoken. `ItemListPanelTest` (which inserts a note through the note list and undoes it) and `NoteEditorTest`/`NoteEditorFlTest`/`ItemListButtonsTest` all still pass (`test-4-family.log`, 5/5, EXIT 0).

Asked: *If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.*
Not applicable: the verdict is FIXED, and the pre-fix line ([src/gui/noteeditor/NoteCanvasAccess.cpp:207](../../src/gui/noteeditor/NoteCanvasAccess.cpp#L207)) plus the RED log's `position: -2.14748e+09` show the defect in the harness's own output.

## Other findings

- `notekeys::sounding()` ([src/gui/noteeditor/NoteKeyNav.cpp:67-71](../../src/gui/noteeditor/NoteKeyNav.cpp#L67)) computes `start + length` in `int` for the "note above/below in the chord" keys. A note near `tick_t`'s maximum makes it overflow the same way. Not on the Insert path; not changed here.
- `Note::endPos()` ([include/Note.h:344-348](../../include/Note.h#L344)) returns `pos() + length()` as a `TimePos`, an `int` addition that overflows for a note near the maximum tick. It has many callers (including `MidiClip::updateLength()`), so widening it is a separate job.
- `NoteCanvas::commitDraw()` narrows `m_state.grid.firstVisibleTick()` (a `double`) into `int` ([NoteCanvasInput.cpp:424](../../src/gui/noteeditor/NoteCanvasInput.cpp#L424)); the same narrowing remains in the no-cursor branch of `insertAfterCursor()`. Bounded by the song length in practice; left as it was.
