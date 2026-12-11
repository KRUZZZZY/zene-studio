FIXED
# gui-1211-session-extract-a-groove-and-apply-it-to-3aa183147ae4: The tested Groove menu and aligned notes do not imply named choices or timing moves

## Verdict
FIXED. Round 1 added the named groove listing to the Notes menu's Groove submenu. Round 2 (reviewer send-back) makes extraction and both generic and named application through that menu honour the selected-notes scope the menu states, while whole-clip behaviour is retained when nothing is selected. The "zero positions moved" half of the original sweep is correct arithmetic for a grid-aligned source (extraction averages deviations from grid slots), not a defect.

## Evidence (code read this session)
- Round 1: `src/gui/noteeditor/NoteEditorMenus.cpp` Groove submenu offered only generic `Apply Groove...`/`Extract Groove...`; the toolbar menu already listed pooled grooves by name (`src/gui/GrooveMenu.cpp:90-105`).
- Round 2 send-back, verified in code: the menu header states "Acting on N selected note(s)" (`NoteEditorMenus.cpp:238`) from `noteScope()`, and Quantise/Velocity/Timing already pass `scoped = {clip, scope}` (`NoteEditorMenus.cpp:242,249-253`), but the Groove entries dispatched with only `where = {clip}` and both handlers read/applied `clip->notes()` unconditionally (`ControlCommandsGroove.cpp` extract, `ControlCommandsGrooveEdit.cpp` apply).
- Precedent for the fix shape: `groove.quantize` already takes an optional `scope` (`clip`|`selection`) enum and restricts its targets to selected notes (`ControlCommandsGrooveEdit.cpp` `quantizeTargets`, schema enum). The new `scope` on `groove.apply`/`groove.extract` mirrors it exactly; absent still means whole clip, so existing socket/toolbar/clip-menu callers are unchanged.

