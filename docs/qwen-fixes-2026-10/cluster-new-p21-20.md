FALSE-POSITIVE

# Cluster new-p21-20: app.help 'context' dereferences a possibly-null HelpCenter pointer

Finding: `src/gui/ControlCommandsHelp.cpp:65` chains `gui::HelpCenter::showHelp(...)->showContext(context)` without
storing or checking the returned pointer; claim: "when showHelp returns nullptr, the command crashes instead of
failing gracefully".

## The dereference, as reported

The code is as the finding describes, at the same line (`src/gui/ControlCommandsHelp.cpp:62-68`):

```cpp
ControlResult contextHelp()
{
    const QJsonObject context = gui::help::contextHelp(QApplication::focusWidget());
    gui::HelpCenter::showHelp(context.value(QStringLiteral("topic")).toString())->showContext(context);   // :65
    return ControlResult::success({{QStringLiteral("open"), true}, {QStringLiteral("context"), context}});
}
```

The same unchecked pattern is in the same command family, and in one more caller:

- `src/gui/ControlCommandsHelp.cpp:84-85` - `help()` stores the pointer and calls `centre->findCommand(query)` when
  `query` is not empty.
- `src/gui/WorkspaceWindows.cpp:76` - the assistant's command link: `HelpCenter::showHelp(QString(), true)->filterReference(target)`.

## Verdict: the null branch cannot be taken

`HelpCenter::showHelp` is the only way to obtain a `HelpCenter` (the constructor is private,
`include/HelpCenter.h:79`), and it cannot return a null pointer:

1. **The only null state is repaired before anything is returned.** `src/gui/HelpCenter.cpp:229-233`:
   `if (s_center.isNull()) { QWidget* parent = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr; s_center = new HelpCenter(parent); }`
   `s_center` is the one `QPointer<HelpCenter>` (`src/gui/HelpCenter.cpp:70`). A null `s_center` means the window was
   destroyed (it is a child of the main window), and the branch makes a new one.
2. **It dereferences that same pointer nine times before returning it.** `src/gui/HelpCenter.cpp:236-245` uses
   `s_center->` for `m_shortcuts`, `filterReference`, `showContext`, `scrollToAnchor`, `setCurrentIndex`,
   `QDialog::show`, `raise` and `activateWindow`. A null there would have crashed two lines earlier than the claimed
   site, so a null at `:65` cannot be the first symptom.
3. **The return is the statement after the last use.** `src/gui/HelpCenter.cpp:245-246`:
   `s_center->activateWindow(); return s_center;`. No statement runs in between - no event loop, no queued delete - so
   the `QPointer` to C++ conversion converts the pointer that was just dereferenced. Qt only clears a `QPointer` when
   the object is destroyed, which cannot happen between those two lines.
4. **Nothing destroys the centre while the application runs.** `HelpCenter` declares no destructor and no
   `closeEvent` (`include/HelpCenter.h:60-91`), and its constructor never sets `Qt::WA_DeleteOnClose`
   (`src/gui/HelpCenter.cpp:102-146`), so `close()` only hides it - which is why the second `showHelp` call returns
   the same object, asserted at `tests/src/gui/HelpAccessTest.cpp:113`. The dialog is a child of the main window, and
   `s_center` is the only handle to it, so the only destruction is the main window's, at shutdown; after which the
   next call takes the `isNull()` branch in point 1.
5. **The intended contract has no null case, and the header says so where one exists.** `include/HelpCenter.h:61-62`
   documents `showHelp` as "Show it (one window), on the manual at @a topic ... or on the reference" - a return, not a
   lookup that can miss. The sibling in the same header that *can* return null documents it and is checked:
   `GuidedTour::start` - "nullptr (and @a error) when there is no such usable tour" (`include/HelpCenter.h:104-105`),
   and its one caller returns a typed failure, `src/gui/ControlCommandsHelp.cpp:95-96`. `showHelp`'s body has no path
   that produces a null.
6. **The command cannot run where the widget cannot be built.** `app.help` is registered with the `display`
   requirement (`src/gui/ControlCommandsHelp.cpp:160` passing `display = true`, which sets
   `cmd.requiresDecl = {"display"}` at `:142`), and `checkRequires` refuses it without a display
   (`src/core/ControlRegistry.cpp:198-200`).
7. **The other inputs of the same handler are already null-safe.** `help::contextHelp(nullptr)` answers with the
   `window` topic instead of touching the widget (`src/gui/HelpTasks.cpp:266-273`), so an unfocused window is not a
   null dereference either.

A defensive null check at `:65` would therefore be unreachable dead code, and no deterministic test could fail
without it: forcing `showHelp` to return null needs a test seam in the GUI singleton, so the branch could only be made
"covered" by testing the seam, not the program. That is why this is reported rather than patched.

## Runtime check (this session)

`HelpAccessTest` drives exactly the reported entry point and passes on this branch with no product change:
`theFocusedControlHasHelpWithoutHovering` (`tests/src/gui/HelpAccessTest.cpp:293-316`) invokes
`app.help` with `{"context": true}` at `:309`, asserts the reply is ok with a `context.topic` at `:311-312`, then finds
the centre as a live child of the main window with a non-empty context panel at `:313-314`.
`theReferenceIsTheRegistry` asserts `showHelp(...) != nullptr` (`:91-92`), and
`theHelpCenterIsActivatedOverOpenDialogs` asserts the same window comes back after `close()` (`:113`). All three pass,
so the reported crash does not reproduce.

