FIXED

# cluster gui-1202-session-manual-access-topic-links-the-ac-4a2f1a27cf19 - the Access topic now calls the route "accessibility feedback" and links it

## Verdict: REAL, fixed at the cause

The control is "Manual Access topic links the accessibility feedback form". Its expected end state is the link to the
accessibility report form in the Access topic, and the driver failed with "searching for accessibility feedback
returned Not in the manual". Before the fix, `data/manual/index.html:1129` read:

    <p><b>Reporting an accessibility blocker.</b> If a workflow is blocked or unclear with a screen reader, magnifier or
    other assistive technology, use the <a href="https://github.com/KRUZZZZY/zene-studio/issues/new?template=accessibility-report.yml">accessibility blocker form</a>.
    It asks for the affected workflow, ...

What was already right, and what was wrong:

- The anchor destination was already the accessibility report form (`accessibility-report.yml`), and the paragraph
  above it (`data/manual/index.html:1128`) already names NVDA, VoiceOver and Orca. The sweep's "the section showed no
  accessibility report link" is not what the page showed; the link was there.
- The defect is the name the manual gives the route. `README.md:260` calls the same route **Accessibility feedback**
  and `README.md:263` says "The same route is in Help > Manual > Access", and the feature record that added the route
  is titled "Accessibility feedback route" (`docs/050-features/Q050-324.md:1`). The manual never used those words: the
  help centre's Find searches the rendered text only (`src/gui/HelpCenter.cpp:173-191`), so "accessibility feedback"
  found nothing. That is exactly the observed "Not in the manual", and the red run below reproduces it -
  `findInManual("accessibility feedback")` returned false.

## Fix

One line, `data/manual/index.html:1129`: the link text is now "accessibility feedback form", and the issue template's
own name stays in the sentence, so nothing is lost and the existing assertion on it keeps holding:

    ... use the <a href="https://github.com/KRUZZZZY/zene-studio/issues/new?template=accessibility-report.yml">accessibility feedback form</a>
    (also named the accessibility blocker form). It asks for the affected workflow, ...

The phrase "accessibility blocker form" that `HelpAccessTest::theAccessibilityFeedbackRouteIsTheSameEverywhere`
(`tests/src/gui/HelpAccessTest.cpp:224`) requires is kept verbatim, so that test was neither edited nor weakened.

## Caller and sibling check

| What | Where | Why it stays consistent |
| --- | --- | --- |
| The manual's renderer and Find | `src/gui/HelpCenter.cpp:124-126` (`setOpenExternalLinks(true)`, `setSource`), `:165` (find field's Enter -> `findInManual`), `:173-191` (search over the rendered document) | The new words are rendered anchor text in the same paragraph, so Find matches them and the anchor still opens the report form |
| Q050-324's route test (same file) | `tests/src/gui/HelpAccessTest.cpp:199-226` | It compares the exact URL in README, CONTRIBUTING and the manual and requires the text "accessibility blocker form"; that phrase is kept, and the test passed (`test-2-green.log`, `test-7-family.log`) |
| The other two places that name the route | `README.md:260-263`, `CONTRIBUTING.md:17-18`, and the form itself `.github/ISSUE_TEMPLATE/accessibility-report.yml:1` ("name: Accessibility blocker") | Unchanged: same URL, same form. That shared destination is the contract Q050-324 fixed |
| Other tests that read the manual | `RevisionsDocsTest`, `SampleEditorDocsTest`, `ShortcutsPageTest`, `MidiInputSupportDoc` | Built and run with `HelpAccessTest`: 5/5 passed (`test-7-family.log`) |
| Commands, undo, save data, audio path | - | Nothing in them is touched: the change is a string in a shipped data file. No control command was added and no undo step exists in this path |

## Regression test

`tests/src/gui/HelpAccessTest.cpp:232` `theAccessTopicLinksTheAccessibilityFeedbackForm`:

- opens the Access topic through `HelpCenter::showHelp("access", false)` - the Help > Manual window - and requires
  `findInManual("accessibility feedback")`, the same call the find field's Enter runs (`src/gui/HelpCenter.cpp:165`);
