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
- `theProjectMenuListEntryOpensItsListDialog` - the real entry point: Project >
  Locks > Locked Tracks... declares `project.locks` and opens the dialog titled
  `CommandLists::lockedTracks().title`; captures the screenshot proof when
  `LIBRARY_LIST_SHOT` names a path (via `window.screenshot` when the dialog is the
  active window, else the dialog's `grab()` - the offscreen platform has no active
  window; this run took the `window.screenshot` path, see screenshot-run.log).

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

RED/GREEN detail: without the fix the seam slot fails at
`LibraryListOnceTest.cpp:156` - `Actual (*calls): 2, Expected (1)` - the builder ran
twice and the dialog it opened was the second answer (`List 2`/`app.tasks`) while the
action declared `project.locks`. With the fix: 1 call, dialog `List 1`, matching
property; `LibraryMenusTest` (the pre-existing family cover) still passes.

Screenshot proof: `logs/screenshot-library-list.png` (sha256 in proof.json), captured
through `window.screenshot` (log line: "captured the list dialog with
window.screenshot window=active") after triggering the real Project > Locks >
Locked Tracks... entry. It shows that entry's list dialog: `0 item(s)`, Name/Track
columns, Unlock / Refresh / Close - i.e. the `lockedTracks()` spec the entry declares
(`project.locks`), opened by the changed `list()` helper. The test asserts the dialog
title equals `CommandLists::lockedTracks().title` (the offscreen grab carries no
window frame, so the title text itself is asserted in code, not pixels).

Registration: new test file in `tests/CMakeLists.txt` (source list + offscreen
`set_tests_properties`), `tests/fork-sources.txt`, and `tests/all-sources.txt`
(sorted position); `feature_check.py` fork-sources and all-sources-reproduce rows PASS.

## Self-check

- RED without fix / GREEN with fix: proven by the 4b cycle above (EXIT 8 reverted,
  EXIT 0 applied), same test binary, no test edits between the two runs.
- No collateral: only `list()` changed in product code (plus the documented test seam);
  all 7 callers keep their builders and labels; rows still re-read via `listId` on
  open/refresh, so list freshness is unchanged. `LibraryMenusTest` passes.
- No new control commands (the snapshot canary is untouched); no realtime/undo/save
  surface touched - `ListSpec` is a GUI descriptor.
- Siblings deliberately untouched per the round-1 checkpoint: the same double
  evaluation remains in `ShellMenuParts::list` and `WorkspaceMenus::list` - listed
  below as follow-ups for their own units, not silently fixed here.
- Screenshot drives the changed entry point itself (Project > Locks > Locked
  Tracks... action trigger), not a control command, and captures the dialog it leaves.

## Other findings

- `src/gui/shell/ShellMenuParts.cpp:73-81` (`menuparts::list`) and
  `src/gui/WorkspaceMenus.cpp:94-103` (`list`) still evaluate `make()` twice (property
  + trigger). Same defect shape; separate units per the checkpoint - each needs its
  own fix/test (the ShellMenuParts one has a state-reading caller,
  `missingFiles(Engine::getSong()->projectFileName())`, whose menu is rebuilt on
  aboutToShow, and the WorkspaceMenus one is populated once at install, so each needs
  its freshness audit before freezing a spec there).
