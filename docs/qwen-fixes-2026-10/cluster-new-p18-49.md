FIXED

# cluster new-p18-49 - the Document Type menu shows internal identifiers

## Verdict: REAL

`Project Tools > Document Type` built its items with the raw document-type string as the text, so a person read
`production`, `mastering` and `live` - the identifiers `project.settings` takes - while every other surface of the
same file names them for people.

## Evidence (file:line, current tree)

- `src/gui/LibraryCommandMenus.cpp:109` (before the fix) - `QAction* action = types->addAction(type);` inside
  `documentTypeMenu()` (`:99-118`). The loop walks `ProjectInfo::documentTypes()`, which is
  `{"production", "mastering", "live"}` (`src/core/ProjectInfo.cpp:76-80`), and passes each string straight to
  `QMenu::addAction`, which makes it the item's text.
- `src/gui/LibraryCommandMenus.cpp:307-312` - `documentTypeLabel()` is the file's own name-for-people mapping
  (`mastering` -> `tr("Mastering")`, `live` -> `tr("Live")`, the default -> `tr("Production")`), declared as the
  interface's contract in `include/LibraryCommandMenus.h:60-61` ("a document type's name as the interface shows it
  (\"Mastering\")").
- The two siblings already use it: `newDocumentMenu()` (`src/gui/LibraryCommandMenus.cpp:150`, the New Document
  submenu) and `taggedTitle()` (`:319`, `:324`, the window-title tag). `documentTypeMenu()` was the only place that
  did not, which is why the same three types appeared as `Mastering` in one submenu and `mastering` in the other.
- The pre-fix rendering is in the RED runs below: `Actual (shown): "production"`, `Expected: "Production"`.

## Fix (one line, at the cause)

`src/gui/LibraryCommandMenus.cpp:109`:

```cpp
QAction* action = types->addAction(documentTypeLabel(type));
```

Nothing else in the product changed: the item is still checkable, still exclusive (`QActionGroup`, `:104-105`),
still ticked for the current type (`:111`), still declares `controlCommand = project.settings` (`:113`) and still
runs `project.settings` with the RAW identifier `type` in its lambda (`:115`). No new command, no new file in
`src/`, no header change, so no other target needs a rebuild for a declaration change.

## Test matrix (written before the edit)

| Path | What it must do | Where it is proven |
| --- | --- | --- |
| normal | one item per `documentTypes()`, in order, each labelled `documentTypeLabel(type)`, the current type ticked | `DocumentTypeMenuLabelsTest::theTypesAreNamedAsTheInterfaceNamesThem` (new) + `LibraryMenusTest::theDocumentTypeMenuTicksOneTypeAtATime` (existing, updated) |
| normal (sibling) | New Document keeps its labels | `LibraryMenusTest::theProjectMenuOffersOtherProjectsAndTypedDocuments` (unchanged, still passes) |
| failure / refusal | none in this area: the fix adds no limit or check, and `documentTypeLabel` still falls back to "Production" for an unknown type; the only producer of the strings is `documentTypes()` | read of `:307-312`; no new refusal path exists to test |
| exhaustion | not applicable: three fixed types, no capacity, no allocation the caller can exhaust | - |
| reconfiguration | choosing an item still applies ITS type (`live` -> `documentType == "live"`), the tick moves off the replaced one, and the command arguments stay the raw identifiers | `DocumentTypeMenuLabelsTest::anEntryAppliesTheTypeItsNameStandsFor` (new); `LibraryMenusTest::aSettingsCommandSwitchesToItsDocumentView` and `loadingDefaultProductionRestoresArrangeView` (unchanged) |
| audio thread | nothing on it: the changed function builds a menu on the GUI thread; no engine, render, play-handle or mixer code is touched | `git diff --stat` = one product line; `submit_check` realtime heuristic has no hit |
| supported platforms | Qt 5.15 and Qt 6: `QMenu::addAction(const QString&)`, `QAction::text()`/`trigger()` only; the test uses `QTemporaryDir`, `QMenu`, `QCoreApplication::processEvents()` - none is Qt-6-only | build of the target with this tree's Qt 6.12; no new include in product code |

Prerequisites checked before writing it: `LibraryCommandMenus::populateProject` and `documentTypeLabel` are
`LMMS_EXPORT` (`include/LibraryCommandMenus.h:52,61`), the `ctest` harness exists (`tests/src/gui/LibraryMenusTest.cpp`
builds the same menu), and the helper `lmms::test::menuAction` exists (`tests/src/gui/MenuTestSupport.h:38`).

## Regression test

`tests/src/gui/DocumentTypeMenuLabelsTest.cpp` (new, registered in `tests/CMakeLists.txt:1439-1442` and
`tests/CMakeLists.txt:4532`, `tests/fork-sources.txt`, `tests/all-sources.txt`). Its own executable because
`tests/src/gui/LibraryMenusTest.cpp` is already at 766 code lines and the file-length ratchet has no tolerance
(`tests/CMakeLists.txt:1446` records the same reason for `BrowserTempoKeyGuiTest`). Two cases:

