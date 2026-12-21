FIXED

new-p16-90: Clearing an edited cell can produce a blank refusal message. Verdict REAL, fixed.

## Decision and evidence

`src/gui/ItemListPanel.cpp` (before): `ItemListModel::setData` stored
`m_badEntry = read ? QString() : value.toString()` (was :217), so a cleared numeric cell
(`""`, parse fails) stored the same empty string as a successful parse. `showResult`
(was :388-390) chose the parse message only when `!bad.isEmpty()`, otherwise it fell back to
`m_source->lastError()` — empty after no earlier refusal (`Not done: ` with no explanation),
or whatever an earlier refusal left there (stale). The new regression test on the unfixed code
showed exactly that: `Actual (m_panel->statusText()) : "Not done: "` (test-6.log).
`ItemListModel`/`showResult` had no other guard: `ItemListSource::parse` returns false for `""`
for Number/Percent/Key and for a cleared position/length (`src/gui/ItemListPanel.cpp:90-120`),
and several sources return false without setting a message at all (e.g.
`src/gui/noteeditor/ItemListNoteSources.cpp:134-136`, `src/gui/ItemListSurfaceSources.cpp:93`,
`src/gui/editors/ItemListAutomationSource.cpp:90`), which also produced a blank `Not done: `.

## Fix

`src/gui/ItemListPanel.cpp` only (no header change: the model is file-local):

- `m_badEntry` is now `std::optional<QString>`: engaged (even for `""`) on a parse failure,
  `std::nullopt` when the text read. A cleared cell is therefore distinguishable from a good parse.
- Added `takeBadEntry()`, which returns and clears the entry: `showResult` takes it, so one typed
  failure is shown once and cannot be reused by a later Insert/Delete/step (the sibling paths that
  call `showResult(ok)` directly: `insertItem`, `removeItems`, `stepCurrent`).
- `showResult` now: an engaged bad entry wins over any source error (no stale reuse); else the
  source's `lastError()`; else, on a refusal with no message from either, the generic
  `the edit was refused` — so `Not done: ` is never blank. Success still clears the status line.

Siblings checked (fff grep for `badEntry`, `showResult`, `lastError`/`refuse` in `src/gui/`):
`badEntry` had exactly the one writer (`setData`) and one reader (`showResult`); all four
`showResult` callers (model `edited`, insert, remove, step) go through the one implementation
above. No control command, saved-data format, limit or audio-thread code is touched; a parse
failure still never reaches `setValue`, so undo behaviour is unchanged.

## Regression test

`tests/src/gui/ItemListPanelTest.cpp`, `clearingACellShowsWhyItWasRefused` (new), plus a minimal
`StubListSource` double in the same file for the stale-error and step-refusal cases the real
notes source cannot produce deterministically. It covers, in order:

- real notes panel: clearing the velocity cell (`""`) is refused, volume stays 100, status is
  exactly `Not done: "" is not a value for this column`;
- source refusal (999) shows the source message and changes nothing;
- clearing after that shows the parse message for `""`, not the stale source message;
- bad text (`loud`) shows its parse message;
- a step refusal right after a bad entry shows the source message, not the stale bad text;
- a valid edit (43) applies and clears the status.

No sleeps or wall-clock assertions: failure/success waits use the file's existing bounded
`QTRY_*` waits for the model's queued `edited` signal. No skip macros (no `QSKIP` etc.) were added.

Test matrix: normal path (valid edit), parse failure (empty and non-empty), source refusal,
stale-source and stale-bad-entry reconfiguration, step sibling; audio-thread constraints: GUI
widget code only, nothing on the audio thread; platform: existing offscreen QtTest target,
`std::optional` (C++20), no Qt-6-only API.

## Commands

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-90.r1/logs` ($LOG). Final 4b cycle
on the committed code is build-9/test-6 (red) and build-10/test-7 (green); the earlier
build-1/test-1 and build-2/test-2 cycle showed the same red/green before a one-line cleanup
(`takeBadEntry` now calls `badEntry()`), after which the whole cycle was rerun (build-8/test-5).

| Step | Command | EXIT |
|------|---------|------|
| RED build (test first) | `cmake --build build --target ItemListPanelTest -j4 > $LOG/build-1.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R '^ItemListPanelTest$' --output-on-failure > $LOG/test-1.log 2>&1` | 8 (new test failed: actual `"Not done: "`) |
| GREEN build | `cmake --build build --target zene ItemListPanelTest ItemListButtonsTest -j4 > $LOG/build-2.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R 'ItemList' --output-on-failure > $LOG/test-2.log 2>&1` | 0 (ItemListPanelTest + ItemListButtonsTest) |
| 4b revert | `git diff -- src/gui/ItemListPanel.cpp > $LOG/fix.patch && git apply -R $LOG/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target ItemListPanelTest -j4 > $LOG/build-9.log 2>&1` | 0 |
| 4b RED test | `cd build/tests && ctest -R '^ItemListPanelTest$' --output-on-failure > $LOG/test-6.log 2>&1` | 8 (`27 passed, 1 failed`; actual `"Not done: "`) |
| 4b reapply | `git apply $LOG/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target zene ItemListPanelTest ItemListButtonsTest -j4 > $LOG/build-10.log 2>&1` | 0 |
| 4b GREEN test | `cd build/tests && ctest -R 'ItemList' --output-on-failure > $LOG/test-7.log 2>&1` | 0 (`100% tests passed out of 2`) |
| 4b GREEN single | `cd build/tests && ./ItemListPanelTest clearingACellShowsWhyItWasRefused > $LOG/test-8.log 2>&1` | 0 (PASS, `Totals: 3 passed`) |
| GUI harness build | `g++ -std=c++20 -fPIC -shared -O2 $LOG/gui-clear/inject.cpp -o $LOG/gui-clear/libinject.so $(pkg-config --cflags --libs Qt6Widgets Qt6Test) > $LOG/build-7.log 2>&1` | 0 |
| GUI harness | `cd tests && python3 $LOG/gui-clear/drive.py <worktree>/build/zene > $LOG/gui-harness-4.log 2>&1` | 0 (see GUI proof) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOG/feature-check.log 2>&1` | 0, `RESULT: PASS` (all 8 gates PASS; no new complexity/file-length items) |

