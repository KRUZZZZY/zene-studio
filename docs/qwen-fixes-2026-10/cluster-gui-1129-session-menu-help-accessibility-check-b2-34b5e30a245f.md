FALSE-POSITIVE

# cluster gui-1129-session-menu-help-accessibility-check — "Accessibility Check leaves no persistent report after its timed notice closes"

## Verdict: FALSE-POSITIVE

The finding names `src/gui/CommandRun.cpp:112`, and that line is still what it says: the notice that carries a
successful command's answer lives for 8 s (`result.ok ? 8000 : 4000, beside);`, `src/gui/CommandRun.cpp:99-114`).
Two facts make this not a defect of the Accessibility Check:

1. **The sweep's observation — "the menu closed but no report, dialog, task, or other visible feedback appeared" — is
   what its own instance must show.** The flip harness launches Zene with `--control-socket`
   (`ux-sweep/gui.py:345-346`), and that flag marks the process an agent instance (`src/core/main.cpp:1297-1315`,
   `lmms::setAgentInstance(true)`), which makes `isUnattendedRun()` true (`src/core/UnattendedRun.cpp:81-84`) and the
   control registry headless (`src/core/ControlRegistry.cpp:124`, `m_headless = isUnattendedRun();`). `announce()`
   creates no notice at all in that instance: **`src/gui/CommandRun.cpp:103`** —
   `if (ControlRegistry::instance()->isHeadless() || getGUI() == nullptr || (result.ok && !call.showResult)) { return; }`.
   The sweep's own frames agree: `shot-52.png` shows Help open with the Accessibility Check entry, and the two frames
   after it (`shot-53.png`, the closed menu, and `shot-54.png`) are byte-identical, sha256
   `4ee7cab6d3f067e5d01b5834103e77bd2b15e07e2da9ce192f15a38a98047835`, with no notice in either; the second attempt
   (`shot-87.png`, Edit view) has none either. A notice that a person could have seen and that then expired would leave
   a frame showing it; here the "after" frames never carry one, which is what the code above predicts for this instance.
   (The frames alone cannot separate "never created" from "the click never reached the entry"; either way the product
   path a person uses is not what those frames exercise.)
