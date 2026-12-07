FIXED

# cluster new-p15-146: an organiser update could delete a PluginBrowser row under its own context menu

## Verdict evidence

REAL, and fixed at the cause. Before the fix:

- `src/gui/PluginBrowser.cpp` (pre-fix lines 95-96 and 253-255): both organiser paths - the
  `pluginorganiser::Notifier::changed` connection in the constructor and each row's
  `PluginDescWidget::organised()` connection - posted `QTimer::singleShot(0, ...)` to
  `rebuildKeepingView()`.
- `src/gui/PluginBrowser.cpp` (pre-fix line 272, in `addPlugins()`): `m_descTree->clear()` deletes
  every item widget, including the row whose menu is open.
- `src/gui/PluginBrowser.cpp` (pre-fix lines 436-446): `PluginDescWidget::contextMenuEvent()` owns
  a stack `QMenu contextMenu(this)` and blocks in `contextMenu.exec(...)`, a nested event loop in
  which the zero-delay rebuild timer runs. Deleting the row therefore deletes the stack menu under
  its own handler.
- Reproduced in-session before any product change: the first form of the regression test (no
  safeguard) aborted with `double free or corruption (out)` when the organiser change landed
  inside the menu's loop (ctest `Timeout` after the abort hung in the crash reporter;
  `logs/test-3-red.log`). That is the reported use-after-free, seen directly.

The fix (all in `src/gui/PluginBrowser.cpp` / `include/PluginBrowser.h`):

- `PluginDescWidget::contextMenuEvent()` emits `contextMenuOpened()` before `exec()`
  (`src/gui/PluginBrowser.cpp:487`) and `contextMenuClosed()` after it returns (`:496`);
  declarations at `include/PluginBrowser.h:99-100`, documented at `:97-98`.
- `PluginBrowser::scheduleRebuild()` (`src/gui/PluginBrowser.cpp:211`) is now the single entry
  point for both organiser paths (`:96` notifier, `:300` row `organised()`); while
  `m_contextMenusActive > 0` (`include/PluginBrowser.h:73`) it only sets `m_rebuildPending`, and
  its timer callback re-checks the count before rebuilding, so a menu opened after the timer was
  posted is also safe.
- `contextMenuClosed()` (`src/gui/PluginBrowser.cpp:240`) decrements and, when the last menu has
  closed and a rebuild is pending, schedules it - the timer then fires in the outer loop, after
  the handler (and its stack menu) is gone.
- `rebuildKeepingView()` itself defers the same way (`src/gui/PluginBrowser.cpp:251-259`), so any
  future direct caller cannot clear the tree under an active menu either.
- Row widgets are created only in `addOne()` (`src/gui/PluginBrowser.cpp:300-302` are the only
  `PluginDescWidget` constructions/connections besides the constructor at `:325` pre-fix), so the
  opened/closed connections cover every row. The count (not a bool) also covers the "Move to
  Folder..." sub-dialog, which runs inside the same `exec()`.

Sibling checked, not changed: `EffectSelectDialog`'s row menu
(`src/gui/modals/EffectSelectDialog.cpp:258-262`) owns its menu as a child of the dialog, and its
notifier handler (`:266-269`) refreshes model roles on the dialog - nothing there deletes the menu
or a row widget under the handler, so the same defect does not apply.

## Regression test

`tests/src/gui/PluginBrowserMenuLifetimeTest.cpp` (new; registered last in `tests/CMakeLists.txt`
before the `LMMS_TESTS` loop, in the `LMMS_TEST_PLUGIN_DIR` group, with a `tripleoscillator`
dependency and the offscreen ctest property; listed in `tests/all-sources.txt` and
`tests/upstream-modifications.txt`):

- `anOrganiserChangeDuringARowMenuWaitsForTheMenuToClose` - builds the real `PluginBrowser`,
  sends a real `QContextMenuEvent` to a real row, and from a zero-delay timer inside the menu's
  `exec()` loop makes two real organiser changes (`pluginorganiser::setEntry`, which fires the
  real notifier). A chain of zero-delay sentinel timers scheduled after the browser's rebuild
  timer records, on a later loop turn, whether the row and menu survived; the tree model's
  `modelAboutToBeReset` signal (emitted before items are deleted) records a rebuild starting
  while the menu is open and reparents the stack menu to the top level so the unfixed code fails
  as that assertion instead of double-freeing. After the menu closes it asserts the deferred
  rebuild ran (the old row is gone, new rows exist). No sleeps or wall-clock waits: the
  synchronisation is the event loop itself.