- `theTypesAreNamedAsTheInterfaceNamesThem` - builds the real Project Tools menu, takes the Document Type submenu,
  and for every type compares the shown text with `documentTypeLabel(type)`, requires it is NOT the identifier, and
  requires the entry still declares `project.settings`; then pins the three names as `Production`, `Mastering`,
  `Live`.
- `anEntryAppliesTheTypeItsNameStandsFor` - finds the `Live` and `Production` items by the names the interface shows,
  triggers `Live`, requires `ProjectInfo::instance().documentType() == "live"`, the chosen item ticked and the
  replaced one unticked, then restores `production` through `project.settings`.

`tests/src/gui/LibraryMenusTest.cpp` (`:284-293`) was updated with the fix, not weakened: it looked actions up by the
raw identifier, which is exactly the behaviour under repair; it now looks them up by `documentTypeLabel(other)` and
compares the ticked text with `documentTypeLabel(...)`. Line-for-line the same size (no ratchet movement), and the
same assertions (one item ticked, it is the current type, choosing another moves the tick, re-choosing keeps it).

## Commands and exit codes (all logs in the run's log folder)

| # | Command | EXIT |
| --- | --- | --- |
| 1 | `cd build && make cmake_check_build_system > logs/configure-1.log 2>&1; echo EXIT=$?` (a named-target `cmake --build` with Makefiles skips the configure check; the first attempt, `logs/build-1-red.log`, said `No rule to make target 'DocumentTypeMenuLabelsTest'`) | 0 |
| 2 | `cmake --build build --target DocumentTypeMenuLabelsTest -j4 > logs/build-6-red-final.log 2>&1; echo EXIT=$?` (unchanged product code) | 0 |
| 3 | `cd build/tests && ctest -R '^DocumentTypeMenuLabelsTest$' --output-on-failure > logs/test-4-red-final.log 2>&1; echo EXIT=$?` | **8** |
| 4 | `git diff -- src/gui/LibraryCommandMenus.cpp > logs/fix.patch; echo $?` | 0 |
| 5 | `git apply -R logs/fix.patch; echo $?` | 0 |
| 6 | `cd build/tests && ctest -R '^DocumentTypeMenuLabelsTest$' --output-on-failure > logs/test-4-red-final.log 2>&1; echo EXIT=$?` (after 2+5) | **8** |
| 7 | `git apply logs/fix.patch; echo $?` | 0 |
| 8 | `cmake --build build --target DocumentTypeMenuLabelsTest LibraryMenusTest zene -j4 > logs/build-7-green-final.log 2>&1; echo EXIT=$?` | 0 |
| 9 | `cd build/tests && DOCUMENT_TYPE_MENU_PNG=<logs>/shots/document-type-submenu.png ctest -R 'DocumentTypeMenuLabelsTest\|LibraryMenusTest' --output-on-failure > logs/test-5-green-final.log 2>&1; echo EXIT=$?` | 0 (2/2 passed) |
| 10 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1; echo EXIT=$?` | 0 |
| 11 | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene <logs>/shots/shell > logs/gui-harness-1.log 2>&1; echo EXIT=$?` | 0 |

The RED failure, quoted from `logs/test-4-red-final.log`:

```
FAIL!  : DocumentTypeMenuLabelsTest::theTypesAreNamedAsTheInterfaceNamesThem() Compared values are not the same
   Actual   (shown)                                              : "production"
   Expected (LibraryCommandMenus::documentTypeLabel(every.at(i))): "Production"
FAIL!  : DocumentTypeMenuLabelsTest::anEntryAppliesTheTypeItsNameStandsFor() 'live != nullptr' returned FALSE.
          (the Live entry must be reachable by the name the interface shows)
Totals: 2 passed, 2 failed, 0 skipped, 0 blacklisted, 5147ms
```

The GREEN run, from `logs/test-5-green-final.log`: `1/2 Test #505: LibraryMenusTest ... Passed`,
`2/2 Test #506: DocumentTypeMenuLabelsTest ... Passed`, `100% tests passed out of 2`, `EXIT=0`.

An earlier cycle with the same product change but before the capture seam was added to the test produced the same
codes (`logs/test-1-red.log` EXIT=8, `logs/test-2-green.log` EXIT=0, `logs/test-3-reverted.log` EXIT=8, restore
`logs/build-5-reapplied.log` EXIT=0); steps 2-9 above are the final cycle on the committed test file.

Gates (`logs/gates-2.log`, exit 0): `fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS,
check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item in your files),
file-length PASS (no new item in your files)`, `RESULT: PASS`. The earlier run `logs/gates-1.log` was exit 1 with
`fork-sources`/`all-sources-reproduce` failing because the new test file was still untracked while both gates
re-derive their lists with `git ls-files`; staging the file (`git add` on the six paths) made both PASS. No gate,
limit or baseline was edited.

## GUI proof

- The driven interaction: the real `LibraryCommandMenus::populateProject` menu, its `Document Type` submenu popped up
  and grabbed by the product's own `QMenu` (`DOCUMENT_TYPE_MENU_PNG` seam in the new test, the
  `EffectHostingMenuTest` convention). `window.screenshot` cannot render a menu popup - it grabs `mainWindow()` or
  `QApplication::activeWindow()` (`src/gui/ControlCommandsShell.cpp:405-427`), and a `QMenu` is neither - so the
  submenu itself is captured from the widget the fix changes.
