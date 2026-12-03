FIXED

# cluster gui-1202-session-manual-quick-start-section-with--4a2f1a27cf19 — the Quick start's first-beat tour was plain text, not a link

## Verdict: REAL, fixed at the cause

Before the change, `data/manual/index.html:60` read (the removed line is in `fix.patch`):

    <li>Take the tour: Help &gt; Tours &gt; Your first beat (<code>app.tour</code>, tour <code>first-beat</code>).</li>

There is no `<a>` element in it, so the manual renders the first-beat tour as bare words: nothing to click, which is
what the sweep saw ("the first-beat tour was plain text rather than a link"). The intended contract is written down in
`docs/050-features/Q050-323.md:6-7`: each task guide "names current controls and menu paths, links its area reference,
lists the registry commands an agent uses, and **links the installed tour where one exists (`first-beat`, `recording`,
`mixing`)**". Only the reference half of that was true of the tours.

The existing test did not catch it because it only asked whether the tour *name* appears in the file, which plain text
satisfies: `tests/src/gui/HelpAccessTest.cpp:265-267` (`QVERIFY(html.contains(QStringLiteral("first-beat")))` and the
same for `recording` and `mixing`), inside `theQuickStartIsSearchableAndReachesEveryArea`.

The renderer was also unable to open a tour: the manual tab loaded the manual into a `QTextBrowser` with
`setOpenExternalLinks(true)` and no `anchorClicked` connection (`src/gui/HelpCenter.cpp:124-126` before the change), so
a `tour:` scheme would have been handed to `QDesktopServices::openUrl` — no tour would start. So the fix is two parts:
the manual says `tour:<name>`, and the help centre follows that scheme by starting the tour.

## Fix

| File | Change |
| --- | --- |
| `data/manual/index.html:60` | `<li>Take the tour: <a href="tour:first-beat">Your first beat</a> (Help &gt; Tours, or <code>app.tour</code>, tour <code>first-beat</code>).</li>` — the same menu path, command id and tour id stay in the sentence, so the manual still names all three. |
| `data/manual/index.html:93` | the recording guide's sibling mention becomes `<a href="tour:recording">Recording</a>`. |
| `data/manual/index.html:101` | the mixing guide's sibling mention becomes `<a href="tour:mixing">Mixing</a>`. |
| `src/gui/HelpCenter.cpp:125-126` | the manual browser follows its own links (`setOpenLinks(false)` + `anchorClicked` → `followManualLink`) instead of opening every non-file scheme outside. |
| `src/gui/HelpCenter.cpp:217-240` | `HelpCenter::followManualLink`: `tour:<name>` starts that tour over the main window (`GuidedTour::start`) and hides the help window the tour would otherwise sit behind; `topic:<anchor>` keeps the existing `follow`; a link inside the manual (`#section`, or another page of it) stays in the manual; anything else (`https:`) opens with `QDesktopServices::openUrl`, exactly as `setOpenExternalLinks(true)` did. A tour that cannot start is logged and changes nothing. |
| `include/HelpCenter.h:83-85` | the declaration, documented, next to `follow`. |

The three guides are changed together on purpose: they are the three installed tours the same contract sentence names,
and Q050-323's own test lists all three (`tests/src/gui/HelpAccessTest.cpp:265-267`). Linking only the first would
leave the sibling defect in place.

No command was added or changed, no undo step is involved, and no project, save or preset data is read or written: the
change is one data file and GUI-thread help code (`app.tour` stays `not_mutating`,
`src/core/ControlReversibilityTableDevices.cpp:150`).

## Caller and sibling check

