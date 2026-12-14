FIXED

# cluster new-p23-136 - `list()` evaluates its builder twice

## Verdict evidence

REAL. The Library menu helper evaluated its builder twice - once to stamp the declared
`controlCommand` property at populate time, once in the `triggered` slot - so the declared
command and the list actually opened could disagree if the builder's answer changed in
between:

- Before (`src/gui/LibraryCommandMenus.cpp:92,96` on the fix base):
  `action->setProperty("controlCommand", make().listId);` and, in the triggered lambda,
  `showCommandList(host, make());`
- After (`src/gui/LibraryCommandMenus.cpp:89-99` now): one evaluation
  `const ListSpec spec = make();` (line 91), the property from `spec.listId` (line 93),
  and the spec captured **by value** in the triggered lambda (`[menu, spec]`, line 94)
  passed to `showCommandList(host, spec)` (line 97). The host-walking loop is unchanged.
  Capturing by value (not `[&spec]`, which would dangle after `list()` returns) is safe:
  `ListSpec` is a plain copyable struct (`include/CommandListDialog.h:95-109`) and
  `showCommandList` takes `const ListSpec&` (`include/CommandListDialog.h:183` in the
  current tree; the dialog copies it into `m_spec`). Rows are not frozen by this: the
  dialog re-runs `listId`/`listArgs` on open and refresh
  (`src/gui/CommandListDialog.cpp:120-126` titles it from the spec; refresh re-reads the
  list command) - only the spec snapshot shared with the declared property is now single.

## Scope (round-1 checkpoint)

Product fix is only the `list()` helper in `src/gui/LibraryCommandMenus.cpp`, covering all
7 Library call sites at once: `src/gui/LibraryCommandMenus.cpp:212` (Snapshots),
`:267` (Locked Tracks), `:268` (Locked Clips), `:269` (Render Queue), `:270` (Background
Tasks), `:274` (Alternatives), `:276` (Subprojects). The identical helpers in
`src/gui/shell/ShellMenuParts.cpp:73-81` and `src/gui/WorkspaceMenus.cpp:94-103` were
**not** touched - separate units per the checkpoint (see Other findings).

One seam was added in the same file/header so the regression can inject a changing
builder (the shipped Library builders are stateless constants,
`src/gui/CommandLists.cpp:342-403`, so no public populate path can distinguish one
evaluation from two): `LibraryCommandMenus::addListForTest(QMenu*, const char*,
std::function<ListSpec()>)`, declared at `include/LibraryCommandMenus.h` (near
`install()`) and defined in `src/gui/LibraryCommandMenus.cpp` right after the anonymous
namespace, delegating to `list()`. Committed separately first (89152e71bd) so the 4b
revert below isolates only the fix hunk.

## Regression test

New own-executable test `tests/src/gui/LibraryListOnceTest.cpp` (LibraryMenusTest is at
the file-length ratchet, `tests/CMakeLists.txt:1527-1528`):

- `theBuilderRunsOnceAndTheDialogMatchesTheDeclaredCommand` - a counting builder whose
  call 1 returns title `List 1` / listId `project.locks` and later calls return
  `List N` / `app.tasks`. Asserts: exactly 1 call after populate, the action declares
  `project.locks`, exactly 1 call after trigger, the opened dialog is titled `List 1`,
  and a second trigger still reuses the one spec (1 call, both dialogs `List 1`).
  Call 1's columns are `name` / `retained_first`, call 2's are `kind` / `state`, so the
  screenshot capture in this slot (`LIBRARY_CHANGING_LIST_SHOT`, lines 164-165) shows
  the retained first spec's own "Retained first" header in pixels - the offscreen
  capture carries no window title, and a re-evaluated builder would show Kind/State.
- `theProjectMenuListEntryOpensItsListDialog` - the real entry point: Project >
  Locks > Locked Tracks... declares `project.locks` and opens the dialog titled
  `CommandLists::lockedTracks().title` (normal-path cover; its screenshot is not the
  proof - the changing-builder capture above is).

No sleeps, no wall-clock, no skips. GUI-only change; nothing on the audio thread, no
new control commands, no undo or saved-format impact.

## Commands and EXIT codes (logs in .../new-p23-136.r1/logs/)