- `logs/shots/document-type-submenu.png`, 3803 bytes, 142x104, rendered by the green run above,
  sha256 `acaea141e3c8453c8b8ba5e93d3f6fd421a52c49650e97cdbe9e7c75859b390a`. Opened and read: three rows -
  `Production` (ticked), `Mastering`, `Live` - in the app's theme, which is the state the finding describes with the
  identifiers replaced.
- The GUI harness run (row 11) drives the real binary over its control socket and prints
  `PASS: shell control-surface driver (every check held)`; its `window.screenshot` PNGs of the three views are in
  `logs/shots/shell/` (`shell-arrange.png`, `shell-mix.png`, `shell-edit.png`) - they show the shell, not the
  submenu, which is why the submenu PNG above is the artifact the manifest names.

## Siblings and callers checked

- `documentTypeMenu()` is the only producer of this submenu: the only product code that walks
  `ProjectInfo::documentTypes()` is `src/gui/LibraryCommandMenus.cpp:107` (fixed), `:148` (New Document, already
  labelled) and `:317/:323` (title tagging, already labelled).
- `documentTypeLabel()` itself is unchanged, so every existing caller keeps its behaviour
  (`taggedTitle`, `newDocumentMenu`, and `LibraryMenusTest::theTitleNamesANonDefaultDocumentType` still passes).
- The dispatch side is untouched: the item still runs `project.settings` with the raw identifier
  (`:113-115`), and `project.settings` still validates `document_type` against `ProjectInfo::documentTypes()`
  (`src/core/ControlCommandsProjectInfo.cpp:212`), so a project saved before this fix loads and behaves as before.
- No control command was added or changed; `ControlCommandsSnapshot` is untouched.

## Realtime / undo / commands

- Nothing added on the audio thread: the change is one string expression evaluated while a menu is built on the GUI
  thread; no engine, mixer, play-handle, render or `processImpl`/`playImpl` code is in the diff, and the new test
  starts the Dummy device only through the existing `guitest::startGui` harness.
- Undo: unchanged - the item's command is the same `project.settings` with the same arguments, so one choice is still
  one undo step; no undo machinery was touched.
- No control command added (the ControlCommandsSnapshot canary is not moved).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Step 5 reverse-applied
  `logs/fix.patch` to `src/gui/LibraryCommandMenus.cpp`, step 6 rebuilt and ran: `EXIT=8` with the two failures quoted
  above (`logs/test-4-red-final.log`). Step 7 re-applied the patch, step 8 rebuilt, step 9 ran: `EXIT=0`, 2/2 passed
  (`logs/test-5-green-final.log`). `git diff` after step 7 shows the fixed line at `src/gui/LibraryCommandMenus.cpp:109`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The test builds the menu synchronously in
  `initTestCase`'s harness (real `GuiApplication` over a `QTemporaryDir`, Dummy audio device) and asserts on the
  built `QAction` texts and on `ProjectInfo::instance().documentType()` after `trigger()`. No timer, no `qWait`, no
  thread, no injected clock is used - there is nothing time-dependent to inject. The only event-loop call is
  `QCoreApplication::processEvents()` inside the env-gated `dumpSubmenu()` seam, which runs only when
  `DOCUMENT_TYPE_MENU_PNG` is set (the graded runs set it only for the screenshot run; the RED run did not).
- **The fix is at the cause and complete: every caller and sibling was checked.** `src/gui/LibraryCommandMenus.cpp:109`
  is the only place that turned a type into an action text; the only other users of `documentTypes()` are listed above
  and already call `documentTypeLabel()`. The header contract (`include/LibraryCommandMenus.h:60-61`) names the label
  as the interface's own; the dispatch path (`:113-115`) and the validator
  (`src/core/ControlCommandsProjectInfo.cpp:212`) are untouched, so the identifiers keep working everywhere they are
  still the correct input.
- **No collateral damage.** No serialized field, saved-file writer or reader changed: the diff is one string expression
  in a menu builder (plus tests and registration). Old projects load exactly as before - proven by
  `LibraryMenusTest::loadingDefaultProductionRestoresArrangeView` and `aSettingsCommandSwitchesToItsDocumentView`, both
  unchanged and both passing in the same run (step 9, exit 0). No limit or check was added, so nothing can reject a
  caller that legitimately exceeds one.
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so the not-real evidence item does not apply; the pre-fix
  line and the failing run are quoted above anyway.

## Other findings

- `window.screenshot` cannot render a `QMenu` popup (`src/gui/ControlCommandsShell.cpp:405-427` grabs the main window
  or the active window); a `window: "popup"` variant would let any driver photograph a submenu. Not fixed here.
- The all-scope file-length gate is red at this base for `tests/src/gui/LibraryMenusTest.cpp` (766 code lines, over the
  500 limit). That predates this cluster; this change keeps the file line-neutral and records the reason it needs a
  companion executable (`tests/CMakeLists.txt:1441`).