- `anOrganiserChangeWithoutAMenuStillRebuildsTheTree` - the ordinary path: no menu, an organiser
  change still rebuilds on the next turn.

An earlier form of the test called `QCoreApplication::processEvents()` from inside the menu and
passed on the unfixed code (`logs/test-1-red.log`, EXIT=0): `processEvents()` does not deliver
the browser's timer from inside that callback, so the test was wrong and was rewritten with the
sentinel chain - after which it failed on the unfixed code (above).

## GUI evidence (screenshots)

Driven through the same test binary, which right-clicks the real row widget and makes the real
organiser changes inside its menu loop; with `QWEN_CAPTURE_DIR` set it renders the still-open
menu after those changes have been processed, then the rebuilt browser after the menu closed
(`window.screenshot window=active` for the browser; the offscreen platform does not report the
popup menu as the active window, so the menu frame uses the `QWidget::grab()` fallback the
Inspector capture harness records - see the mechanism line in `logs/test-10-capture.log`):

- `logs/screenshots/pluginbrowser-menu-open.png` - the row's context menu ("Send to new
  instrument track", "Add to Favourites", "Hide", "Move to Folder...") still open after two
  organiser changes landed inside its `exec()` loop. On the unfixed code this is the moment the
  row and this stack menu are deleted (the direct-badge run aborted there instead).
  sha256 `79185581d7c291ec5a68e36ec4a09bbdaaeb1a732133a5fa41c94a29c801a80c`.
- `logs/screenshots/pluginbrowser-after-menu.png` - the browser after the menu closed: the
  deferred rebuild has run and the tree was rebuilt (TripleOscillator row present).
  sha256 `1d152029fb13d7bf4c5e86af7702599fcfe7da8b33b4326a4294b2480a01b6e1`.

Capture command (EXIT=0, `logs/test-10-capture.log`):
`QWEN_CAPTURE_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-146.r1/logs/screenshots QT_QPA_PLATFORM=offscreen ./PluginBrowserMenuLifetimeTest anOrganiserChangeDuringARowMenuWaitsForTheMenuToClose` (from `build/tests`).

## Commands and EXIT codes

Builds/tests were run from the worktree; ctest from `build/tests`; logs under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-146.r1/logs/`.

| step | command | EXIT |
|---|---|---|
| RED (pre-fix, sentinel form) | `ctest -R '^PluginBrowserMenuLifetimeTest$' --output-on-failure > logs/test-5-red.log` | 8 (clean assertion: rebuild while menu open) |
| GREEN build | `cmake --build build --target zene PluginBrowserMenuLifetimeTest PluginScanCacheTest -j4 > logs/build-9-green.log` | 0 |
| GREEN | `ctest -R '^PluginBrowserMenuLifetimeTest$' --output-on-failure > logs/test-6-green.log` | 0 |
| family | `ctest -R '^(PluginBrowserMenuLifetimeTest\|BrowserSearchRowsTest\|BrowserTempoKeyGuiTest\|BrowserProjectMediaTest\|BrowserCatalogTest\|BrowserTempoKeyTest\|EffectPickerOrganiserTest\|PluginScanCacheTest)$' --output-on-failure > logs/test-13-family.log` | 0 |
| 4b extract patch | `git diff -- include/PluginBrowser.h src/gui/PluginBrowser.cpp > logs/fix.patch` | 0 |
| 4b reverse-apply | `git apply -R logs/fix.patch` | 0 |
| 4b rebuild without fix | `cmake --build build --target zene PluginBrowserMenuLifetimeTest -j4 > logs/build-12-4b-red.log` | 0 |
| 4b RED without fix | `ctest -R '^PluginBrowserMenuLifetimeTest$' --output-on-failure > logs/test-11-4b-red.log` | 8 (`'!outcome->rebuildWhileMenuOpen' returned FALSE`) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b rebuild with fix | `cmake --build build --target zene PluginBrowserMenuLifetimeTest PluginScanCacheTest -j4 > logs/build-13-4b-green.log` | 0 |
| 4b GREEN with fix | `ctest -R '^PluginBrowserMenuLifetimeTest$' --output-on-failure > logs/test-12-4b-green.log` | 0 |
| gates (1st) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log` | 1 (ALL-sources recipe: new test file not yet staged for `git ls-files`) |
| gates (2nd, after `git add tests/src/gui/PluginBrowserMenuLifetimeTest.cpp`) | same command, `logs/gates-2.log` | 0 - all 8 PASS |

