FALSE-POSITIVE

Cluster new-p21-215: "title tagging is never reinstalled for a recreated main window"
(`src/gui/LibraryCommandMenus.cpp`, `ensureTitleTagging`; the finding quotes line 332, the function is at
350-359 on this branch).

## What the finding claims

`ensureTitleTagging()` keeps `static bool connected` (`src/gui/LibraryCommandMenus.cpp:352`), so after the
first main window is destroyed it never connects `windowTitleChanged` for a later main window
(`:353-357`), and a document-type title tag is not applied or updated for that window.

The code is where the finding says it is, and the flag does latch for the life of the process. What the
finding describes needs a state this program cannot reach: a second `MainWindow`, published through
`getGUI()->mainWindow()` so that `ensureTitleTagging()` can see it. No later window exists.

## Evidence

1. **One main window is ever constructed.** `src/gui/GuiApplication.cpp:221` (`m_mainWindow = new MainWindow;`)
   is the only construction: the fff code search for `new MainWindow` returns exactly one product hit, that
   line. Every other mention in the tree is documentation.
2. **A later window could not be published even if one were built.** `include/GuiApplication.h:66` is
   `MainWindow* mainWindow() { return m_mainWindow; }`, over the private member declared at `:91`.
   `m_mainWindow` is assigned in the `GuiApplication` constructor only - `src/gui/GuiApplication.cpp:104`
   (nullptr, before it exists) and `:221` (the window) - and cleared when it is destroyed (`:288-290`,
   `childDestroyed`). There is no setter in the header, so `getGUI()->mainWindow()` can never return a
   *different*, later window.
3. **The window's own destruction ends the engine it needs.** `MainWindow::~MainWindow()`
   (`src/gui/MainWindow.cpp:293-311`) deletes the automation editor, note editor, piano roll and song editor
   and then calls `Engine::destroy()` (`:310`). A hypothetical second `MainWindow` would be built over a
   destroyed song and mixer, which nothing in the product re-creates.
4. **The only reader of the window is that accessor.** `src/gui/LibraryCommandMenus.cpp:353` reads
   `getGUI()->mainWindow()`; `ensureTitleTagging()` has two callers, `documentChanged()` (`:364`) and the
   0 ms timer queued by `install()` (`:381`), and both go through the same accessor. The only
   `windowTitleChanged` subscription in the tree is `:357`, so no sibling connection depends on the flag
   (fff search: one hit).
5. **The one-shot wiring the finding wants to survive is itself once-guarded, so the finding's own remedy
   would not produce the behaviour it asks for.** `install()` (`:370-382`) keeps `static bool installed`
   (`:372`) and returns at `:374`; its only caller is `src/gui/shell/ShellChrome.cpp:258`, in the
   `ShellHeader` constructor, which `MainWindow.cpp:197` reaches once per window (the `Shell` is created
   there, and `src/gui/shell/Shell.cpp:118` builds the header). With a hypothetical second window,
   `install()` would return before `:379`/`:381`: the change hook would not be re-armed and no tagging would
   be queued. Keying `connected` on the window instance - the fix the finding proposes - would still leave
   that window untagged until some unrelated `ProjectInfo` change happened to reach the surviving static
   hook. The premise, not the flag, is what is missing.
6. **The documented contract is once-per-process start-up wiring.** `include/LibraryCommandMenus.h:64-66`:
   "Start-up wiring, once: a loaded project opens in its document type's view, a new document of a type
   (`project.new_document`) too; the window title shows the type; the reference panel follows the
   reference."
7. **For the one window there is, the tagging works, and that is all the code can be asked to do.**
   `install()` arms the hook (`:379`) and queues the tagging (`:381`); `ensureTitleTagging()` connects
   `windowTitleChanged` and tags the title at once (`:357-358`); every later title write - including
   `resetWindowTitle()` from `documentChanged()` (`:365`) and from `MainWindow`'s own project-name slots -
   is re-tagged by that connection.

No product file is changed. The described behaviour is not a defect: it cannot be reached, and the code
that the finding calls stale is the code that keeps the single window's title tagged.

## Why there is no regression test

A test for the described behaviour would have to put a second `MainWindow` behind
`getGUI()->mainWindow()`, and no code path does that (evidence 1 and 2). A test that manufactured the state
by other means - a fake window, or a test-only way to publish one - would pass with or without any change
to `ensureTitleTagging()`, which the definition of done calls "a wrong test". There is nothing to make red.
What was run instead is the existing test family that covers this file, green on the unfixed code
(`ctest -R LibraryMenusTest`, EXIT=0 below), which is also the check that the reachable document-type and
project-loading paths are unaffected.

## Commands and exit codes