2. **For an attended session the report is made, survives the Help menu closing, and carries the five counts.** That is
   the accepted design of this control, fixed by four earlier accepted clusters (gui-1030, gui-1105, gui-1106, gui-1115 —
   `~/.local/share/zene-bunny-fix/qwen/ACCEPTED.tsv`), and pinned by `tests/src/gui/GrooveMenuTest.cpp:693-739`
   (`aReportFromTheOpenHelpMenuSurvivesTheMenuClosing`: opens the real Help menu, clicks the entry, then requires the
   report to be visible, stay-on-top, and to contain `Name:`, `Role:`, `Value:`, `Focus:` and `Duplicates:`). I ran it on
   this tree: PASS, exit 0 (log 03). The suite has to switch the notice path on explicitly
   (`tests/src/gui/GrooveMenuTest.cpp:158`, `ControlRegistry::instance()->setHeadless(false);` with the comment "the
   offscreen platform IS a display here") — the same switch the sweep's instance never flips.

The 8 s duration is the shared rule for every command that shows its result (`announce()`, the one notice helper,
`include/CommandForm.h:172-175`, whose call sites in the command area — `src/gui/CommandRun.cpp:127`,
`src/gui/CommandForm.cpp:371`, `src/gui/GrooveMenu.cpp:76`, `src/gui/ControlCommandsArrangerView.cpp:378` — all pass
through the single headless gate at `src/gui/CommandRun.cpp:103`), so it is not something this entry owns, and changing
it for this entry alone would be a design change, not a bug fix:
it would also contradict those four accepted regressions. The audit's full per-control lists are the command's reply
(`include/AccessibilityAudit.h:39-58`, the audit reply's lists), and a persistent read-and-copy surface for the same command does exist — the
command palette opens the command's form (`src/gui/CommandPalette.cpp:161`, `:242-261`), whose answer panel keeps the
text on screen "to be read and copied" (`src/gui/CommandForm.cpp:329-337`).

The B24 heuristic the flip failed is "menu item does nothing, opens a blank window, or errors". In an attended session
the menu item does something visible; nothing in this cluster shows the notice missing where a person could see it.

No product code was changed for this verdict, so there is nothing to revert-and-rebuild and no regression test to add:
the product paths the finding names are covered by the existing gui-1115 regression, which I ran (log 03).

## Commands run (exit codes as printed in the logs)

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-menu-help-accessibility-check-b2-34b5e30a245f.r1/logs/`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build the test that pins the report | `CCACHE_DISABLE=1 cmake --build build --target GrooveMenuTest -j4 > logs/01-build-groovemenu.log 2>&1` | 0 | `01-build-groovemenu.log` (`Built target GrooveMenuTest`) |
| its ctest family | `ctest -R '^GrooveMenuTest$' --output-on-failure > logs/02-test-groovemenu.log 2>&1` (from `build/tests`) | 0 | `02-test-groovemenu.log` (`100% tests passed out of 1`) |
| the three Accessibility Check slots, by name | `./GrooveMenuTest aReportFromTheOpenHelpMenuSurvivesTheMenuClosing aMessageOverAMaximizedWindowIsOnScreen aMenuBarCommandsAnswerIsShownOverTheMainWindow > logs/03-test-groovemenu-a11y-slots.log 2>&1` (from `build/tests`) | 0 | `03-test-groovemenu-a11y-slots.log` (`Totals: 5 passed, 0 failed, 0 skipped, 0 blacklisted`) |
| the sweep's launch line, its flip record and the sha256 of the shots it cites | see `05-sweep-evidence.log` (written with `sed -n`/`sha256sum` on `ux-sweep/gui.py`, `m0-train-56/results.jsonl`, `flip/events.jsonl`, `flip/*.png`) | 0 | `05-sweep-evidence.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/04-feature-check.log 2>&1` (re-run on the committed tree as `logs/08-feature-check-final.log`) | 0 and 0 | `04-feature-check.log` and `08-feature-check-final.log`: `RESULT: PASS`, 8/8 both times (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length); the second run sees this report (`1 changed files`) |
| pre-submit completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-menu-help-accessibility-check-b2-34b5e30a245f > logs/06-submit-check.log 2>&1` | 0 | `06-submit-check.log`: every mechanical item PASS, `RESULT: PASS - submit`; the ASK items are answered in the Self-check below |

## What I did not verify

- I did not re-drive the flip on a screen: this session has no display (`DISPLAY` empty, no `Xvfb`/`xdotool`), so the
  sweep's screen behaviour is evidenced by its own PNGs above, not by a new run. The notice itself was exercised through
  the real widget path by `GrooveMenuTest` instead (offscreen, `QTest::mouseClick` on the open Help menu).
- No screenshot of an attended session is included, because producing one needs a display; log 03 is the substitute.

## Self-check

- **Regression test fails with the product change reverted and passes restored.** Not applicable: the verdict is
  FALSE-POSITIVE and no product code changed (`git status` clean, no `src/`/`include/` hunk in this branch's diff), so
  there is no reversed patch to build. The claim-only path is what `submit_check.py` accepts for a FALSE-POSITIVE
  closure; the evidence is the code and the accepted contract cited above.
- **Test determinism / seam.** Not applicable (no new test). The existing regression I ran is synchronous: it clicks the
  entry in the open Help menu with `QTest::mouseClick` and reads the widget tree; no sleeps, timers or wall-clock reads.
- **Fix at the cause, every caller and sibling checked.** No fix was made. For completeness: `announce()` is the one
  notice helper (`include/CommandForm.h:172-175`), and its call sites in the command area pass through the same headless
  gate (`src/gui/CommandRun.cpp:127`, `src/gui/CommandForm.cpp:371`, `src/gui/GrooveMenu.cpp:76`,
  `src/gui/ControlCommandsArrangerView.cpp:378`; the gate is `src/gui/CommandRun.cpp:103`); the Help entry reaches it
  through `fillHelpMenu` (`src/gui/WorkspaceMenus.cpp:165`, `ask=false`, `showResult=true`) → `addCommandAction`
  (`src/gui/CommandRun.cpp:138-148`) → `runCommand` (`src/gui/CommandRun.cpp:115-136`).
- **No collateral damage.** No product, project-format or saved-data change: the branch adds this report only. Old
  projects load exactly as before because nothing that reads or writes a project was touched.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Above: `src/gui/CommandRun.cpp:103` (no notice in an agent instance),
  `src/core/main.cpp:1315` + `src/core/UnattendedRun.cpp:81-84` + `src/core/ControlRegistry.cpp:124` (the sweep's
  instance is that instance), `src/gui/CommandRun.cpp:112` (the 8 s is the shared notice duration), and the accepted
  contract + passing regression at `tests/src/gui/GrooveMenuTest.cpp:693-739` (log 03).
- **Realtime and undo.** No product change: nothing was added to the audio thread, no undo step, no command, and the
  ControlCommandsSnapshot canary is untouched.
- **Registration and gates.** No new product file and no inherited file changed, so `tests/fork-sources.txt` and
  `tests/upstream-modifications.txt` need no entry; the gates pass 8/8 on the committed tree, this report included (`08-feature-check-final.log`, EXIT=0; first run `04-feature-check.log`).

## Other findings

- Not fixed here (a design question for the owner, not a regression this cluster proves): the Accessibility Check's reply
  is only ever floated as an 8 s notice. A report long enough to act on would suit a "read and copy" window as the
  command form already gives (`src/gui/CommandForm.cpp:329-337`), but the notice is the accepted design of this entry
  (gui-1030/1105/1106/1115) and changing it belongs in a feature, not this bug fix.
- The flip harness cannot see any command notice, because `--control-socket` makes the instance headless
  (`src/gui/CommandRun.cpp:103`). Every future "menu item shows nothing" flip on a show-result command will report a
  false positive for the same reason.