| What | Where | Why it stays consistent |
| --- | --- | --- |
| The only renderer of the manual | `src/gui/HelpCenter.cpp:125-126`, `:217-240` | one handler for every manual link: tour, section, external page |
| The command the Tours menu runs | `src/gui/HelpCenter.cpp:511-517` (`installHelpEntries`), `app.tour` in `src/gui/ControlCommandsHelp.cpp:91-97` | the manual link starts the same `GuidedTour` over the same window; a name that is not a usable tour is refused by `GuidedTour::start` (`src/gui/HelpCenter.cpp:343-356`), which rejects a directory part (`isTourName`) — a `tour:` link cannot reach outside `data/tours` |
| The other links in the manual | `data/manual/index.html` has 22 `#section` anchors and 4 `https://` links | `#section` → `scrollToAnchor` (now tested), `https://` → `QDesktopServices::openUrl` as before. No relative document link exists in the manual |
| The other browsers in the window | `m_reference` (`src/gui/HelpCenter.cpp:142-143`), the context label (`:122`) | untouched: `follow` still serves `topic:` links, and the reference still opens the manual at its section |
| The manual's other tour sentences | `data/manual/index.html:1121` ("Help &gt; Tours walks through the window") | a general pointer, not a named tour: left as text |
| Every `tour:` link is alive | the regression test's second loop | each `tour:` anchor must name a tour `GuidedTour::tours()` lists, so the manual cannot link a tour that is not installed |

## Regression test

`tests/src/gui/HelpAccessTest.cpp:281` `theQuickStartToursAreLinksThatStartTheirTour`, with helpers `anchorsOf`
(`:675`), `everyQuickStartTourIsLinked` (`:691`), `manualBrowser` (`:718`), `linkPoint` (`:729`),
`anInternalLinkStillMovesTheManual` (`:744`) and `capture` (`:756`). It uses the real `GuiApplication` this file
already starts (`guitest::startGui`) and the real Help window (`HelpCenter::showHelp`).

Test matrix:

