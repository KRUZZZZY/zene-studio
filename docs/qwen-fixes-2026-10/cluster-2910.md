FIXED

# Cluster 2910 — A refused duplicate can overwrite the range clipboard

## Verdict evidence (REAL)

- `src/core/ControlCommandsRange.cpp` `duplicateRange` (before the fix, lines 349-355) called
  `copyRange({})` first. `copyRange` (lines 296-315) clears the file-local clipboard
  (`g_clipboard.clear()`, line 300) and replaces it, only after its own no-range check.
- `beginEdit` (lines 105-123) is what refuses a locked track: it returns `lockedOut` (lines
  114-118) before any undo checkpoint. The registry's earlier lock check
  (`ControlRegistry.cpp:484`, `EditLocks::refuses` in `src/core/EditLocks.cpp:205-216`) reads
  only the track/clip ids named in the call's args, and `range.duplicate` names none, so the
  handler really does run and really does copy before refusing — exactly as the finding says.
- RED reproduced it: after copying one clip, locking the track and calling `range.duplicate`
  over a three-clip range, `range.get` reported clipboard 3 instead of 1
  (`tests/src/core/RangeEditsTest.cpp:211`, `logs/test-1.log`, EXIT=8).

## The fix

`src/core/ControlCommandsRange.cpp:349-365` — `duplicateRange` now saves `g_clipboard` and
`g_clipboardLength` (the process-local statics at lines 68-69) before calling `copyRange`,
and restores both when `beginEdit` refuses. On success nothing changes: the clipboard still
ends up holding the duplicated range (so `pasteAt` and a later `range.paste` behave as
before), the range still moves onto the copy, and the edit is still the one `beginEdit`
checkpoint. No command, schema or saved format was touched.

Siblings checked, all consistent and unchanged:

- `copyRange` standalone (lines 296-315): refuses on no range *before* clearing, and an
  explicit copy replacing the clipboard is its purpose; a locked track does not block a
  read-only copy.
- `pasteRange` (lines 339-347): checks the clipboard is non-empty, then `beginEdit`, and
  never writes the clipboard.
- `consolidateRange` (line 374): invokes `clip.consolidate` per track; no clipboard.
- The GUI Duplicate menu item (`src/gui/MenuBarExtras.cpp:141`) invokes `range.duplicate`,
  so it inherits the fix with no GUI change.

## Regression test

`tests/src/core/RangeEditsTest.cpp::refusedDuplicateKeepsTheClipboard` (lines 198-214,
existing file, already registered). It splits the fixture clip, copies the middle bar
(clipboard = 1 clip), widens the range to three clips, locks the track, calls
`range.duplicate` (refused), unlocks, then asserts the clipboard is still 1 clip and that
pasting it at 5 bars yields exactly the original one-bar clip at 5-6 bars. The lock is
cleared immediately after the refused call, before any assertion, so a failure cannot leak
the lock into later cases.

| path | covered |
| --- | --- |
| normal | existing `copyPasteAndDuplicate` (copy, paste, duplicate, undo); the new case also pastes successfully after the refusal |
| failure | locked-track duplicate refused (`ControlErrorKind::Refused`), clipboard preserved, clips unchanged |
| exhaustion | none: the clipboard is an unbounded vector of one range's clips; no limit added |
| reconfiguration | no-range refusal already preserved the clipboard (`copyRange` checks before clearing) and is untouched; `withoutARangeTheEditsAreRefused` still passes |
| audio thread | control-thread handler only; the saved clipboard copy is a refcounted-string vector copy on the control thread, nothing added to process/render code |
| platforms | Qt Core only (`EditLocks::instance().setTrackLocked`), no Qt-6-only API |

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/2910.r1/logs/`)

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target RangeEditsTest -j4` | `build-1.log` | 0 |
| 2 | `ctest -R RangeEditsTest --output-on-failure` (from `build/tests`) RED: `refusedDuplicateKeepsTheClipboard` Actual clipboard 3 / Expected 1 at `RangeEditsTest.cpp:211` | `test-1.log` | 8 |
| 3 | `cmake --build build --target zene RangeEditsTest -j4` | `build-2.log` | 0 |
| 4 | `ctest -R RangeEditsTest --output-on-failure` GREEN: Passed | `test-2.log` | 0 |

Step 4b (prove the test catches the bug):

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 5 | `git diff -- src/core/ControlCommandsRange.cpp > logs/fix.patch` | `fix.patch` | 0 |
| 6 | `git apply -R logs/fix.patch` | | 0 |
| 7 | `cmake --build build --target RangeEditsTest -j4` | `build-3.log` | 0 |
| 8 | `ctest -R RangeEditsTest --output-on-failure` REVERTED: same assertion, Actual 3 / Expected 1 | `test-3.log` | 8 |
| 9 | `git apply logs/fix.patch` | | 0 |
| 10 | `cmake --build build --target zene RangeEditsTest -j4` | `build-4.log` | 0 |
| 11 | `ctest -R RangeEditsTest --output-on-failure` RESTORED: Passed | `test-4.log` | 0 |