## Commands and exit codes

Every log is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-20.r1/logs`.

| Step | Command | Exit |
|---|---|---:|
| Build the test target | `cmake --build /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-20/build --target HelpAccessTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$? >> .../logs/build-1.log` | 0 |
| Test family | `cd .../build/tests && ctest -R '^HelpAccessTest$' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$? >> .../logs/test-1.log` | 0 |
| The three cited functions | `cd .../build/tests && ./HelpAccessTest theFocusedControlHasHelpWithoutHovering theReferenceIsTheRegistry theHelpCenterIsActivatedOverOpenDialogs > .../logs/test-2-single-functions.log 2>&1; echo EXIT=$? >> .../logs/test-2-single-functions.log` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py .../kads-new-p21-20 > .../logs/gates-1.log 2>&1; echo EXIT=$? >> .../logs/gates-1.log` | 0 |
| Pre-submit baseline | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py .../kads-new-p21-20 new-p21-20 > .../logs/submit-0-baseline.log 2>&1; echo EXIT=$?` | 1 (report missing, as expected before this file existed) |
| Pre-submit final | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py .../kads-new-p21-20 new-p21-20 > .../logs/submit-1.log 2>&1; echo EXIT=$? >> .../logs/submit-1.log` | 0 |

`submit-1.log`: every mechanical item PASS (`commits on the branch`, `working tree clean`, `report ...`,
`tests added or changed - claim-only closure: independent QA must verify its cited code/contract`,
`gates (feature_check.py)`), `RESULT: PASS - submit`, `EXIT=0`. This row and the commit that carries it are the only
change after that run; the product sources are untouched, as the whole evidence chain requires.

`test-1.log`: `1/1 Test #649: HelpAccessTest ... Passed 3.85 sec`, `100% tests passed out of 1`, `EXIT=0`.
`test-2-single-functions.log`: `PASS : HelpAccessTest::theFocusedControlHasHelpWithoutHovering()`,
`PASS : HelpAccessTest::theReferenceIsTheRegistry()`, `PASS : HelpAccessTest::theHelpCenterIsActivatedOverOpenDialogs()`,
`Totals: 5 passed, 0 failed, 0 skipped, 0 blacklisted`, `EXIT=0`.
`gates-1.log`: all eight gates PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
`check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item
in your files"), `RESULT: PASS`, `EXIT=0`.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Not applicable:
  this is a FALSE-POSITIVE claim with no product change, so there is no reverted-change run to make. The diff of this
  branch against the fix base changes only `docs/qwen-fixes-2026-10/cluster-new-p21-20.md`; `submit_check.py` accepts
  this as a claim-only closure ("claim-only closure: independent QA must verify its cited code/contract"). The evidence
  is the code chain above and the passing runs in the table.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** No new test was added. The runs I cite are
  the pre-existing `HelpAccessTest` functions; the two `QTRY_COMPARE`s in
  `theHelpCenterIsActivatedOverOpenDialogs` are pre-existing and were not touched. Nothing here waits on a race or a
  clock.
- **"The fix is at the cause and complete: every caller and sibling was checked."** No fix. All three callers of
  `showHelp` were checked and all three are covered by the same construction-and-return argument:
  `src/gui/ControlCommandsHelp.cpp:65`, `src/gui/ControlCommandsHelp.cpp:85`, `src/gui/WorkspaceWindows.cpp:76`. The
  matching command family has no second path into `showHelp`: Help > Command Reference, Help > Manual and F1's "Help
  for This" all run the one `app.help` command (`src/gui/HelpCenter.cpp:465-492`), and `app.tour` uses
  `GuidedTour::start`, whose null is checked (`src/gui/ControlCommandsHelp.cpp:95-96`). `help::contextHelp` is
  null-widget safe (`src/gui/HelpTasks.cpp:266-273`).
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not
  hit other callers."** No product file, no schema, no saved-data format and no limit changed - the only changed file
  is this report, so nothing can load differently. `git diff --name-only` on the branch lists only this file.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it."** `src/gui/HelpCenter.cpp:229-233` (the null state is repaired before use), `src/gui/HelpCenter.cpp:236-246`
  (nine dereferences of the same pointer, and the return immediately after the last one), `include/HelpCenter.h:79`
  (private constructor: `showHelp` is the only way to make one), `include/HelpCenter.h:61-62` (the contract: one
  window, no null case) against `include/HelpCenter.h:104-105` (the null return that *is* documented, and checked at
  `src/gui/ControlCommandsHelp.cpp:96`).

## Other findings

- The unchecked-`showHelp` pattern is duplicated at `src/gui/ControlCommandsHelp.cpp:85` and
  `src/gui/WorkspaceWindows.cpp:76`. It is the same unreachable null; left unchanged, since a check in any of them
  would be dead code.
- `tests/src/gui/HelpAccessTest.cpp:46` and `:52` include `<QTabWidget>` twice. Cosmetic, not fixed here.
