FIXED

Finding (Luna patrol, historical lines 254, 302-303): "Reopening a closing item list can reuse a widget already scheduled for deletion" — `WA_DeleteOnClose` schedules the panel for deferred deletion; until the event loop processes it, `find()` still finds the hidden panel and `open()` returns it; when the queued event lands, the reopened panel is deleted.

## Verdict and evidence

**REAL.** `src/gui/ItemListPanel.cpp:254` sets `WA_DeleteOnClose` and the header documents the contract (`include/ItemList.h:133`: "closing it deletes it and its source"). `find()` (old `ItemListPanel.cpp:295-298`) returned any direct child with the panel's object name, including one whose close was already accepted; `open()` (old `:300-303`) returned that child unchanged. Reachable from the real command: `window.item_list` toggles on `find()` + `isVisible()` (`src/gui/ControlCommandsAccessibleEditing.cpp:149-151`), so a script that closes then reopens before deferred-delete events run gets the closing panel back and loses it when the queue drains. Reproduced by the RED run below (FAIL at `ItemListPanelTest.cpp:511`: `find()` returned the closing panel).

Fix at the cause, keeping the documented `WA_DeleteOnClose` contract:

- `src/gui/ItemListPanel.cpp` (after fix, `find()`/`closeEvent()` at lines 295-312): `find()` iterates direct children and skips any panel with `m_closing` set, so `open()` creates a fresh panel; `closeEvent()` sets `m_closing` only when the close event was accepted (i.e. when `WA_DeleteOnClose` will actually schedule the deferred deletion). Qt exposes no public "closing" flag (`Qt::WidgetAttribute`, qt.html/WA_DeleteOnClose: "Makes Qt delete this widget when the widget has accepted the close event"), so the panel tracks it in its own close handler.
- `include/ItemList.h:158,173`: declares `closeEvent` override and the `m_closing` flag.

Callers/siblings checked: the only production caller of `open()` is `src/gui/ControlCommandsAccessibleEditing.cpp:157` (toggle at `:149-155`); it gets the fresh panel and `show()`s it — correct. `find()` callers `listShown` (`tests/src/gui/ItemListButtonsTest.cpp:80`) and `AutomationEditorEditingTest.cpp:225` only use it on panels that are not closing; behaviour unchanged. `hide()` has no panel callers in `src/` (checked), and a hidden-but-not-closed panel (constructed, never shown) is still found and reused, exactly as before. The old panel is still deleted by the queued deferred delete; nothing leaks, and `open()` measures/moves the new panel beside the canvas as before.

## Regression tests

- `tests/src/gui/ItemListPanelTest.cpp:503` — `reopeningAClosingPanelMakesAFreshOne()`: close the fixture panel (deferred delete queued, none processed), `find()` must return nullptr, `open()` must return a different, visible panel; after `sendPostedEvents(DeferredDelete)` the old `QPointer` is null and the reopened panel is still the found, visible one; the `window.item_list` toggle then closes the fresh panel normally.
- `tests/src/gui/ItemListButtonsTest.cpp` — `reopeningTheNoteListAtOnceKeepsItOpen()`: the same scenario through the real List button (open, close, reopen at once, no event processing between), verified alive after the queued delete; captures the reopened panel with `window.screenshot` when `ZENE_ITEMLIST_SHOT` is set.

Screenshot: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-88.r2/logs/itemlist-reopened.png` (sha256 `23439e29c3ab0cf5a655eddc3299cff32c55ec2e4ef1da981601132a2c86e879`), driven by `ZENE_ITEMLIST_SHOT=/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-88.r2/logs/itemlist-reopened.png QT_QPA_PLATFORM=offscreen ./ItemListButtonsTest reopeningTheNoteListAtOnceKeepsItOpen` (r2 test-1-shot.log, EXIT 0; log line 26: "captured the reopened note list with window.screenshot window=active"). It shows the reopened notes list (Start/Pitch/Length/Velocity columns, Insert/Delete/Close buttons) alive after the queued deletion landed — the state the finding says vanished. Round-2 correction: round 1 named the screenshot by bare filename, which the proof check resolved against the worktree (`<worktree>/itemlist-reopened.png`, nonexistent); the file now lives in the r2 log folder and the manifest names that path. The product fix and tests are unchanged from round 1 (commit `5087a27484`); the screenshot above was re-driven fresh in this run (test-1-shot.log).

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-88.r1/logs/)

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Build test (RED) | `CCACHE_DISABLE=1 cmake --build build --target ItemListPanelTest -j4` | build-1-red.log | 0 |
| **RED** (test only, no fix) | `cd build/tests && ctest -R '^ItemListPanelTest$' --output-on-failure` | test-1-red.log | **8** — `FAIL! ... reopeningAClosingPanelMakesAFreshOne() Compared QObject pointers are not the same ... Loc ItemListPanelTest.cpp(511)` |
| Build (GREEN) | `CCACHE_DISABLE=1 cmake --build build --target zene ItemListPanelTest ItemListButtonsTest TakeLanesPanelTest AutomationEditorEditingTest ArrangerKeysNavigatorTest -j4` | build-2-green.log | 0 |
| **GREEN** | `cd build/tests && ctest -R '^ItemListPanelTest$' --output-on-failure` | test-2-green.log | **0** — 1/1 passed |
| New slot by name | `QT_QPA_PLATFORM=offscreen ./ItemListPanelTest reopeningAClosingPanelMakesAFreshOne` | test-3-green-slot.log | 0 — `PASS reopeningAClosingPanelMakesAFreshOne()` |
| Family | `cd build/tests && ctest -R 'ItemList|TakeLanes|AutomationEditorEditing|ArrangerKeysNavigator' --output-on-failure` | test-4-green-family.log | 8 — 4/5 passed; see pre-existing failure below |
| Buttons slot build + run | `CCACHE_DISABLE=1 cmake --build build --target ItemListButtonsTest -j4`; `ctest -R '^ItemListButtonsTest$' --output-on-failure` | build-5-buttons.log, test-8-buttons.log | 0, 0 |
| Screenshot run | `ZENE_ITEMLIST_SHOT=... QT_QPA_PLATFORM=offscreen ./ItemListButtonsTest reopeningTheNoteListAtOnceKeepsItOpen` | test-9-shot.log | 0 |

### Step 4b (proof the test catches the bug)

1. `git diff -- src/gui/ItemListPanel.cpp include/ItemList.h > .../logs/fix.patch` → exit 0; `git apply -R .../logs/fix.patch` → exit 0.
2. `CCACHE_DISABLE=1 cmake --build build --target zene ItemListPanelTest AutomationEditorEditingTest -j4` → exit 0 (build-3-reverted.log).
3. `cd build/tests && ctest -R '^ItemListPanelTest$' --output-on-failure` → **exit 8** (test-5-reverted-itemlist.log): `FAIL! ... Loc ItemListPanelTest.cpp(511)`. RED reproduced without the fix.
4. `git apply .../logs/fix.patch` → exit 0; rebuild (build-4-fixed.log) → exit 0; `ctest -R '^ItemListPanelTest$'` → **exit 0** (test-7-green-itemlist.log). GREEN.

### Family / pre-existing failure

`ctest -R 'ItemList|TakeLanes|AutomationEditorEditing|ArrangerKeysNavigator'` (from `build/tests`): ItemListPanelTest, ItemListButtonsTest, ArrangerKeysNavigatorTest and TakeLanesPanelTest pass. `AutomationEditorEditingTest` fails with `FAIL! ... '!m_track.isEmpty()' returned FALSE. (no instrument to drive (LMMS_TEST_PLUGIN_DIR))` at `AutomationEditorEditingTest.cpp:107` — identical on the reverted base code (test-6-reverted-automation.log, EXIT 8, same message), a plugin-scan environment precondition unrelated to this change; its item-list slot `theItemListEditsTheAutomationPoints()` passes in both runs. Not investigated further.

### Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-88` → **exit 0**, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and file-length: "no new item in your files"). Log: gate-1-feature-check.log.

