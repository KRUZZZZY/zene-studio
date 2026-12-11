FIXED
# gui-1211-session-extract-a-groove-and-apply-it-to-3aa183147ae4: The tested Groove menu and aligned notes do not imply named choices or timing moves

## Verdict
FIXED (the named-choice half). The timing half is correct existing arithmetic, not a defect: extraction averages each note's deviation from its grid slot, so a grid-aligned source correctly yields zero timing offsets and applying it moves zero positions (it can still change velocities). The sweep's expected "applied notes move" only holds for a source with nonzero deviations, which the regression test uses.

## Evidence (code read this session)
- `src/gui/noteeditor/NoteEditorMenus.cpp:262-265` (before the fix): the Notes menu's Groove submenu offered only the generic `Apply Groove...` (`groove.apply` via a form) and `Extract Groove...` (`groove.extract`); no pooled groove was listed by name, so a groove extracted through this menu could not be chosen by name here - the user had to retype its name into the generic form.
- `src/gui/GrooveMenu.cpp:90-105`: the piano-roll toolbar Groove menu already lists every pooled groove by name under "Apply groove" from `groove.list` (`templates[].name`) and applies it at a chosen strength. This Notes > Groove submenu was the inconsistent sibling.
- `tests/src/gui/GrooveMenuTest.cpp:229-257`: the toolbar path is covered (extract "Swing", menu offers it, applying moves straight notes); no test covered the Notes menu listing a name.
- Siblings checked: `src/gui/shell/ShellCommandMenus.cpp:242-246` (clip context menu) offers the same generic forms plus a "Grooves..." list dialog - left unchanged, it is not the repro path and already surfaces the pool by name; `src/gui/GrooveMenu.cpp` (toolbar) already lists names.

## Fix
`src/gui/noteeditor/NoteEditorMenus.cpp` (`fillNotesMenu`, after the two generic entries): read the pool with `run("groove.list", {})` -> `templates`, and for each non-empty name add a separator-separated entry labelled with the name, property `groove.apply`, dispatching immediately (ask=false) with `{clip, name}` merged over the menu's clip. The menu is rebuilt on every `aboutToShow` (existing connection at `NoteEditorMenus.cpp:219`), so a groove extracted a moment earlier appears on the next open. Generic `Apply Groove...` (rename/strength via form) and `Extract Groove...` are unchanged; empty-pool behaviour is unchanged (no separator, no entries).

## Regression test
`tests/src/gui/NoteEditorTest.cpp`: `theNotesGrooveMenuListsNamedGroovesAndAppliesThem`, plus the `saveGrooveEvidence` helper (writes the open Groove submenu beside the editor to `$ZENE_EVIDENCE_PNG` when set).
- Builds a swung source clip (every second 1/16 late by 4 ticks), extracts `TestGroove1211` via `groove.extract` (grid 12), deletes the source.
- Adds a straight note at tick 12 (key 62) to the editor clip, opens the real Notes menu (`notesMenu()` emits `aboutToShow`), and requires `Groove > TestGroove1211` to exist with `controlCommand == groove.apply` and be enabled (RED: absent).
- Captures the evidence screenshot of the open submenu, triggers the named entry itself (not the `groove.apply` command directly), and requires the note to move 12 -> 16 (the extracted +4 slot offset), then one `control.undo` to restore tick 12.
- Removes the groove afterwards so the pool is left as found.