- Normal path: the manual, parsed with `QTextDocument::setHtml` (the engine the help centre's `QTextBrowser` uses),
  carries an anchor `tour:first-beat`, `tour:recording` and `tour:mixing`, each naming a tour `GuidedTour::tours()`
  lists; a click on "Your first beat" in the manual tab starts the tour (`findChild<GuidedTour*>("guidedTour")` is
  visible at step 0) and the help window is no longer visible.
- Failure path: an anchor missing, or naming a tour that is not installed → `everyQuickStartTourIsLinked()` false.
  That is the assertion that failed before the fix and with `fix.patch` reverse-applied (logs below).
- Exhaustion / reconfiguration: not applicable. The manual is a static file read once; no limit, buffer, pool or
  configuration path exists in this change. The one "reconfiguration" case is the tour name check above (a link to a
  tour that is not installed, e.g. after a user removes `data/tours/recording.json`).
- Collateral path: a section link (`#access`) still moves the manual (`anInternalLinkStillMovesTheManual`), because the
  manual browser no longer navigates by itself.
- Audio thread: nothing here runs on it. The change is a Qt widget handler on the GUI thread plus shipped HTML.
- Platforms: Qt-only API that exists in Qt 5 and Qt 6 (`QTextBrowser::anchorClicked`, `QDesktopServices::openUrl`,
  `QUrl::fragment`); the test target is already registered with `QT_QPA_PLATFORM=offscreen`
  (`tests/CMakeLists.txt:4546`). No platform-specific call was added. The hosted Qt 5 / MSVC build of this branch was
  not run here.

Determinism: no wall-clock timing, no sleeps, no threads and no races. The test reads a fixed file through the existing
`ConfigManager::inst()->dataDir()` seam, and the click point is computed from the document layout
(`QTextCursor` + `QTextEdit::cursorRect`) rather than from a hard-coded pixel.

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-manual-quick-start-section-with--4a2f1a27cf19.r1/logs`.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| RED build (test added, product untouched) | `cmake --build build --target HelpAccessTest -j4` | `build-1.log` | 0 |
| RED run | `cd build/tests && ctest -R HelpAccessTest --output-on-failure` | `test-1-red.log` | 8 (`FAIL! ... theQuickStartToursAreLinksThatStartTheirTour ... 'everyQuickStartTourIsLinked()' returned FALSE`, "the quick start does not link tour:first-beat") |
| GREEN build | `cmake --build build --target HelpAccessTest -j4` | `build-2.log` | 0 (rebuilt `src/gui/HelpCenter.cpp` too) |
| GREEN run | `cd build/tests && QWEN_CAPTURE_DIR=<logs>/capture ctest -R HelpAccessTest --output-on-failure` | `test-2-green.log` | 0 (1/1) |
| The test alone, verbose, with the captures | `cd build/tests && QWEN_CAPTURE_DIR=<logs>/capture ./HelpAccessTest theQuickStartToursAreLinksThatStartTheirTour -v1` | `test-3-single.log` | 0 (`PASS`, and "captured ... with window.screenshot" twice) |
| Family build | `cmake --build build --target zene OnlineHelpNoticeTest ShortcutsPageTest RevisionsDocsTest SampleEditorDocsTest -j4` | `build-3-family.log` | 0 |
| Family run | `cd build/tests && ctest -R "HelpAccessTest\|OnlineHelpNoticeTest\|MidiInputSupportDoc\|ShortcutsPageTest\|RevisionsDocsTest\|SampleEditorDocsTest" --output-on-failure` | `test-4-family.log` | 0 (6/6: SampleEditorDocsTest, RevisionsDocsTest, ShortcutsPageTest, HelpAccessTest, OnlineHelpNoticeTest, MidiInputSupportDoc) |
| 4b patch | `git diff -- src/gui/HelpCenter.cpp include/HelpCenter.h data/manual/index.html > <logs>/fix.patch` | `fix.patch` (99 lines) | 0 |
| 4b revert | `git apply -R <logs>/fix.patch` | — | 0 |
| 4b rebuild | `cmake --build build --target HelpAccessTest -j4` | `build-7-red-proof.log` | 0 |
| 4b test | `cd build/tests && ctest -R HelpAccessTest --output-on-failure` | `test-8-red-proof.log` | 8 (same assertion fails without the product change) |
| 4b reapply | `git apply <logs>/fix.patch` | — | 0 |
| 4b rebuild | `cmake --build build --target HelpAccessTest zene -j4` | `build-8-green-proof.log` | 0 |
| 4b test | `cd build/tests && QWEN_CAPTURE_DIR=<logs>/capture ctest -R HelpAccessTest --output-on-failure` | `test-9-green-proof.log` | 0 (1/1) |
| Family run in the final state | same `ctest -R` family as above | `test-10-family.log` | 0 (6/6) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-2.log` | 0 (`RESULT: PASS`, every row PASS; `complexity` and `file-length`: "no new item in your files") |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1202-session-manual-quick-start-section-with--4a2f1a27cf19` | `submit-check-2.log` | see `## Self-check` |

Earlier runs of the same steps, superseded when the test grew its internal-link guard: `build-4-red-proof.log`,
`test-5-red-proof.log` (EXIT=8), `build-5-green-proof.log`, `test-6-green-proof.log` (EXIT=0), `build-6.log` (EXIT=0),
`test-7.log` (EXIT=0). `test-7-refused-wrong-directory.log` (EXIT=97) is a ctest run I started from the worktree root;
the guard refused it and I re-ran it from `build/tests` — it is kept as the record of that mistake, not as a result.

## Captures (the GUI harness rule for a `src/gui` change)

The changed entry point is the manual tab of the Help window, driven by a real mouse click on the link itself (not a
command). Both PNGs are written by the product's own `window.screenshot` command from the test
(`test-3-single.log`: "captured ... with window.screenshot"):

| Capture | What it shows | sha256 |
| --- | --- | --- |
| `<logs>/capture/manual-quickstart-tour-link.png` | the Manual tab at Quick start: step 4 of "Make a first beat", "Your first beat" drawn as a link | `46b5772b352a1d01bfbcdac0a5f5c6532fb4fcbf18740f28f4599040c454f028` |
| `<logs>/capture/manual-tour-started.png` | after the click: the main window with the first-beat tour's step 1/6 ("The browser") over the highlighted Browser panel, the help window gone | `0cd7b49b320438ec20b1fc997776b9a554c7d0e194cd6b57f6ff43d70e04355f` |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted with
  `git apply -R <logs>/fix.patch` (EXIT=0), rebuilt (`build-7-red-proof.log`, EXIT=0), ran (`test-8-red-proof.log`,
  EXIT=8, `FAIL! ... 'everyQuickStartTourIsLinked()' returned FALSE`, `Loc: [../../tests/src/gui/HelpAccessTest.cpp(283)]`);
  reapplied with `git apply <logs>/fix.patch` (EXIT=0), rebuilt (`build-8-green-proof.log`, EXIT=0), ran
  (`test-9-green-proof.log`, EXIT=0). The first RED run, before any product change, is `test-1-red.log` (EXIT=8).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It reads a fixed file through the existing
  `ConfigManager::inst()->dataDir()` seam, parses it synchronously with `QTextDocument::setHtml`, clicks the anchor at
  the point the document layout gives for it (`QTextEdit::cursorRect` of a `QTextCursor` on the anchor's text), and
  asserts synchronous GUI state (`GuidedTour::isVisible()`, `step()`, `HelpCenter::isVisible()`, the manual's own
  scrollbar). There is no `QTest::qWait`, no timer, no thread and no injected clock: the only event-loop work is
  `QCoreApplication::processEvents()` after activating a window, which the other tests in this file already do.
- **The fix is at the cause and complete: every caller and sibling checked.** The cause was two-fold and both halves
  are fixed: the manual carried no anchor (`data/manual/index.html:60`, now `:60`, `:93`, `:101` for the three
  installed tours Q050-323 names), and the manual browser could not act on one (`src/gui/HelpCenter.cpp:125-126`,
  `:217-240`). The Tours menu still runs `app.tour` (`src/gui/HelpCenter.cpp:511-517`), `app.tour`'s own handler is
  unchanged (`src/gui/ControlCommandsHelp.cpp:91-97`), and both routes go through `GuidedTour::start`, which rejects a
  name with a directory part, so a `tour:` link cannot escape `data/tours`. The table under "Caller and sibling check"
  lists the rest; the sibling links inside the manual (`#section`, `https:`) are covered by the new internal-link
  assertion and by the unchanged external path.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not
  hit other callers that legitimately exceed it.** Nothing in this change touches project, save, preset or tour files:
  it is one shipped HTML file plus GUI-thread help code. No limit or check was added (the tour name check existed
  already). The manual's other 26 links keep their behaviour, and the family run (`test-10-family.log`, 6/6) covers
  the tests that read the manual or the help window. Unverified here: a full `ctest` run of the whole suite, and the
  hosted Qt 5 / MSVC build.
- **ALREADY-FIXED or FALSE-POSITIVE evidence.** Not applicable: the verdict is REAL, and the quote of the old
  `data/manual/index.html:60` line above (kept verbatim in `fix.patch`) is the code that shows the defect.
- **The completion check has no FAIL.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
  gui-1202-session-manual-quick-start-section-with--4a2f1a27cf19` → `submit-check-2.log`, EXIT=0,
  `RESULT: PASS - submit` (commits on the branch, working tree clean, report present, tests changed, gates PASS). Every
  ASK item it lists is one of the bullets above.

## Other findings

- `src/gui/HelpCenter.cpp` still renders the reference tab's and the context panel's links through `follow`, which
  ignores anything that is not `topic:`. That is pre-existing and unrelated; the manual now has its own handler.
- `tests/src/gui/HelpAccessTest.cpp` grew helper functions of its own (test-only); no product helper was added.