Code search used the fff tools (shell `grep`/`rg`/`find` are disabled in this session): `new MainWindow`
(one product hit, `src/gui/GuiApplication.cpp:221`), `windowTitleChanged` (one hit,
`src/gui/LibraryCommandMenus.cpp:357`), `LibraryCommandMenus::install` (one hit,
`src/gui/shell/ShellChrome.cpp:258`), `setChangeHook` (the two hooks at `:379-380` and the clips one).

Run from the worktree; every log is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-215.r1/logs`.

| What | Command | EXIT |
| --- | --- | --- |
| The function the finding names | `cat -n src/gui/LibraryCommandMenus.cpp \| sed -n '330,384p'` | 0 |
| The documented contract | `cat -n include/LibraryCommandMenus.h \| sed -n '64,71p'` | 0 |
| The window's owner | `cat -n src/gui/GuiApplication.cpp \| sed -n '218,224p;284,292p'` | 0 |
| The accessor and the member | `cat -n include/GuiApplication.h \| sed -n '58,66p'` | 0 |
| The only `install()` call | `cat -n src/gui/shell/ShellChrome.cpp \| sed -n '256,259p'` | 0 |
| One `Shell` per window, and the teardown | `cat -n src/gui/MainWindow.cpp \| sed -n '193,199p;293,311p'` | 0 |
| Build the area's test target | `cmake --build build --target LibraryMenusTest -j4 > logs/build-1.log 2>&1` | 0 (`BUILD_EXIT=0`) |
| Run it (from `build/tests`) | `ctest -R LibraryMenusTest --output-on-failure > logs/test-1.log 2>&1` | 0 (`CTEST_EXIT=0`, "100% tests passed out of 1") |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 (`RESULT: PASS`, 8 gates PASS) |
| Gates, after the report commit | same command `> logs/gates-2.log 2>&1` | 0 (`RESULT: PASS`, "1 changed files") |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-215 > logs/submit-check-1.log 2>&1` | 0 (`RESULT: PASS - submit`, all five checks PASS) |

The gate run logged in `gates-1.log` was made before this report was committed, so it reports "0 changed
files"; `gates-2.log` is the same command after the commit. `submit-check-1.log` is the completion check on
that commit; the run made after this text was committed is `logs/submit-check-2.log`.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Not applicable, and
   not skipped silently: no product change was made and none is possible for this state, because a second
   `MainWindow` can never be returned by `getGUI()->mainWindow()` (evidence 1-2). A test that faked the
   state would pass before and after, which the definition of done rejects as a wrong test. The existing
   family that covers the file was run on the unmodified code: `ctest -R LibraryMenusTest`, EXIT=0
   (`logs/test-1.log`).
2. **The test is deterministic.** No test was added, so there is no timing, sleep or race to name. The one
   test run above is a plain `ctest` invocation of an existing Qt test, not a timing measurement.
3. **The fix is at the cause and complete; every caller and sibling checked.** No fix. The callers of
   `ensureTitleTagging()` are `documentChanged()` (`LibraryCommandMenus.cpp:361-366`) and the 0 ms timer
   (`:381`); both act on the single window published at `GuiApplication.cpp:221`. The only subscription to
   `windowTitleChanged` in the tree is `:357`, so there is no sibling connection to keep consistent. The
   sibling static, `install()`'s `installed` (`:372`), has the same reachability answer and is recorded under
   "Other findings" instead of being changed.
4. **No collateral damage.** No file outside `docs/` changed on this branch, so old projects and saved data
   load exactly as before; `LibraryMenusTest`, which saves and reloads projects and drives
   `project.settings`/`document_type`, passes (EXIT=0). No limit or check was added.
5. **The verdict cites the code or the intended contract.** `src/gui/GuiApplication.cpp:221` and
   `:288-290`, `include/GuiApplication.h:66`, `src/gui/MainWindow.cpp:310`,
   `src/gui/LibraryCommandMenus.cpp:352-353`, `:370-382`, `src/gui/shell/ShellChrome.cpp:258`, and the
   contract in `include/LibraryCommandMenus.h:64-66`.

## Other findings

- `install()`'s `static bool installed` (`src/gui/LibraryCommandMenus.cpp:372`) has the same shape as the
  flag this finding is about, with a wider consequence: it holds the `Song::projectLoaded` connection
  (`:376`) and both `setChangeHook` calls (`:379-380`). If a process ever ran two engines (test binaries do
  call `Engine::destroy()`), the second song's `projectLoaded` would be unwired. Unreachable in the product
  for the same reason as this finding, so it is reported, not changed.
- `docs/PLUGIN-SCAN-CACHE.md:26` still cites `src/gui/GuiApplication.cpp:158` for
  `m_mainWindow = new MainWindow;`; on this branch the line is `:221`. Documentation drift only.