| Step | Command | EXIT |
|---|---|---|
| Build test (seam, pre-fix) | `cmake --build build --target LibraryListOnceTest -j4 > logs/build-red-3.log 2>&1` | 0 |
| RED run (pre-fix) | `ctest -R '^LibraryListOnceTest$' --output-on-failure > logs/test-red-2.log 2>&1` (from `build/tests`) | 8 |
| Build fix + zene | `cmake --build build --target LibraryListOnceTest LibraryMenusTest zene -j4 > logs/build-green-1.log 2>&1` | 0 |
| GREEN run | `ctest -R '^(LibraryListOnceTest\|LibraryMenusTest)$' --output-on-failure > logs/test-green-1.log 2>&1` | 0 |
| 4b revert | `git diff -- src/gui/LibraryCommandMenus.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b rebuild (reverted) | `cmake --build build --target LibraryListOnceTest -j4 > logs/build-4b-red.log 2>&1` | 0 |
| 4b RED run (reverted) | `ctest -R '^LibraryListOnceTest$' --output-on-failure > logs/test-4b-red.log 2>&1` | 8 |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b rebuild + rerun | `cmake --build build --target LibraryListOnceTest LibraryMenusTest zene -j4 > logs/build-4b-green.log 2>&1`; `ctest -R '^(LibraryListOnceTest\|LibraryMenusTest)$' --output-on-failure > logs/test-4b-green.log 2>&1` | 0 / 0 |
| Screenshot | `LIBRARY_LIST_SHOT=logs/screenshot-library-list.png QT_QPA_PLATFORM=offscreen ./LibraryListOnceTest theProjectMenuListEntryOpensItsListDialog > logs/screenshot-run.log 2>&1` (from `build/tests`) | 0 |
| Gates | `python3 .../feature_check.py <worktree> > logs/feature-check.log 2>&1` | 0 (all 8 rows PASS) |
| Round-2 screenshot | `LIBRARY_CHANGING_LIST_SHOT=.../new-p23-136.r2/logs/screenshot-changing-list.png QT_QPA_PLATFORM=offscreen ./LibraryListOnceTest theBuilderRunsOnceAndTheDialogMatchesTheDeclaredCommand > .../new-p23-136.r2/logs/screenshot-run-final.log 2>&1` (from `build/tests`) | 0 |
| Round-2 GREEN | `ctest -R '^(LibraryListOnceTest\|LibraryMenusTest)$' --output-on-failure > .../new-p23-136.r2/logs/test-4b-green.log 2>&1` | 0 |
| Round-2 4b revert | `git diff 13847c8ef4^ 13847c8ef4 -- src/gui/LibraryCommandMenus.cpp > .../new-p23-136.r2/logs/fix.patch && git apply -R .../new-p23-136.r2/logs/fix.patch` | 0 |
| Round-2 4b RED | rebuild `LibraryListOnceTest` (EXIT 0), then `ctest -R '^LibraryListOnceTest$' --output-on-failure > .../new-p23-136.r2/logs/test-4b-red.log 2>&1` | 8 |
| Round-2 4b reapply | `git apply .../new-p23-136.r2/logs/fix.patch` | 0 |
| Round-2 gates | `python3 .../feature_check.py <worktree> > .../new-p23-136.r2/logs/feature-check.log 2>&1` | 0 (all 8 rows PASS) |

RED/GREEN detail: without the fix the seam slot fails at
`LibraryListOnceTest.cpp:160` (round 2 numbering) - `Actual (*calls): 2, Expected (1)` -
the builder ran twice and the dialog it opened was the second answer
(`List 2`/`app.tasks`) while the action declared `project.locks`. With the fix: 1 call,
dialog `List 1`, matching property; `LibraryMenusTest` (the pre-existing family cover)
still passes.

Screenshot proof (round 2, superseding the round-1 constant-builder capture):
`new-p23-136.r2/logs/screenshot-changing-list.png` (sha256 in proof.json), captured
through `window.screenshot` (log line: "captured the list dialog with
window.screenshot window=active") from the changing-builder slot after triggering the
seam entry. I opened the image this session: it shows `0 item(s)`, a find field, and
column headers **Name / Retained first**, with Refresh / Close. "Retained first" is
call 1's `retained_first` column (`tests/src/gui/LibraryListOnceTest.cpp:62` area) -
only the first spec has it; a builder re-evaluated at trigger time would open call 2's
spec and the headers would read Kind / State. The constant-builder Locked Tracks
dialog from round 1 showed Name/Track, which either evaluation order produces, so it
could not demonstrate the fix; this capture (and the slot's title/call-count asserts,
`List 1` / exactly 1 call) can.

Registration: new test file in `tests/CMakeLists.txt` (source list + offscreen
`set_tests_properties`), `tests/fork-sources.txt`, and `tests/all-sources.txt`
(sorted position); `feature_check.py` fork-sources and all-sources-reproduce rows PASS.

## Self-check

- *"The regression test FAILS with your product change reverted and PASSES with it
  (exit codes)."* Yes - the 4b cycle in the table above, same binary, no test edits
  between runs: reverted (`git apply -R logs/fix.patch`, rebuild) EXIT 8 with
  `Actual (*calls): 2, Expected (1)` at `LibraryListOnceTest.cpp:160`
  (`logs/test-4b-red.log`); reapplied (`git apply logs/fix.patch`, rebuild) EXIT 0
  (`logs/test-4b-green.log`). `proof.json` records `red_exit: 8`, `green_exit: 0`.
- *"The test is deterministic: no wall-clock timing, sleeps or races (name the seam
  or injected values it uses)."* Yes. Seam: `LibraryCommandMenus::addListForTest`
  (declared in `include/LibraryCommandMenus.h`, defined in
  `src/gui/LibraryCommandMenus.cpp` delegating to `list()`) accepts an injected
  counting builder - a `std::shared_ptr<int>` counter whose call 1 returns
  title `List 1` / listId `project.locks`, later calls `List N` / `app.tasks`.
  Assertions compare the call count, the declared `controlCommand` property and the
  opened dialog's title - all synchronous widget state after `trigger()` +
  `processEvents()`. No sleeps, timers, timestamps or thread races; the real-menu
  slot uses the shipped stateless `lockedTracks()` spec.
- *"The fix is at the cause and complete: every caller and sibling of what you
  changed was checked and stays consistent."* The cause is the double `make()` in
  the one `list()` helper; evaluating once there covers all 7 Library callers
  (`src/gui/LibraryCommandMenus.cpp:212,267,268,269,270,274,276`), whose builders
  and labels are unchanged (`git diff` for the fix commit touches only the helper,
  4 insertions / 3 deletions). Siblings `ShellMenuParts::list`
  (`src/gui/shell/ShellMenuParts.cpp:73-81`) and `WorkspaceMenus::list`
  (`src/gui/WorkspaceMenus.cpp:94-103`) were checked and deliberately left alone per
  the round-1 checkpoint (separate units; each needs its own freshness audit) -
  recorded under Other findings, not silently changed.
- *"No collateral damage: old projects and saved data still load as before, and any
  limit or check you added does not hit other callers that legitimately exceed
  it."* No limit or check was added - the change only reuses the already-built
  `ListSpec` instead of building a second one. No saved-data, project-file or undo
  surface is touched (`ListSpec` is a GUI descriptor; rows are still re-read via
  `listId`/`listArgs` on open/refresh), so old projects load exactly as before.
  `LibraryMenusTest` and the full `zene` build pass with the fix. No new control
  commands were added (the ControlCommandsSnapshot canary is untouched) and nothing
  new runs on the audio thread.
- *"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it."* Not applicable - verdict is FIXED (real bug,
  evidence at the top of this report).
- Screenshot (round 2): drives the changed entry point itself - the seam menu
  action built by `list()` - triggers it, and captures the dialog it leaves through
  `window.screenshot` (`new-p23-136.r2/logs/screenshot-changing-list.png`, sha256 in
  `proof.json`). The image shows the first spec's "Retained first" column header,
  which only exists if the populated spec was retained; a second builder evaluation
  would show Kind/State instead. (Round 1's constant-builder Locked Tracks capture
  was replaced for exactly this reason: Name/Track appears under either behaviour.)

## Other findings

- `src/gui/shell/ShellMenuParts.cpp:73-81` (`menuparts::list`) and
  `src/gui/WorkspaceMenus.cpp:94-103` (`list`) still evaluate `make()` twice (property
  + trigger). Same defect shape; separate units per the checkpoint - each needs its
  own fix/test (the ShellMenuParts one has a state-reading caller,
  `missingFiles(Engine::getSong()->projectFileName())`, whose menu is rebuilt on
  aboutToShow, and the WorkspaceMenus one is populated once at install, so each needs
  its freshness audit before freezing a spec there).
