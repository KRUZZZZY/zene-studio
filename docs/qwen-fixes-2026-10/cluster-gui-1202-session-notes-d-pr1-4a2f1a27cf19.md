FIXED

# Cluster gui-1202-session-notes-d-pr1 - the classic piano roll's key strip could show no pitch name

## Verdict and what was real

REAL, at `src/gui/editors/PianoRoll.cpp:3567` in the code the finding names (now `:3598`). The strip
names a key row only when the row is a C, or when `ui/printnotelabels` ("Enable note labels in piano
roll", `src/gui/MainWindow.cpp:1511`) is on and the row is white:

- `src/gui/editors/PianoRoll.cpp:3598` (this branch, the finding's `:3567`): `if (static_cast<Key>(keyCode) == Key::C || (drawNoteNames && Piano::isWhiteKey(key)) || key == referenceKey)`
- `src/gui/editors/PianoRoll.cpp:3375`: `bool drawNoteNames = ConfigManager::inst()->value("ui", "printnotelabels")` - off in a fresh config, so only C rows reached the label painter.
- `src/gui/editors/PianoRoll.cpp:3458,3638-3639`: the rows drawn are `[topKey - m_pianoKeysVisible + 1, topKey]` and
  `KEY_AREA_MIN_HEIGHT` (`:108`, `DEFAULT_KEY_LINE_HEIGHT * 10`, `:102`) fixes the narrowest strip at **ten rows**. Ten
  consecutive keys can skip every C (`120 -> 127` is C-free, as is `109 -> 118`), and the key rows can be zoomed taller
  (`PianoRoll::zoomingYChanged`, `:5123-5127`: at Y zoom 2 a 120 px strip shows five rows). So a *visible* range with no
  C row carried no pitch name at all - the D-PR1 heuristic's "piano-roll keys unlabelled" (`ux-heuristics.md`).

The sweep's own frame (`m0-train-60/chunk-01/shot-79.png`) is the note editor, whose key column the sibling cluster
gui-1201-session-notes-d-pr1 already fixed (`NoteKeyboardView::referenceRow`, `src/gui/noteeditor/NoteEditorParts.cpp:109-125`).
This finding points at the classic roll, and there the defect is still in the code above.

## Fix (at the cause)

- `src/gui/editors/PianoRoll.cpp:3358-3381`: `nameReferenceKey()` returns the highest white key of the drawn range, or -1
  when a row on screen names itself (a C row, or every white row with the setting on). Ten CCN 6.
- `src/gui/editors/PianoRoll.cpp:3556`: the row is declared before `drawKey`, which captures it.
- `src/gui/editors/PianoRoll.cpp:3640`: set once the drawn range is known (`topKey`, `lastKey + 1`), the same bounds the
  loop below uses.
- `src/gui/editors/PianoRoll.cpp:3598`: one extra arm on the existing condition, `|| key == referenceKey`, so a C-free
  strip carries exactly one name - the same rule, and the same "first row shown whole" choice, as the note editor's key
  column (`docs/NOTE-EDITOR.md` §4). Rows taller than the threshold, the setting on, a C row on screen, the accent marks,
  hit tests, auditioning, the wheel and the scrollbars are untouched.

Every caller and sibling checked: `nameReferenceKey` is called once (`:3640`); the label painter is the only consumer of
the condition; the note editor's column (`NoteEditorParts.cpp:131`) already has the equivalent rule; the instrument
window's own keyboard (`src/gui/instrument/PianoView.cpp:891-896`) labels only C *and* always shows three octaves, so a C
row is always on screen there - no defect; the step grid names every row (`src/gui/noteeditor/StepGridCanvas.cpp:93`).

## Regression tests

`tests/src/gui/PianoRollUndoKeyTest.cpp` - the classic roll's own registered GUI test (a new binary would need the lane's
build tree reconfigured, which the lane guard refuses: `bunny-guard: configuring is the parent's job`, exit 97). It drives
the real `PianoRollWindow` with a real `GuiApplication`, and the oracle is the rendered frame: `QWidget::grab()`, with the
key faces pinned black and the names white by the window's own style sheet (`:266`), so a name is the only ink in the
column (`inkPixels`, `:133`). The strip is put into its ten-row state by resizing its own window (`shortRollWindow`, `:463`);
the rows are read exactly as `paintEvent` lays them out (`topKeyOf`/`rowTopOf`/`rowBand` `:150-201`).

| Slot | Line | What it holds |
|---|---|---|
| `aRangeWithoutACRowStillNamesAKey` | 376 | the regression: the first scroll position whose rows hold no C row (and whose highest white row is below the widget's corner mark) carries a name, that name is on the highest white row, and no lower white row is named - one reference name, not a wall of text |
| `everyScrollPositionNamesAKey` | 403 | exhaustion: every scrollbar position whose rows hold no C row names a key, and at least one such position exists |
| `aCRowIsNamedWithoutTheSetting` | 427 | the control: a C row below the first row is named by the roll's own rule, so the detector reads a drawn name |
| `noteLabelsOnNameEveryWhiteRow` | 442 | reconfiguration: with `ui/printnotelabels` on, more than one white row of the same C-free range is named |

Rows: 1 normal (`:427`), 2 failure (`:376`), 3 exhaustion (`:403`), 4 reconfiguration (`:442`); audio thread: not
applicable - `paintEvent`/`nameReferenceKey` run on the GUI thread and touch no engine state, allocate nothing per
period and emit nothing; platforms: no Qt-6-only API (plain `int` arithmetic and the existing `Piano::isWhiteKey`), so
the Qt 5.15 / MSVC / macOS builds compile the same code.

## Commands and exit codes (all from this session's logs)

| Command | Exit | Log |
|---|---|---|
| `cmake --build build --target PianoRollUndoKeyTest -j4` (RED, product unfixed) | 0 | `build-19-red.log` |
| `cd build/tests && ctest -R PianoRollUndoKeyTest --output-on-failure` (RED) | **8** | `test-17-red.log` |
| `cmake --build build --target PianoRollUndoKeyTest -j4` (GREEN, fix in) | 0 | `build-20-green.log` |
| `cd build/tests && ctest -R PianoRollUndoKeyTest --output-on-failure` (GREEN) | **0** | `test-18-green.log` |
| `cmake --build build --target PianoRollBenchmarkTest PianoRollRecordTest -j4` | 0 | `build-21-family.log` |
| `cd build/tests && ctest -R PianoRoll --output-on-failure` (the family, 3 tests) | **0** | `test-19-family.log` |
| `git diff -- src/gui/editors/PianoRoll.cpp > logs/fix.patch` | 0 | shell transcript, `DIFF_EXIT=0` |
| `git apply -R logs/fix.patch` | 0 | `REVERSE_EXIT=0` |
| `cmake --build build --target PianoRollUndoKeyTest -j4` (4b, fix reverted) | 0 | `build-22-red-4b.log` |
| `cd build/tests && ctest -R PianoRollUndoKeyTest --output-on-failure` (4b) | **8** | `test-20-red-4b.log` |
| `git apply logs/fix.patch` | 0 | `APPLY_EXIT=0` |
| `cmake --build build --target PianoRollUndoKeyTest zene -j4` (4b, restored) | 0 | `build-23-green-4b.log` |
| `cd build/tests && ctest -R PianoRollUndoKeyTest --output-on-failure` (4b) | **0** | `test-21-green-4b.log` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1.log` |
| `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene <logs>/gui/shell` | **0** | `gui-2-shell-harness.log` |
| `QT_QPA_PLATFORM=offscreen python3 <logs>/drive-classic-roll.py build/zene <logs>/gui` | **0** | `gui-1-drive.log` |

RED (`test-17-red.log`):

```
FAIL!  : PianoRollUndoKeyTest::aRangeWithoutACRowStillNamesAKey() 'inkPixels(frame, stripBand(roll)) > 0' returned FALSE. (no pitch name for keys 109..118, which hold no C)
FAIL!  : PianoRollUndoKeyTest::everyScrollPositionNamesAKey() 'inkPixels(frame, stripBand(roll)) > 0' returned FALSE. (scroll 9 (keys 109..118) names no key)
Totals: 6 passed, 2 failed, 0 skipped, 0 blacklisted, 2850ms
```

With the fix reverted again (`test-20-red-4b.log`) the same two slots fail with the same lines, and restored
(`test-21-green-4b.log`) the binary passes: `100% tests passed out of 1`.

Gates (`gates-1.log`), unpiped exit 0:

```
feature-check kads-gui-1202-session-notes-d-pr1-4a2f1a27cf19 (base 30e677844, 3 changed files)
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

## GUI harness and the rendered entry point

The changed entry point is a paint path, so no widget was added: the classic piano roll window itself is the entry
point (`window.toggle editor=classic_piano_roll` - the verb the View menu and `MidiClipView::openInPianoRoll`
(`src/gui/clips/MidiClipView.cpp:171`) use). Driven against the built `zene` over the control socket, exit 0:

- `window.toggle classic_piano_roll` -> `{"editor": "classic_piano_roll", "panel": "", "visible": true}` (the roll
  opens the song's melody clip with it, `PianoRoll.cpp:5916-5925`)
- `window.screenshot {"window": "active"}` -> `gui/classic-roll-active.png`, 640x480, shows the roll's key strip with
  its `C4` and `C5` names beside the notes just added.
- `window.screenshot {"window": "main"}` -> `gui/classic-roll-main.png`, 1600x1000.
- sha256 `d7c81a149cd8f082f77736792f903ab98940eea3ac4a858da017078d3fa934ef` (active) and
  `1d24cf02b22dafb5d71d72bf98e926df3bdca98209a53ef3cf6c58349952a6da` (main).

What these frames do **not** show is the fixed state, and I say so plainly: at 640x480 the strip is ~20 rows, which
always holds a C row, so the roll looks the same before and after the fix. The C-free strip needs ten rows, and nothing
on the control surface resizes a floating window (`window.screenshot` has only `path` and `window`; there is no resize,
wheel or click verb in the 940-command snapshot). The fixed state is therefore proven where it can be measured - the
rendered frames the test asserts on (`stripBand`/`rowBand`, `test-17-red.log` vs `test-18-green.log`), which are the same
`QWidget::grab()` pixels `window.screenshot` renders.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `git apply -R logs/fix.patch`
  (exit 0) + rebuild (exit 0) + `ctest -R PianoRollUndoKeyTest` -> **exit 8**, `test-20-red-4b.log`; `git apply
  logs/fix.patch` (exit 0) + rebuild (exit 0) + `ctest` -> **exit 0**, `test-21-green-4b.log`. The first RED, before any
  fix existed, is `test-17-red.log` (exit 8) with the same two failures.
- **The test is deterministic.** No wall clock, no sleep, no thread: the strip is moved with
  `QScrollBar::setValue()`, which calls `verScrolled()` synchronously, and the frame is `QWidget::grab()`, which paints
  synchronously; the rows are read from the roll's own fields (`m_startKey`, `m_pianoKeysVisible`, `m_keyLineHeight`,
  `keyAreaTop()`) exactly as `paintEvent` computes them, so nothing depends on when the layout or the scrollbar range
  settles. The colours are injected through the window's style sheet (`pinnedKeyColours`, `:266`), so the pixels do not
  depend on the theme either.
- **The fix is at the cause and complete.** Callers and siblings are listed above; the one condition in the label
  painter gained one arm, `nameReferenceKey` has one caller, and the header is unchanged, so only the target that owns
  `PianoRoll.cpp` (`lmmsobjs`, and through it `zene` and every test) needed rebuilding - `build-23-green-4b.log` rebuilt
  `lmmsobjs` and relinked `zene`, and the whole `PianoRoll` family was rebuilt and re-run (`test-19-family.log`, exit 0).
- **No collateral damage.** No save format, no project element, no command, no undo class and no engine code changed:
  the diff is one GUI painter and its helper. A project saved before this fix loads and paints exactly as it did - the
  only difference is the one extra name on a strip that had none. No new limit or check exists; the `nameReferenceKey`
  scan is bounded by the rows drawn. The setting `ui/printnotelabels` still means what it did (`noteLabelsOnNameEveryWhiteRow`).
- **Verdict evidence.** REAL, not ALREADY-FIXED: the guard was in the code at this branch's head
  (`src/gui/editors/PianoRoll.cpp:3598`), the RED run above shows the nameless frame, and the sibling cluster's fix
  covers only the note editor's own column (`src/gui/noteeditor/NoteEditorParts.cpp:109-134`), which the classic roll
  does not use.

## Other findings

- The piano roll's vertical scrollbar range is derived in `resizeEvent` (`updateScrollbars`,
  `src/gui/editors/PianoRoll.cpp:4816-4832`) but `paintEvent` adjusts `m_notesEditHeight` afterwards (`:3460-3478`), so
  after a window resize the range can be one step wider than the rows drawn; scrolling to that step draws the top rows
  clamped (`topKey = clamp(...)`) instead of at the keys the row geometry names. It is a pre-existing wart, not part of
  this finding, and the test steers clear of it (`requireShortStrip`).
- The widget's own corner mark (the ruler's first bar number) is drawn over the key strip's first row, so the first row
  can never be read as "unnamed"; the test measures from the second row down (`stripBand`, `:197`).
