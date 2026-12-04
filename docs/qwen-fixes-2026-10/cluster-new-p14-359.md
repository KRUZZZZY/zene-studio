FIXED

# cluster new-p14-359 - the accessible-value decision leaves the deferred flag set

Worktree `kads-new-p14-359`, branch `bugs/qwen-new-p14-359`, base `8e48d6bd35`. Every exit code below was read
from a file in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-359.r1/logs/` (round 1, `LOGS1`) or
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-359.r2/logs/` (round 2, `LOGS2`).

## Round 2: the visual proof, replaced

Round 1 attached a `window.screenshot` of the mixer with the master fader moved, which shows a value control but
not the pending flag this fix changes; the driver itself said the announcement is not rendered offscreen. That
proof is withdrawn. Round 2 attaches the state the finding is about, drawn by executing the decision itself:

- `LOGS2/proof/before-fix/value-announcement-pending-state.png` (sha256
  `22ad51fd469b69f6004a4695e40ff46c8c7fb9c39a965beb037a180c19f75b6f`) - product hunk reverted: step 1
  `B/A settling true -> Defer, pending after true`, step 2 `C/A settling false -> Announce, pending after true`.
- `LOGS2/proof/after-fix/value-announcement-pending-state.png` (sha256
  `aeecdcbbd720cdea36cd71fe5222007185c276730deb18a0c24664c8d3fc88a0`) - with the fix: the same two steps, step 2
  `Announce, pending after false`.

Both pictures are produced by `window.screenshot` from a test that drives the real `valueChangeAction()`
(`tests/src/gui/MainWindowTest.cpp:190`, `theAnnouncementDecisionLeavesNothingPending`), records what the helper
really returned and left (`recordAnnouncementDecision`, `:131`), and only then asserts. The record is drawn
*before* the assertion, so a run without the fix still keeps its picture. The two images are the same window, same
steps, same code path; the only difference between them is the line the fix adds.

Two earlier attempts at the capture are on record and shaped this: `LOGS2/test-1-green-capture.log` **EXIT=8** -
the record first lived in `ItemListPanelTest`, which runs headless (`Engine::init(true)`), and
`window.screenshot` refuses there ("this instance has no main window", `ItemListPanelTest.cpp:149`). That is why
the record moved to `MainWindowTest`, which starts the real GUI and has the main window the command draws. The
first `MainWindowTest` capture then failed on a folder that did not exist yet
(`LOGS2/test-3-red-without-fix.log`, "the window could not be rendered to .../before-fix/..."); the helper now
creates it with `QDir().mkpath(dir)`, like `captureWindowShot` already does.

`Testing/`: `git status --porcelain` and `git status --ignored --porcelain` show no `Testing/` directory in the
worktree now (`!! build/`, `!! tests/__pycache__/` only). Nothing in either round created it; the tree is clean.

## Verdict: REAL, fixed

The finding's line is exactly the pre-fix `return ValueChangeAction::Announce;` of `valueChangeAction`
(`src/gui/ValueAnnouncementState.h:52` before this change; the fix adds a comment line above the function, so it is
`:55` now). The pre-fix function set `pending` on its `Defer` branch (`:49`) and cleared it on its `NoChange`
branch (`:44`), and returned `Announce` with the flag untouched - the state it returns disagreed with its own
output flag, as the finding describes.

How far the symptom reaches today, stated as the reviewer put it: the one production caller,
`ValueAnnouncer::noteChange` (`src/gui/AccessibleWidgets.cpp:90-93`), calls `announce()`, and `announce()` clears
`m_pending` itself (`:98`), so the defect is latent in the current caller - no user-visible announcement repeats
today. The finding's second fix option ("make the caller's required reset explicit in the API") was not taken,
because the flag is an output of the state function and should not depend on caller discipline; the helper now
leaves it consistent on every path, and the contract is documented on the declaration
(`src/gui/ValueAnnouncementState.h:40-41`).

## The fix

`src/gui/ValueAnnouncementState.h`:

```diff
+//! Decides what a changed value needs. Every returned action leaves @a pending saying what is still owed: true only
+//! while a deferred change waits for the settle timer, false once the value is its own announcement or is no change.
 inline ValueChangeAction valueChangeAction(const QString& value, const QString& said, bool settling, bool& pending)
@@
 		return ValueChangeAction::Defer;
 	}
+	pending = false;  // the announcement consumes the deferred change
 	return ValueChangeAction::Announce;
```