Related family and gates:

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 12 | `cmake --build build --target ArrangementModesTest -j4` | `build-5.log` | 0 |
| 13 | `ctest -R '^(RangeEditsTest\|ArrangementModesTest)$' --output-on-failure` | `test-5.log` | 0 |
| 14 | `python3 .../feature_check.py <worktree>` — all rows PASS, `RESULT: PASS` | `gates-1.log` | 0 |
| 15 | `python3 .../submit_check.py <worktree> 2910` before committing (expected FAILs: no commit/report yet); re-run after the commit | `submit-1.log` | 1 |
| 16 | `python3 .../submit_check.py <worktree> 2910` after committing — `RESULT: PASS - submit` | `submit-2.log` | 0 |

## Self-check

1. *Regression test fails without the fix and passes with it (exit codes).* RED (test added,
   product unchanged): `ctest -R RangeEditsTest` EXIT=8, failing at the clipboard assertion
   (`logs/test-1.log`). GREEN: EXIT=0 (`logs/test-2.log`). Step 4b repeats this with the
   product change reversed (`git apply -R logs/fix.patch`, EXIT=8, `logs/test-3.log`) and
   restored (`git apply`, EXIT=0, `logs/test-4.log`); both red runs reach the reported
   assertion, not a build error.
2. *Deterministic: no wall-clock timing, sleeps or races.* The test drives everything through
   `ControlRegistry::invoke` with fixed tick values (Bar=192, positions 0/3/5 bars) and sets
   the lock directly via `EditLocks::instance().setTrackLocked` — the seam `beginEdit`
   itself consults (`ControlCommandsRange.cpp:85-95`). No threads, clocks or sleeps.
3. *Fix at the cause, complete, siblings consistent.* The cause is the ordering inside
   `duplicateRange`: the clipboard is replaced before the lock refusal. The fix preserves and
   restores the clipboard on that refusal (`ControlCommandsRange.cpp:354-365`). Every other
   user of the clipboard was checked: `copyRange` (refuses before clearing; explicit copy is
   meant to replace), `pasteRange` (never writes it), `consolidateRange` (no clipboard), and
   the GUI menu entry that invokes `range.duplicate`. No other path writes `g_clipboard`.
4. *No collateral damage.* No saved data, schema or command changed: `g_clipboard` and
   `g_clipboardLength` are unsaved process-local statics, so old projects load exactly as
   before (feature gate `no-upstream-regression` PASS). No new limit or check was added —
   the refusal conditions (no range, locked track) are byte-for-byte the ones `copyRange`
   and `beginEdit` already applied; only the clipboard side effect of a refusal is undone.
   Success-path behaviour (clipboard content, range move, one undo checkpoint) is unchanged
   and still covered by `copyPasteAndDuplicate`.
5. *ALREADY-FIXED / FALSE-POSITIVE evidence.* Not applicable: the verdict is FIXED on a real
   bug, evidenced by the pre-fix code cited above and the RED run.
6. *Realtime / undo.* Nothing on the audio thread changed; the handler runs on the control
   thread. `beginEdit` is untouched, so a refused duplicate still checkpoints nothing and a
   successful one is still one undo step. No control command was added (the
   ControlCommandsSnapshot canary is unmoved; gates PASS).
7. *Sibling commands named by submit_check* (`arrangement.fit_tracks`, `arrangement.get_state`,
   `arrangement.modes`, `arrangement.modifier_tools`, `arrangement.navigator`,
   `arrangement.next_transient`, `arrangement.nudge`, `arrangement.ruler_lanes`,
   `arrangement.scroll`, `arrangement.select_clip`, `arrangement.set_tool`,
   `arrangement.zoom`, `arrangement.zoom_back`, `arrangement.zoom_forward`,
   `arrangement.zoom_toggle`): none is affected. The clipboard is an anonymous-namespace
   static of `ControlCommandsRange.cpp` (lines 68-69) that only `copyRange` writes (lines
   300, 310, 313), so no handler in another file can touch it; `arrangement.modes`, the one
   listed command registered in this file (line 494, handler `setModes` lines 469-481), only
   reads/writes the arranger `Modes` and never touches tracks, clips or the clipboard. The
   remaining listed commands are view/selection/tool state defined outside this file and do
   not call `copyRange`, `duplicateRange` or `pasteAt`.

## Other findings

None.