## Fix
- `src/core/ControlCommandsGrooveEdit.cpp:214` `applyTargets()` + use at `:265`: `groove.apply` applies only to selected notes when `scope == "selection"`; args schema gains the optional `scope` enum (default whole clip).
- `src/core/ControlCommandsGroove.cpp:162` `extractSource()` + use at `:192`: `groove.extract` captures only from selected notes when `scope == "selection"`; schema gains the same optional enum. A selection-scoped extract with no selected notes hits the existing "no note a slot can be measured from" refusal.
- `src/gui/noteeditor/NoteEditorMenus.cpp:262-285`: generic Apply, generic Extract and every named pool entry now dispatch with `scoped` (clip + the menu's live `noteScope()`) instead of clip-only, so selected-notes scope is honoured and nothing-selected stays whole-clip. Named entries from round 1 retained.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json`: `groove.apply` and `groove.extract` entries gain the `scope` property and the matching description sentences, keeping the offline bridge surface faithful to the binary (no new command ids; `ControlCommandsSnapshot` passes).

## Regression tests
`tests/src/gui/NoteEditorTest.cpp` (helpers `runGrooveForm`/`grooveStep`/`verifySelectionApply` are plain private methods, deliberately not slots):
- `theNotesGrooveMenuListsNamedGroovesAndAppliesThem` (round 1, retained): named listing + apply + one undo, whole-clip when nothing selected.
- `extractingAGrooveReadsOnlyTheSelectedNotes` (new): slot 1 holds a selected note at +4 ticks/velocity 120 and an unselected one at 0/60. Drives Notes > Groove > Extract Groove... through its real CommandForm with one note selected; asserts the extracted slot-1 step is timing +4, velocity 120 (whole-clip averaging would give +2/90).
- `applyingAGrooveMovesOnlyTheSelectedNotes` (new): a feel groove (slot1 -3/120, slot2 +2/80, slot3 -2/100); drives the generic Apply Groove... form and then the named `SelGroove1211` entry, each with only the slot-1 note selected. Asserts the selected note moves 12->9 and velocity 100->120, the unselected notes at 24 (velocity 100) and 36 (velocity 77) are byte-identical in tick and velocity, and one `control.undo` restores the selected note after each application.

| step | command | EXIT |
|---|---|---|
| RED build (tests only) | `cmake --build build --target NoteEditorTest -j4 > …/r2/logs/build-2.log 2>&1` | 0 |
| RED run | `QT_QPA_PLATFORM=offscreen ./NoteEditorTest extractingAGrooveReadsOnlyTheSelectedNotes applyingAGrooveMovesOnlyTheSelectedNotes > …/r2/logs/test-1-red.log 2>&1` (from `build/tests`) | 2 (extraction slot-1 timing Actual 2, Expected 4; unselected note at 24 moved by both generic and named apply) |
| GREEN build | `cmake --build build --target zene NoteEditorTest ControlGrooveCommandsTest GrooveMenuTest -j4 > …/r2/logs/build-3-green.log 2>&1` | 0 |
| GREEN run | `ZENE_EVIDENCE_PNG=…/r2/logs/groove-menu.png QT_QPA_PLATFORM=offscreen ./NoteEditorTest theNotesGrooveMenuListsNamedGroovesAndAppliesThem extractingAGrooveReadsOnlyTheSelectedNotes applyingAGrooveMovesOnlyTheSelectedNotes > …/r2/logs/test-2-green.log 2>&1` | 0 |
| family (first) | `ctest -R "NoteEditorTest|GrooveMenuTest|ControlGrooveCommandsTest|ControlCommandsSnapshot" … > …/r2/logs/test-3-family.log` | 8 (test-structure defect only: helper `verifySelectionApply()` auto-discovered as a slot; all real tests passed) |
| family (after helper moved out of slots) | same ctest `> …/r2/logs/test-5-family.log` | 0 (4/4 passed, incl. ControlCommandsSnapshot) |
| 4b revert | `git diff -- src/core/ControlCommandsGroove.cpp src/core/ControlCommandsGrooveEdit.cpp src/gui/noteeditor/NoteEditorMenus.cpp tools/mcp-zene-control/zene_control/commands_snapshot.json > …/r2/logs/fix.patch && git apply -R …/r2/logs/fix.patch` | 0 |
| 4b rebuild (reverted) | `cmake --build build --target NoteEditorTest -j4 > …/r2/logs/build-5-reverted.log 2>&1` | 0 |
| 4b test (reverted) | `QT_QPA_PLATFORM=offscreen ./NoteEditorTest extractingAGrooveReadsOnlyTheSelectedNotes applyingAGrooveMovesOnlyTheSelectedNotes > …/r2/logs/test-6-reverted.log 2>&1` | 2 (same two failures; note the round-1 named listing stays in place under this revert, so this isolates the scope hunks) |
| 4b restore | `git apply …/r2/logs/fix.patch` | 0 |
| 4b rebuild (restored) | `cmake --build build --target zene NoteEditorTest -j4 > …/r2/logs/build-6-restored.log 2>&1` | 0 |
| 4b test (restored) | `ZENE_EVIDENCE_PNG=…/r2/logs/groove-menu.png QT_QPA_PLATFORM=offscreen ./NoteEditorTest theNotesGrooveMenuListsNamedGroovesAndAppliesThem extractingAGrooveReadsOnlyTheSelectedNotes applyingAGrooveMovesOnlyTheSelectedNotes > …/r2/logs/test-7-restored.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > …/r2/logs/feature-check-1.log 2>&1` | 0 (all PASS) |

Screenshot: `…/r2/logs/groove-menu.png`, captured by the test with the Groove submenu open listing `SelGroove1211` beside the editor while the D5 note is selected (white outline), before triggering the named entry. I opened the PNG and confirmed the menu entry, the selection outline and the editor state are visible.

## Self-check
- FAILS without the fix / PASSES with it: RED exit 2 (test-1) and 4b-reverted exit 2 (test-6) vs restored exit 0 (test-7); commands and codes in the table above.
- Deterministic: no clocks, sleeps or races; the tests drive synchronous commands through the real menu actions and CommandForms and assert on fixed ticks/velocities (injected values: swung positions {0,16,24,40,48,64,72,88} at grid 12; feel steps slot1 -3/120, slot2 +2/80, slot3 -2/100). The one intermediate family failure was a QtTest slot-discovery artefact in my helpers, fixed by moving them out of the slots section - not a timing issue.
- Cause complete / siblings: toolbar Groove menu (`GrooveMenu.cpp`) has no selection concept (it acts on the current clip) and is untouched; clip context menu (`ShellCommandMenus.cpp:242-246`) passes no scope, so it keeps whole-clip behaviour via the new default; socket callers without `scope` are unchanged. All three Notes-menu Groove entry points (generic apply, generic extract, named apply) now carry the same `scoped` the rest of the menu uses.
- Sibling commands in the changed command files, one by one: `groove.apply` and `groove.extract` are the two widened here (optional `scope`, whole-clip default). `groove.quantize` already carries the identical `scope` semantics and is untouched - it is the precedent both now mirror. `groove.list` is read-only pool state and never touches notes. `groove.set`, `groove.rename` and `groove.remove` edit only the pool (their inverse is the pool action checkpoint in `ControlCommandsGroovePool.cpp`), never a clip's notes, so a note scope cannot apply to them and they are untouched.
- No collateral damage: `scope` is optional with whole-clip default; no saved-data/project format change; no new command ids (snapshot canary passes, snapshot JSON updated for the two widened schemas); undo remains the clip journal checkpoint, verified one-step in both apply tests.
- ALREADY-FIXED/FALSE-POSITIVE proof: not applicable - verdict FIXED. The only not-a-defect sub-claim (grid-aligned source extracts zero offsets) rests on the extraction contract in `GrooveTemplate.h:96-101` (slot step = mean deviation from the grid slot).
- Realtime: menu construction and edit-time command handlers only; nothing on the audio thread.
- Registration/gates: no new files; changed files are pre-existing fork sources plus the derived snapshot; feature_check all PASS.

## Other findings
- The clip context menu (`ShellCommandMenus.cpp:242-246`) still offers only generic groove forms (now whole-clip by default) plus a "Grooves..." list; adding named/scope-aware entries there is outside this finding's repro path and was left unchanged (noted in round 1).