- parses the shipped manual with `QTextDocument` (the rich-text engine the help centre's `QTextBrowser` uses), finds
  the "Reporting an accessibility blocker" block and requires the fragment that holds "accessibility feedback" to be
  an anchor whose `anchorHref()` is the accessibility report form, so the words cannot drift away from the link.

Test matrix:

- Normal path: the Access paragraph holds the phrase, the phrase is an anchor, and the anchor is the report form.
- Failure path: without the fix, `findInManual` returns false and no anchor holds the phrase
  (`test-1-red.log`, `test-4-red-proof.log`).
- Exhaustion and reconfiguration: not applicable - a static HTML file read synchronously; there is no limit, buffer,
  retry or configuration input in the change.
- Audio thread: nothing added on any realtime path (data file plus a Qt test only).
- Platforms: data-only change and a Qt test already registered under `QT_QPA_PLATFORM=offscreen`; the API used
  (`QTextDocument`, `QTextBlock`, `QTextFragment`, `charFormat().anchorHref()`) is Qt 5.15-compatible as written.

Determinism: no wall-clock timing, sleeps or races. The test reads the shipped manual through the existing
`ConfigManager::inst()->dataDir()` seam and parses it synchronously; no threads and no event-loop waits.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-manual-access-topic-links-the-ac-4a2f1a27cf19.r1/logs`.
Commands run from the worktree unless the row says otherwise.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target HelpAccessTest -j4` | `build-1.log` | 0 |
| RED run (test only, no product change) | `cd build/tests && ctest -R HelpAccessTest --output-on-failure` | `test-1-red.log` | 8 (`FAIL! ... theAccessTopicLinksTheAccessibilityFeedbackForm() 'centre->findInManual(QStringLiteral("accessibility feedback"))' returned FALSE`) |
| GREEN run (after the manual fix) | `cd build/tests && ctest -R HelpAccessTest --output-on-failure` | `test-2-green.log` | 0 (1/1 passed) |
| GREEN focused run | `cd build/tests && ./HelpAccessTest theAccessTopicLinksTheAccessibilityFeedbackForm` | `test-3-green-function.log` | 0 (`PASS : HelpAccessTest::theAccessTopicLinksTheAccessibilityFeedbackForm()`) |
| 4b patch | `git diff -- data/manual/index.html > <logs>/fix.patch` | `fix.patch` (13 lines) | 0 |
| 4b revert | `git apply -R <logs>/fix.patch` | `proof-4b.log` | 0 |
| 4b rebuild | `cmake --build build --target HelpAccessTest -j4` | `build-2-reverted.log` | 0 |
| 4b test (must fail) | `cd build/tests && ctest -R HelpAccessTest --output-on-failure` | `test-4-red-proof.log` | 8 (same assertion fails) |
| 4b reapply | `git apply <logs>/fix.patch` | `proof-4b.log` | 0 |
| 4b rebuild | `cmake --build build --target HelpAccessTest -j4` | `build-3-reapplied.log` | 0 |
| 4b test (must pass) | `cd build/tests && ctest -R HelpAccessTest --output-on-failure` | `test-5-green-proof.log` | 0 (1/1 passed) |
| Family build | `cmake --build build --target SampleEditorDocsTest RevisionsDocsTest ShortcutsPageTest -j4` | `build-5-family.log` | 0 |
| Family run | `cd build/tests && ctest -R '^(HelpAccessTest\|MidiInputSupportDoc\|RevisionsDocsTest\|SampleEditorDocsTest\|ShortcutsPageTest)$' --output-on-failure` | `test-7-family.log` | 0 (5/5 passed) |
| Gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check-1 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 (`RESULT: PASS`, every row PASS) |

Two earlier family attempts are kept in the log folder: `build-4-family.log` (BUILD4_EXIT=2, `No rule to make target
'MidiInputSupportDoc'` - that one is a script test, not a build target) and `test-6-family.log` (TEST6_EXIT=8, the three
C++ binaries were not built yet and ctest reported them "Not Run"). `build-5-family.log` and `test-7-family.log` are
the corrected run; the missing binaries were a stale build tree, not test failures.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted with
  `git apply -R fix.patch` (REVERT_EXIT=0), rebuilt (`build-2-reverted.log`, BUILD2_EXIT=0), ran
  (`test-4-red-proof.log`, TEST4_EXIT=8, the same `findInManual` assertion); reapplied with `git apply fix.patch`
  (REAPPLY_EXIT=0), rebuilt (`build-3-reapplied.log`, BUILD3_EXIT=0), ran (`test-5-green-proof.log`, TEST5_EXIT=0).
  The first RED run before any product change is `test-1-red.log` (EXIT=8).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It reads the shipped manual through the
  existing `ConfigManager::inst()->dataDir()` seam and the real Help window, and parses the same file with
  `QTextDocument::setHtml`, which is synchronous. There is no timer, no event-loop wait, no thread and no injection.
- **The fix is at the cause and complete: every caller and sibling checked.** The manual's only renderer and its Find
  are in `src/gui/HelpCenter.cpp:124-126`, `:165` and `:173-191` (table above); the two other places that name this
  route (`README.md:260-263`, `CONTRIBUTING.md:17-18`) and the form itself are unchanged and still point at the same
  URL; the Q050-324 assertion on "accessibility blocker form" keeps passing (`test-2-green.log`), and the four other
  manual tests pass (`test-7-family.log`, 5/5).
- **No collateral damage.** No project, session, save or preset data is read or written by this change: it is one
  sentence in the shipped manual. No limit or check was added, so no other caller can be rejected by it. The manual's
  text gates pass (`feature-check-1.log`: fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity and file-length all PASS).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.** Not
  applicable: the verdict is REAL. The pre-fix line is quoted above, and the red run shows the missing words. The
  finding's other observation (no accessibility report link) was inaccurate - the anchor and the screen-reader names
  were already at `data/manual/index.html:1128-1129`.

## Other findings

- The sweep's "the section showed no accessibility report link" is inaccurate: the anchor to
  `accessibility-report.yml` existed at `data/manual/index.html:1129` before this change; only the words were missing.
- Terminology for the same route still varies outside the manual: `README.md:260` heads it "Accessibility feedback"
  but labels the link "accessibility blocker form", `CONTRIBUTING.md:17` says "accessibility report form", and the
  form is named "Accessibility blocker". Left untouched: outside this finding's file and not needed for the control.
- `tests/src/gui/HelpAccessTest.cpp:45` and `:47` include `<QTabWidget>` twice (pre-existing, harmless); left
  untouched to keep the diff to the bug.