No audio-thread code is touched (GUI thread only; no allocation/locking changes on any realtime
path), no control commands were added, and saved data is unaffected - the organiser entries and
their file format are unchanged; only the timing of the browser's redraw moves, to after the menu
handler returns.

## Other findings

None observed in scope. (The EffectSelectDialog sibling above was checked and does not have the
defect; no change made there.)

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it:** proven by
  procedure step 4b in this session - `git apply -R logs/fix.patch` (EXIT=0), rebuild
  (`logs/build-12-4b-red.log`, EXIT=0), ctest RED (`logs/test-11-4b-red.log`, EXIT=8,
  `'!outcome->rebuildWhileMenuOpen' returned FALSE`); then `git apply logs/fix.patch` (EXIT=0),
  rebuild (`logs/build-13-4b-green.log`, EXIT=0), ctest GREEN (`logs/test-12-4b-green.log`,
  EXIT=0). The same RED/GREEN pair was seen before the patch dance (`logs/test-5-red.log`
  EXIT=8, `logs/test-6-green.log` EXIT=0).
- **Deterministic, no wall-clock timing/sleeps/races:** the test drives the real
  `QContextMenuEvent` through `QCoreApplication::sendEvent`, makes the organiser change from a
  zero-delay timer callback inside the menu's `exec()` loop, and synchronises on the event loop
  itself - a chain of zero-delay sentinel timers scheduled after the browser's rebuild timer, so
  by the last link the rebuild (and any deferred deletion) has had its turns with the menu still
  open - plus the model's `modelAboutToBeReset` signal, which fires synchronously before any item
  is deleted. No `QTest::qWait`, sleeps, timestamps or worker-thread timing anywhere in the test;
  `flushEvents()` only delivers already-due events/timers.
- **At the cause and complete, every caller/sibling checked:** both pre-fix rebuild callers
  (notifier `src/gui/PluginBrowser.cpp:96` and row `organised()` `:300`) now go through the one
  `scheduleRebuild()`; `rebuildKeepingView()` (`:251`) defers for any direct caller too; the
  active count covers nested sub-dialogs (Move to Folder) and multiple menus. The sibling
  `EffectSelectDialog` menu/refresh path was read (`src/gui/modals/EffectSelectDialog.cpp:258-269`)
  and cannot delete its menu under the handler (menu is a dialog child, refresh touches model
  roles only), so it is unchanged. No caller was left posting an unguarded rebuild: the only
  other `rebuildKeepingView`/`addPlugins` callers are `showEvent` (first show, no menu can be up)
  and the guarded function itself.
- **No collateral damage:** no saved-data format changes (organiser entries/config untouched, no
  project serialisation touched), no new limits or checks that could reject legitimate callers -
  the only behaviour change is *when* the already-scheduled rebuild runs (after the menu handler
  returns instead of inside its nested loop; multiple pending changes coalesce into the single
  rebuild that reflects the latest organiser state). The 8-test family around the change passes
  (`logs/test-13-family.log`, EXIT=0: the new test, BrowserSearchRows/BrowserTempoKeyGui/
  BrowserProjectMedia/BrowserCatalog/BrowserTempoKey, EffectPickerOrganiserTest,
  PluginScanCacheTest), which includes the tests that load existing projects/fixtures. Audio
  thread: GUI-thread only, nothing added to any realtime path. Undo/commands: no control commands
  added (the ControlCommandsSnapshot canary is untouched), no undo steps involved.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED (first line
  of this report), backed by the pre-fix double-free reproduction in `logs/test-3-red.log` and the
  RED/GREEN pair above, not by a code-reading claim alone.