### Registration

- `src/gui/ItemListPanel.cpp` and `include/ItemList.h` are already in `tests/fork-sources.txt`; `tests/src/gui/ItemListPanelTest.cpp` and `tests/src/gui/ItemListButtonsTest.cpp` are already registered. Added reason lines for all five touched files in `tests/upstream-modifications.txt` (same commit).

## Self-check

Answers to the completion check's items (`submit_check.py`, run after the first commit; its log is `submit-check-1.log`):

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes. Reverted: `ctest -R '^ItemListPanelTest$'` EXIT 8, `FAIL! ... Loc ItemListPanelTest.cpp(511)` (test-5-reverted-itemlist.log). Restored: EXIT 0, 1/1 passed (test-7-green-itemlist.log); new slot PASS by name (test-3-green-slot.log, EXIT 0).
2. **The test is deterministic (name the seam or injected values it uses).** No wall-clock timing, sleeps or races. The seam is `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)`: `close()` queues the delete, the test asserts the old panel still exists (`QPointer` non-null), reopens, and only then drives the queued deletion itself. Observations are pointer identity (`reopened != closing`, `QPointer` nulled) and `find()` results — no clocks.
3. **The fix is at the cause and complete: every caller and sibling checked and consistent.** Cause: `find()` returned a closing panel. Fix: `closeEvent` marks the panel ineligible exactly when its close is accepted, `find()` skips such panels, `open()` therefore creates a fresh one. Production caller `ControlCommandsAccessibleEditing.cpp:149-157` (toggle + `open`) checked; test helpers `listShown` (`ItemListButtonsTest.cpp:80`) and `AutomationEditorEditingTest.cpp:225` unchanged in behaviour for non-closing panels; no `hide()` caller hides a panel in `src/`. Rejected alternative: dropping `WA_DeleteOnClose` would leak hidden panels and break the documented "closing it deletes it" contract (`include/ItemList.h:133`).
4. **No collateral damage: old projects still load, and any limit or check added does not hit other callers.** No serialization or project-data code changed; panels are UI-only (`Qt::Tool` windows). The only new check excludes panels whose close was accepted — no legitimate caller can depend on reusing one (it is already on its way out). Non-closing panels take the identical path as before; a hidden, never-closed panel is still found and reused.
5. **Not ALREADY-FIXED or FALSE-POSITIVE.** Not applicable: the verdict is FIXED, evidence above (`ItemListPanel.cpp:254`, `:295-312` after fix; RED/GREEN logs).

Realtime, undo and commands (from the task rules, checked against the diff): the change is in GUI panel code running on the UI thread; no audio-thread code is touched; no allocation, lock, wait, I/O or new signal is added on any path (`find()` iterates existing children; `closeEvent` sets one bool); undo is unaffected (no command or model change); no control command was added or changed.

Family count: five tests executed in `ctest -R 'ItemList|TakeLanes|AutomationEditorEditing|ArrangerKeysNavigator'` (non-zero). One of them, `AutomationEditorEditingTest`, fails on the reverted base as well (test-6-reverted-automation.log), so it is not caused by this change.

## Other findings

- None beyond the finding. (Noted, not changed: `open()` dereferences `make(nullptr)`'s result in the panel constructor; a `make` returning nullptr would still crash — outside this finding, same as cluster new-p16-91 noted.)
