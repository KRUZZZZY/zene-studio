FALSE-POSITIVE

# Cluster gui-1201-session-labels-b23-e7d694fc07a6 — "Arranger Draw tool has no hover tooltip"

Finding (Luna patrol, run `050/m0-train-58`, check `labels|B23`, `chunk-01`): the icon-only pencil (Draw
mode) in the arranger's toolbar showed no tooltip in either of the patrol's screenshots after ~1 s of
hover, so Luna concluded the action is "created without an explicit tooltip" at
`src/gui/editors/SongEditor.cpp:1028` ("its action text is not providing hover help").

## Verdict: FALSE-POSITIVE — the control carries hover help, and the patrol's screenshot could not have seen it

| Claim | Evidence (seen this session) |
| --- | --- |
| The action has no `setToolTip` call, but Qt 6 uses the action's **text** as its tooltip, so it is not tooltip-less | `src/gui/editors/SongEditor.cpp:1028` — `m_drawModeAction = m_editModeGroup->addAction(embed::getIconPixmap("edit_draw"), tr("Draw mode"));`; Qt 6 `QAction::toolTip`: "This text is used for the tooltip. If no tooltip is specified, the action's text is used. By default, this property contains the action's text." (`https://doc.qt.io/qt-6/qaction.html#toolTip-prop`) |
| At run time the toolbar's button holds that text and a hover renders it | probe run in the real application this session: `PROBE action tooltip=[ "Draw mode" ] button tooltip=[ "Draw mode" ]` then `PROBE hover text=[ "Draw mode" ]` after one `QEvent::ToolTip` — `logs/test-7-probe.log` (exit 0, see the table below) |
| The only application-wide tooltip block is the user's "Hide tooltips" preference, and it is off by default | `src/gui/MainWindow.cpp:1803-1804` returns `true` for every `QEvent::ToolTip`; it is installed on `qApp` only when the preference is set (`:263-265`) and removed again when the user re-enables tooltips (`:1516-1517`); the preference defaults to "shown" (`src/gui/modals/SetupDialog.cpp:116-117`, written back at `:1055-1056`) |
| The run under test had no such preference | the instance's own config in `logs/r2-lmmsrc.xml` has no `<tooltips>` element (checked: `'<tooltips' in s` → `False`) |
| The other tooltip filters do not remove a control's own tooltip | `src/gui/ContextHelp.cpp:115` (`if (type == QEvent::ToolTip && !widget->toolTip().isEmpty()) { return false; }  // its own tooltip wins`) and `src/gui/widgets/ControlCues.cpp:97-98` (only faders, sliders, number boxes and choices are annotated, and only when a tooltip exists) |
| The patrol's screenshots cannot observe native tooltips on their virtual screen: **no** control shows one there, including controls whose tooltip is written by hand, and including a plain Qt widget | `logs/r2-hover-draw-3s.png` (the pencil, x=863 y=137, 3 s dwell — no tooltip), `logs/r2-hover-play-3s.png` (`Play song (Space)`, `setToolTip` at `SongEditor.cpp:894` — no tooltip), `logs/r2-hover-views-3s.png` (`Views`, `setToolTip` at `SongEditor.cpp:959` — no tooltip), `logs/r2-hover-tempo-3s.png` (the header's tempo box — no tooltip), and `logs/probe-hover-button.png` (a 35-line plain Qt 6 program whose button has `setToolTip("plain button tooltip")` — no tooltip). Same private Xvnc screen, same pointer library (vncdotool) and the same control-socket harness the sweep uses. |

So the observable in the finding ("no tooltip in the screenshot") is produced by the check's own method
on every control, not by this control. The control's hover answer is non-empty and names the tool, which
is what check B23 asks for ("no B23 defect: icon-only control with no tooltip …, or an empty/stale one").

Luna's second guess ("the global tooltip filter can also suppress all tooltip events when Hide tooltips is
enabled") is correct as a description of `MainWindow::eventFilter`, but that filter is a preference the
user sets (the checkbox is literally "Hide tooltips"), it was not set in the run under test, and with it
set no control on any screen would show a tooltip — it cannot explain a defect of this one control.

## What was and was not changed

No product file changed: the finding's premise does not hold, and giving the pencil a longer tooltip would
be a wording change, not a fix (`Draw mode` is neither empty nor stale). The worktree is clean on
`bugs/qwen-gui-1201-session-labels-b23-e7d694fc07a6`; this report is the only file this cluster adds.
The probe that produced `logs/test-7-probe.log` was a temporary slot in
`tests/src/gui/TrackFolderMenuTest.cpp`; it was removed again (the test file is byte-identical to `HEAD`),
so no test ships for a defect that does not exist.

## Commands and exit codes (copied from this session's logs in the run's log folder)