| step | command | EXIT |
|---|---|---|
| RED build (test only) | `cmake --build build --target NoteEditorTest -j4 > …/logs/build-2.log 2>&1` | 0 |
| RED run | `QT_QPA_PLATFORM=offscreen ./NoteEditorTest theNotesGrooveMenuListsNamedGroovesAndAppliesThem > …/logs/test-1-red.log 2>&1` (from `build/tests`) | 1 (`'named != nullptr' returned FALSE`, NoteEditorTest.cpp:1037) |
| GREEN build | `cmake --build build --target zene NoteEditorTest -j4 > …/logs/build-3.log 2>&1` | 0 |
| GREEN run | `ZENE_EVIDENCE_PNG=…/logs/groove-menu.png QT_QPA_PLATFORM=offscreen ./NoteEditorTest theNotesGrooveMenuListsNamedGroovesAndAppliesThem > …/logs/test-2-green.log 2>&1` | 0 |
| family | `ctest -R "NoteEditorTest|GrooveMenuTest" --output-on-failure > …/logs/test-3-family.log 2>&1` (from `build/tests`, after building `GrooveMenuTest`, build-4 EXIT 0) | 0 (2/2 passed) |
| 4b revert | `git diff -- src/gui/noteeditor/NoteEditorMenus.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch` | 0 |
| 4b rebuild (reverted) | `cmake --build build --target NoteEditorTest -j4 > …/logs/build-5-reverted.log 2>&1` | 0 |
| 4b test (reverted) | `QT_QPA_PLATFORM=offscreen ./NoteEditorTest theNotesGrooveMenuListsNamedGroovesAndAppliesThem > …/logs/test-4-reverted.log 2>&1` | 1 |
| 4b restore | `git apply …/logs/fix.patch` | 0 |
| 4b rebuild (restored) | `cmake --build build --target zene NoteEditorTest -j4 > …/logs/build-6-restored.log 2>&1` | 0 |
| 4b test (restored) | `ZENE_EVIDENCE_PNG=…/logs/groove-menu.png QT_QPA_PLATFORM=offscreen ./NoteEditorTest theNotesGrooveMenuListsNamedGroovesAndAppliesThem > …/logs/test-5-restored.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > …/logs/feature-check-1.log 2>&1` | 0 (all PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

Screenshot: `…/logs/groove-menu.png` (sha256 `8422458ce059ff2d5f6acda3ed0f6205a9b3d9b19e808a55a5fd863e52256e29`), captured by the test itself with the Groove submenu open on `TestGroove1211` beside the editor, before triggering the entry. I opened the PNG and confirmed it shows Apply Groove... / Extract Groove... / TestGroove1211.

## Self-check
- REAL vs false-positive: the missing named listing in this menu was real (code above; RED test). The zero-positions-moved half is correct math for a grid-aligned source (extraction averages deviations from grid slots); no code changed there, and the test's timing assertion uses a swung source with nonzero deviations, per the finding's own repro note.
- ASK re-verdict evidence (ALREADY-FIXED/FALSE-POSITIVE proof): not applicable - the verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE. The only sub-claim judged not-a-defect is "grid-aligned source moves zero positions", whose contract is the extraction arithmetic itself (mean deviation from the grid slot), exercised by the existing engine tests named in GrooveMenuTest/ControlGrooveCommandsTest (`GrooveTemplate` extraction); the fixable half is the missing named listing in `NoteEditorMenus.cpp`.
- ASK deterministic seam: no clock, sleep, timer or race is involved; the test drives synchronous registered commands (`groove.extract`, the menu entry's `groove.apply`, `control.undo`) and asserts on note ticks - the injected values are the fixed swung source positions {0,16,24,40,48,64,72,88} at grid 12, which extract a deterministic +4 offset for slot 1.
- Regression test fails without the fix and passes with it: demonstrated twice (initial RED test-1 EXIT 1; 4b revert test-4 EXIT 1; restored test-5 EXIT 0).
- Deterministic, no timing/sleep: extraction and application are synchronous commands; the screenshot helper only pops the menu and grabs it. No wall-clock reads.
- Cause complete / siblings: toolbar menu already listed names (GrooveMenu.cpp:90-105); clip context menu checked (ShellCommandMenus.cpp:242-246) - presents the pool via its "Grooves..." list and is outside the repro path, unchanged. Generic form entries kept, so strength-by-form users are unaffected.
- Collateral: only additive menu entries when the pool is non-empty; no saved-data, project-format, undo-model or command-schema change (no new commands). One undo step verified in the test.
- Realtime: GUI menu construction only; nothing on the audio thread.
- Registration: no new files; both changed files are pre-existing fork sources (feature_check fork-sources PASS).
- Complexity/file-length: feature_check PASS (no new items).

## Other findings
- The clip context menu (`ShellCommandMenus.cpp:242-246`) still offers only generic groove forms plus a "Grooves..." list dialog; adding named apply entries there would be consistent but is outside this finding's repro path, so it was not changed here.