## GUI proof

Scratch harness in `$LOG/gui-clear/` (outside the repo): `drive.py` starts the real `build/zene`
over the control socket with an `LD_PRELOAD` inject library, builds a track/clip/three notes,
opens the note editor and its item list (`window.item_list`, surface `notes` — setup only), then
touches a trigger file. The inject runs in the GUI thread and drives the real
`zeneItemList-notes` `QTableView` itself: it double-clicks the first note's Velocity cell
(the offscreen double-click opened no editor, logged in `inject.log`), presses the list's
documented F2 edit key, Ctrl+A + Backspace clears the editor (`editor text=100` →
`editor after clear=`), Return/Enter and a click-away commit it, and the done file records the
status label: `Not done: "" is not a value for this column`. `drive.py` then takes
`window.screenshot {window: "active"}` and checks no velocity changed (all 100) via `note.list`.
All checks PASS, EXIT=0 (`gui-harness-4.log`).

Screenshot `$LOG/gui-clear/after-clear.png` (432x336, sha256
`e1da20e0dc3236b01a2326794ddda7cc125c84c733001c66c4d74d7dcd5a6a7f`, sha256sum EXIT=0): I opened
it. It shows the notes item-list panel itself — Start/Pitch/Length/Velocity columns, all three
velocities still 100 — with the status line at the bottom reading
`Not done: "" is not a value for this column`. That is the state the finding describes, produced
by editing the cell widget, not by a control command.

## Self-check

- **Red/green:** without the product change the new test fails EXIT=8 with the blank
  `"Not done: "` (test-6.log, final 4b revert); with it, `ctest -R ItemList` EXIT=0 and the
  single test EXIT=0 (test-8.log). Both directions were run this session on the final code.
- **Determinism:** the regression test uses no sleeps, timestamps or races; it waits only with
  the existing bounded `QTRY_*` for the queued `edited` signal. (The scratch GUI harness uses a
  600 ms timer to let that signal land before reading the label; it is not the regression test.)
- **Fix at the cause, callers and siblings:** the cause is the empty-string sentinel in
  `ItemListModel::setData`/`showResult`; fixed with `std::optional` there. Every `showResult`
  caller (cell edit, Insert, Delete, step) shares the single implementation, and `takeBadEntry`
  stops a shown parse failure leaking into those later operations. Sources that refuse without
  a message (listed in Decision) get the generic fallback instead of a blank line, and no other
  source behaviour changes.
- **Collateral damage:** none to saved data or limits: no project format, command, schema or
  range is touched, and no check was added that could reject a legitimate edit — parse-failing
  text was already refused, it is only reported correctly now. Valid edits behave as before
  (status cleared, value applied — asserted in the test).
- **Realtime/undo/commands:** GUI-thread widget code only; nothing allocates, locks, waits or
  logs on the audio thread. No control command was added (the ControlCommandsSnapshot canary is
  untouched). Undo is unchanged: a parse failure still reaches neither `setValue` nor any command.
- **Registration and gates:** no new product or test file — `src/gui/ItemListPanel.cpp` and
  `tests/src/gui/ItemListPanelTest.cpp` are already registered, and `feature_check.py` EXIT=0
  with every gate PASS (`feature-check.log`), including complexity (no new item; new functions
  are the trivial stub overrides and the branched-free test body) and file-length.
- **GUI proof:** driven through the real table widget in `build/zene` and screenshotted with
  `window.screenshot`; I opened the PNG and read the exact refusal text under the unchanged
  table (see GUI proof, sha256 above).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable — verdict FIXED on a REAL bug, proven by
  the red run showing `"Not done: "` on the unfixed code.
- **No skips:** the new test contains no `QSKIP`/`QEXPECT_FAIL`/skip macro; nothing was weakened.

## Other findings

- The offscreen `QTest::mouseDClick` on the table viewport opened no cell editor in the harness
  (inject.log: `double-click opened no editor; F2 on the table`), and Return/Enter in the cell
  editor did not commit it there (a click-away did). That is existing widget/platform behaviour
  outside this bug; the documented F2 edit key works. Noted here only; not changed in this unit.