| # | Command | Exit | Log |
| --- | --- | ---: | --- |
| 1 | `cmake --build build --target TrackFolderMenuTest -j4` | 0 | `logs/build-6-probe.log` |
| 2 | `cd build/tests && ./TrackFolderMenuTest theDrawModeButtonExplainsItselfOnHover` | 0 | `logs/test-7-probe.log` |
| 3 | `gui-drive2.py start build/zene <worktree>/tests 1600x1000` (real `zene` on a private Xvnc screen, xcb, Dummy audio) | 0 | `logs/gui-start-r6.log` |
| 4 | `gui-drive2.py hover 863 137 3 logs/r2-hover-draw-3s.png` (the pencil), then the same at 263,137 (Play), 482,137 (Views), 198,52 (tempo box) | 0 | screenshots listed above |
| 5 | `g++ -std=c++17 -fPIC $(pkg-config --cflags Qt6Widgets) main.cpp -o tooltipprobe $(pkg-config --libs Qt6Widgets)` (plain Qt control app) then `gui-drive2.py hover 200 40 2 logs/probe-hover-button.png` | 0 | `logs/tooltipprobe/build.log` |
| 6 | `gui-drive2.py stop` | 0 | — |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 — `RESULT: PASS` (all 8 gates, "0 changed files") | `logs/gates-1.log`, `logs/gates-1.exit` |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-labels-b23-e7d694fc07a6` before this report existed | 1 — `FAIL commits on the branch`, `FAIL report … missing`, `FAIL Self-check`, `FAIL tests added or changed` | `logs/submit-1.log` |
| 9 | the same submit check on this commit | see `## Self-check` step 5 | `logs/submit-2.log` |
| 10 | `cmake --build build --target TrackFolderMenuTest -j4` after the probe slot was removed again | 0 | `logs/build-7-restore.log` |
| 11 | `cd build/tests && ctest -R TrackFolderMenuTest --output-on-failure` on the restored test | 0 — `1/1 Test #540: TrackFolderMenuTest ... Passed` | `logs/test-8-restore.log` |

The GUI-harness command lines and their printed output, as run, are in `logs/hover-transcript.md`.
The Xvnc driver is `logs/gui-drive2.py` (this run's copy; the sweep's own `gui.py`/`gui-drive.py` Xvnc
command line passes `-extension DRI3 -extension DRI2`, which on this box ends in "Cannot establish any
listening sockets", so the copy starts the same server with `-extension GLX` only).

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Not applicable: the verdict is FALSE-POSITIVE and **no product file changed** (gates report "0 changed
   files"; `git status` clean). There is no RED/GREEN pair because there is no fix. What was run instead
   is the probe above (command 2, exit 0) against the unmodified product, which shows the hover answer
   `Draw mode` that the finding says is absent. `submit_check.py` marks this closure as "claim-only
   closure: independent QA must verify its cited code/contract" — that is what the table at the top gives.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."**
   The probe had no timing at all: it constructs `QHelpEvent(QEvent::ToolTip, …)` and sends it to the
   button (`QApplication::sendEvent`), then reads `QToolTip::text()`; no event loop turn, no timer, no
   `QTRY_*`, no sleep. (The Xvnc screenshots are the patrol's own method, reproduced, not a test.)
3. **"The fix is at the cause and complete: every caller and sibling was checked."**
   No fix. On completeness of the claim: the three edit-mode actions in the same toolbar are the whole
   sibling set — `Draw mode` (`SongEditor.cpp:1028`), `Knife mode (split clips)` (`:1029`), `Edit mode
   (select and move)` (`:1030`) — all three are created the same way and all three take their tooltip from
   the action text (Qt 6 `QAction::toolTip`, above); the other toolbar actions that are icon-only carry an
   explicit `setToolTip` (`:894`, `:895`, `:896`, `:897`, `:907`, `:941`, `:959`). The only code that can
   suppress a tooltip for this button is the application-wide block, covered above.
4. **"No collateral damage: old projects and saved data load as before; no limit or check hits other callers."**
   No product code, no save format, no command, no gate, no test changed — nothing can change for old
   projects. `feature_check.py` on this tree: all gates PASS with 0 changed files (command 7).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract."**
   `src/gui/editors/SongEditor.cpp:1028` (the action, with the text Qt uses as its tooltip) plus Qt's
   documented fallback (`QAction::toolTip`); `src/gui/MainWindow.cpp:1803-1804` with `:263-265`,
   `:1516-1517` and `src/gui/modals/SetupDialog.cpp:116-117` (the only suppressor is the "Hide tooltips"
   preference, default on); `logs/test-7-probe.log` (the button's `toolTip()` and the shown hover text are
   both `Draw mode`); `logs/r2-hover-*.png`, `logs/probe-hover-button.png`, `logs/r2-lmmsrc.xml` (the
   patrol's method cannot see tooltips, and the preference was not set in the run).
   `submit_check.py` on this commit: see below.

Submit check on this branch (`logs/submit-2.log`, exit 0):

    PRE-SUBMIT CHECK for gui-1201-session-labels-b23-e7d694fc07a6
      PASS  commits on the branch
      PASS  working tree clean
      PASS  report docs/qwen-fixes-2026-10/cluster-gui-1201-session-labels-b23-e7d694fc07a6.md
      PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
      PASS  gates (feature_check.py)
    RESULT: PASS - submit

Re-run on the commit with the class-3 report edit (`logs/submit-4.log`, exit 0): the same five PASS
lines and `RESULT: PASS - submit`. The loop runs this check once more when the session ends.

## Other findings

- **The sweep cannot observe tooltips at all on its virtual screen.** Every hover tried there — the
  product's Play, Views and tempo controls (all with hand-written tooltips), the Draw tool, and a plain
  Qt 6 button with an explicit tooltip — shows no tooltip. Until check B23 reads the control's tooltip
  text (or the harness renders tooltips), it will keep reporting this defect for every icon-only control.
- **Wording, not a defect:** `Draw mode` says less than its two siblings (`Knife mode (split clips)`,
  `Edit mode (select and move)`). Owner call, not fixed here.
- **No mode shortcut to name:** unlike the Automation Editor's mode actions (`Shift+D`/`Shift+E`/…,
  `src/gui/editors/AutomationEditor.cpp:2059-2066`), the arranger's mode actions have no keyboard
  shortcut, so their tooltip text has none to show. Outside this finding.
