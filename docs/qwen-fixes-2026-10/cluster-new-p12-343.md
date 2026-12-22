FALSE-POSITIVE

# Cluster new-p12-343: "Non-left presses enter the drag path"

## Evidence

The finding's premise is true at the call site but immaterial: `dragOut()` filters the
pressed button itself, before constructing any drag, so a right/middle press can never
start a drag or pre-empt the context menu.

- `src/gui/BrowserResults.cpp:145-149`: `dragOut()` begins with the left-button guard
  `if (!(QGuiApplication::mouseButtons() & Qt::LeftButton) || isMissing(kind)) { return; }`
  at line 147; `new StringPairDrag(...)` at line 148 is only reached past that guard.
  A non-left press returns synchronously and constructs no drag.
- `include/BrowserResults.h:62-64`: the documented contract on `dragOut` is "A left
  press on a result of @a kind drags its file out"; the guard is that contract enforced.
- `src/gui/BrowserSearchView.cpp:341-348`: `pressRow()` samples the same state
  (`const bool left = QGuiApplication::mouseButtons() & Qt::LeftButton;` at line 343),
  calls `dragOut(this, kind, path, icon)` at line 345 (which returns immediately for a
  non-left press per the guard above), and additionally left-gates the preview at
  line 347 (`if (left && ...) { m_actions->preview(path, kind); }`), so a right press
  neither drags nor previews.
- Both views named in the finding funnel into this one path and are covered by the
  single guard: results `itemPressed` at `src/gui/BrowserSearchView.cpp:331-333` and
  gallery `itemPressed` at `src/gui/BrowserSearchView.cpp:334-336` both call `pressRow()`.
  `dragOut` has exactly one caller (`src/gui/BrowserSearchView.cpp:345`, verified by
  searching for `dragOut` across the worktree this session).
- The context-menu path the finding worried about is separate and unaffected:
  `Qt::CustomContextMenu` policy at `src/gui/BrowserSearchView.cpp:185` (results) and
  `:197` (gallery), with `customContextMenuRequested` handlers at `:319-324` (results,
  `showRowMenu`) and `:325-330` (gallery). Because `dragOut()` returns synchronously
  for a right press, nothing blocks before these handlers can run.

Line numbers differ slightly from the scout's reading (the guard is at
`BrowserResults.cpp:147`, not `:143`, after `isMissing` drift) but the code is verbatim
the guard the scout cited.

No product code changed and no test was added. A "fix" at the `pressRow` call site
(e.g. an early return when `!left`) would be a non-functional clarity change: the
behaviour is already correct, and a regression test for it could not fail without the
change (it could only fail if the `BrowserResults.cpp:147` guard itself were removed,
which is not this finding). `submit_check.py` treats this verdict as a claim-only
closure (verdict FALSE-POSITIVE with no `src/`/`include/` change).

## Verification evidence

Sanity-run of the existing sibling tests covering drag payload, menus/preview and
result rows (no test covers button filtering; none was added, see above):

| Stage | Exact command | Exit |
| --- | --- | ---: |
| Build sibling test targets (cwd: worktree) `cmake --build build -j4 --target BrowserDragUrlTest LibraryMenusTest BrowserSearchRowsTest > /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-343.r1/logs/build-1.log 2>&1; echo EXIT=$?` | `cmake --build build -j4 --target BrowserDragUrlTest LibraryMenusTest BrowserSearchRowsTest` | 0 |
| Sibling ctest family (cwd: `build/tests`) `ctest -R 'BrowserDragUrlTest\|LibraryMenusTest\|BrowserSearchRowsTest' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-343.r1/logs/test-2.log 2>&1; echo EXIT=$?` | `ctest -R 'BrowserDragUrlTest\|LibraryMenusTest\|BrowserSearchRowsTest' --output-on-failure` | 0 |
| Gates `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-343 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-343.r1/logs/feature-check-1.log 2>&1; echo EXIT=$?` | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 |

The sibling run executed and passed 3/3 tests (`LibraryMenusTest`, `BrowserSearchRowsTest`,
`BrowserDragUrlTest`, 100% passed in `test-2.log`). An earlier `ctest` attempt before
building the targets (`test-1.log`) reported the three executables Not Run with exit 8;
that was a missing-binary state, resolved by the build above, and is not a test failure.
`feature_check.py` printed PASS on all gates (`feature-check-1.log`).

## Other findings

- `pressRow()` polls global `QGuiApplication::mouseButtons()` state rather than the
  event's button (`itemPressed` carries no button). A chorded left+right press would
  still see LeftButton set, but the first left press already entered the blocking drag,
  so that sequence is practically unreachable. Not changed here; recorded only.

## Self-check

- Regression test fails without the fix / passes with it: not applicable. Verdict is
  FALSE-POSITIVE with no product change to revert; no test was added (claim-only closure).
  The existing sibling family (`BrowserDragUrlTest|LibraryMenusTest|BrowserSearchRowsTest`)
  was built and run: exit 0, 3/3 passed (`test-2.log`).
- Determinism: no new test, no sleeps/timing/races introduced; the sanity ctest run uses
  no timing-dependent assertions of ours.
- Cause and completeness: no change made. Every caller/sibling was checked this session:
  both `itemPressed` connects (results `:331`, gallery `:334`) funnel into `pressRow()`;
  `dragOut`'s sole caller is `BrowserSearchView.cpp:345`; both `customContextMenuRequested`
  handlers (`:319`, `:325`) and both `Qt::CustomContextMenu` policies (`:185`, `:197`)
  were read and are unaffected because the guard returns before any drag is constructed.
- No collateral damage: no code changed, so old projects/saved data load exactly as before
  and no limit or check was added that could affect other callers.
- FALSE-POSITIVE evidence: `src/gui/BrowserResults.cpp:147` returns before constructing
  `StringPairDrag` (`:148`) for any non-left press; contract at
  `include/BrowserResults.h:62-64`; preview left-gated at
  `src/gui/BrowserSearchView.cpp:347`.
- Realtime/undo/commands: nothing added; no audio-thread, undo or command surface touched.

## Files in the commit

- `docs/qwen-fixes-2026-10/cluster-new-p12-343.md` (this report; no product or test changes)