`ValueAnnouncer` behaves identically after the change (it ends with `pending == false` either way), so nothing
outside the bug moves. Two branches (CCN 3), under the limit of 10.

## Completeness - every caller and every sibling

- One production caller, `ValueAnnouncer::noteChange` (`src/gui/AccessibleWidgets.cpp:90-93`); `multi_grep` for
  `valueChangeAction` finds no other use in `src/`, `include/` or `plugins/`, plus the two tests.
- `ValueAnnouncer` has three owners, all through that one method: `ValueControl` (`:142`), `ComboControl` (`:200`)
  and `CanvasControl` (`:255`) - knobs, faders, LCD numbers, combos and the custom canvases.
- Siblings in the same file, checked and left alone: `announce()` (`:98-121`) keeps its own `m_pending = false`,
  still required for the timer path; the settle timeout lambda (`:77`) keeps its `if (m_pending)` guard, still
  correct because a pending value is always waiting for that timer. Nothing else reads `m_pending`.
- No declaration/definition pair: the function is `inline` in the header. Targets that include it were rebuilt:
  `zene` (the `AccessibleWidgets.cpp` object recompiled, binary relinked), `ItemListPanelTest`, `MainWindowTest`.

## Test matrix

| Path | Case and result |
|---|---|
| Normal | a change while not settling returns `Announce` and leaves `pending` false (record step 2, and the regression's first call) |
| Failure (the finding) | a deferred change followed by the settled value returns `Announce` and leaves `pending` false (regression's second pair, and `MainWindowTest`'s record) |
| Exhaustion | none reachable: two `QString` comparisons and three flag writes, no allocation, no size, no count |
| Reconfiguration | `Defer` followed by `Announce` is the reconfiguration path; the same two pairs cover it, and `NoChange` after `Defer` stays covered by `returningToLastAnnouncedValueCancelsPendingAnnouncement` |
| Audio thread | not on it: the helper runs from a widget paint event filter on the GUI thread; the change adds one `bool` assignment, no allocation, lock, wait, log or signal |
| Platform | header-only, Qt 5.15/Qt 6 and MSVC safe: `QString` comparison and `bool` assignment only; the record uses `QGridLayout`/`QLabel`/`QTest::qWaitForWindowExposed`, all Qt 5 and 6 |

Seam: the helper takes `bool& pending`, so the tests inject the settling and pending state directly. No timer, no
wall clock, no sleep, no thread.

## RED, GREEN and the patch-removal proof

Round 1, before any product change (LOGS1): build `EXIT=0`, then
`ctest -R '^ItemListPanelTest$' --output-on-failure` **EXIT=8** with
`FAIL! ItemListPanelTest::announcingASettledValueClearsThePendingFlag() '!pending' returned FALSE ... (ItemListPanelTest.cpp(567))`.
After the fix: `EXIT=0`, and the restored run with `KnobKeyboardTest` was 2/2 passed, `EXIT=0`.

Round 2 re-ran the removal proof with the record, because the product hunk is now committed (round 1 was made
against an uncommitted hunk), so the patch comes from the commit itself:

```text
git show c26e956d4b -- src/gui/ValueAnnouncementState.h > LOGS2/fix.patch; echo SHOW_EXIT=$?
SHOW_EXIT=0
git apply -R LOGS2/fix.patch; echo REVERSE_APPLY_EXIT=$?
REVERSE_APPLY_EXIT=0
cmake --build build --target zene ItemListPanelTest MainWindowTest -j4 > LOGS2/build-4.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ZENE_GUI_PROOF_DIR=LOGS2/proof/before-fix ctest -R '^(ItemListPanelTest|MainWindowTest)$' --output-on-failure > LOGS2/test-3-red-without-fix.log 2>&1; echo EXIT=$?
EXIT=8
git apply LOGS2/fix.patch; echo APPLY_EXIT=$?
APPLY_EXIT=0
cmake --build build --target zene ItemListPanelTest MainWindowTest KnobKeyboardTest -j4 > LOGS2/build-6.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ZENE_GUI_PROOF_DIR=LOGS2/proof/after-fix ctest -R '^(ItemListPanelTest|MainWindowTest|KnobKeyboardTest)$' --output-on-failure > LOGS2/test-5-green-restored.log 2>&1; echo EXIT=$?
EXIT=0
```

- `test-3-red-without-fix.log`: `FAIL! ItemListPanelTest::announcingASettledValueClearsThePendingFlag() '!pending' returned FALSE ... (ItemListPanelTest.cpp(567))` and the same assertion in
  `MainWindowTest::theAnnouncementDecisionLeavesNothingPending` (`MainWindowTest.cpp(204)`); 0/2 passed.
- `test-4-red-capture.log` (**EXIT=8**, `ctest -R '^MainWindowTest$'` with the proof folder after the `mkpath`
  fix) wrote the before-fix record and failed on the same assertion: that run is the source of the
  `pending after true` picture.
- `test-5-green-restored.log`: `100% tests passed out of 3` - `ItemListPanelTest`, `MainWindowTest`,
  `KnobKeyboardTest` - **EXIT=0**; it wrote the after-fix record.

## Gates

```text
python3 .../feature_check.py /home/.../kads-new-p14-359 > LOGS2/gates-1.log 2>&1; echo EXIT=$?
EXIT=0
```

`gates-1.log` (5 changed files): `PASS fork-sources`, `PASS all-sources-reproduce`, `PASS no-upstream-regression`,
`PASS check-namespace`, `PASS no-tautology`, `PASS doc-figures`, `PASS complexity`, `PASS file-length`,
`RESULT: PASS`.

## Registration

- `src/gui/ValueAnnouncementState.h` is already a fork file in `tests/fork-sources.txt:2363`; no new product file.
- Both inherited test files carry their reason in `tests/upstream-modifications.txt`:
  `tests/src/gui/ItemListPanelTest.cpp` (the regression) and `tests/src/gui/MainWindowTest.cpp` (the record). The
  file still ends with a newline.

## Self-check

Each ASK item of `submit_check.py`, answered:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Reverted: `LOGS2/test-3-red-without-fix.log` **EXIT=8**, `'!pending' returned FALSE` in both
   `ItemListPanelTest.cpp(567)` and `MainWindowTest.cpp(204)`. Restored: `LOGS2/test-5-green-restored.log`
   **EXIT=0**, 3/3 passed. Round 1's first red run (`LOGS1/test-1-red.log`, **EXIT=8**) is the same failure without
   any capture code in the picture.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."**
   The seam is the helper's signature: `valueChangeAction(value, said, settling, pending)` takes the settling flag
   and the pending flag by reference, so both tests inject "deferred" and "settled" directly. No timer, no
   `QTest::qWait`, no sleep, no thread, no wall clock. The record's only wait is `QTRY_VERIFY(QApplication::activeWindow() == &record)`
   for the screenshot's active-window target, outside the assertions.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."**
   One caller, three owners, one sibling path - listed under "Completeness" above; all consistent, and the caller's
   own reset is kept where it remains necessary (the timer path).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."**
   One `bool` write on a GUI-only path: no persistence, no file format, no command, no undo, no audio-thread code,
   so no saved project can see it. No limit or validation was added, so no caller can be newly rejected. The new
   test code writes nothing unless `ZENE_GUI_PROOF_DIR` is set, and its window is created and destroyed inside the
   test.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."**
   Not applicable: the verdict is FIXED (REAL), pre-fix code at `src/gui/ValueAnnouncementState.h:52`.

Also: no control command was added or changed (`ControlCommandsSnapshot` untouched); nothing runs on the audio
thread; no undo step, because no model, clip or project state is written.

## Other findings

- `src/gui/AccessibleWidgets.cpp:77` re-implements the announce decision inside the settle timeout lambda
  (`if (m_pending) { announce(); }`) instead of going through `noteChange()`. Consistent today, but a second path
  into the same decision that the helper cannot see. Not changed: outside this finding.
- `tests/src/gui/KnobKeyboardTest.cpp:270` builds with a deprecation warning for
  `QContextMenuEvent(Reason, const QPoint&)` (Qt 6). Pre-existing, unrelated.
- The record window is a test-side rendering of the decision, not a product surface: `ValueAnnouncer` has no
  rendered state (the announcement goes to the platform accessibility bridge, which the offscreen platform does
  not provide). The picture shows the flag the fix changes; it does not simulate an announcement event.
