FIXED

# cluster new-p14-359 - the accessible-value decision leaves the deferred flag set

Worktree `kads-new-p14-359`, branch `bugs/qwen-new-p14-359`, base `8e48d6bd35`. Every exit code below was read
this session from a file in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-359.r1/logs/`.

## Verdict: REAL, fixed

The finding's line is exactly the pre-fix `return ValueChangeAction::Announce;` of
`valueChangeAction` (`src/gui/ValueAnnouncementState.h:52` before this change; the fix adds two comment lines
above the function, so it is `:55` now). The pre-fix function set `pending` on its `Defer` branch (`:51`) and
cleared it on its `NoChange` branch (`:46`), and returned `Announce` with the flag untouched - so the state it
returns disagreed with its own output flag, exactly as the finding describes ("`pending` remains true after the
helper returns `Announce`").

How far the symptom reaches today, stated honestly: the one production caller is
`ValueAnnouncer::noteChange` (`src/gui/AccessibleWidgets.cpp:90-93`), which calls `announce()` on `Announce`,
and `announce()` clears `m_pending` itself (`:98`). `m_pending` is only ever set on the `Defer` branch, which
requires the settle timer to be active, and the timer's own handler (`:77`) goes through `announce()`. So no
sequence in today's `ValueAnnouncer` observes the stale flag: this is a latent contract defect at the cause, not
a user-visible repeat today. The finding's own second fix option - "make the caller's required reset explicit in
the API" - was not taken, because the flag is an output of the state function and should not depend on caller
discipline; the helper now leaves it consistent on every path, and the contract is documented on the declaration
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

Behaviour of `ValueAnnouncer` after the change is identical (it ends with `pending == false` either way), so no
behaviour outside the bug moves. The function has two branches (CCN 3) - under the limit of 10.

## Completeness - every caller and every sibling

- `valueChangeAction` has one production caller, `ValueAnnouncer::noteChange` (`src/gui/AccessibleWidgets.cpp:90-93`),
  and one test caller. `multi_grep` for `valueChangeAction` shows no other use in `src/`, `include/` or `plugins/`.
- `ValueAnnouncer` itself has three owners, all through that one method: `ValueControl` (`:142`), `ComboControl`
  (`:200`) and `CanvasControl` (`:255`), so the single fixed decision covers knobs, faders, LCD numbers, combos and
  the custom canvases.
- Its siblings in the same file, checked and left alone: `announce()` (`:98-121`) keeps its own `m_pending = false`
  - still required for the timer path, and now consistent with the helper; the settle timeout lambda (`:77`) keeps
  its `if (m_pending)` guard, which is still correct because a pending value is always waiting for that timer.
  Nothing in the class reads `m_pending` anywhere else.
- No declaration/definition pair to keep in step: the function is `inline` in the header, with no `.cpp`.
- Rebuilt every target that includes the header: `zene` (through `lmmsobjs`, the `AccessibleWidgets.cpp` object
  recompiled and the binary relinked) and `ItemListPanelTest`. No other translation unit includes it.

## Test matrix

| Path | Case and result |
|---|---|
| Normal | a value change while not settling returns `Announce` and leaves `pending` false (new test, first pair) |
| Failure (the finding) | a deferred change (`pending` true) followed by the settled value returns `Announce` and leaves `pending` false (new test, second pair) |
| Exhaustion | none reachable: the decision is two `QString` comparisons and three flag writes, no allocation, no size, no count |
| Reconfiguration | a `Defer` followed by `Announce` is the reconfiguration path (model swapped/value settled); covered by the same two pairs, and the sibling path `NoChange` after `Defer` stays covered by `returningToLastAnnouncedValueCancelsPendingAnnouncement` |
| Audio thread | not on it: the helper runs from a widget paint event filter on the GUI thread; the change adds one `bool` assignment, no allocation, lock, wait, log or signal |
| Platform | header-only, Qt 5.15/Qt 6 and MSVC safe: `QString` comparison and `bool` assignment only, no Qt-6-only API, no POSIX path |

Test seam: the helper takes `bool& pending` by reference, so the test injects the settled/deferred state
directly. No timer, no clock, no sleep, no policy change - the test is deterministic.

## RED, GREEN and the patch-removal proof

RED, before the product change (test only):

```text
cmake --build build --target ItemListPanelTest -j4 > LOGS/build-1.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R '^ItemListPanelTest$' --output-on-failure > LOGS/test-1-red.log 2>&1; echo EXIT=$?
EXIT=8
```

`test-1-red.log`: `FAIL!  : ItemListPanelTest::announcingASettledValueClearsThePendingFlag() '!pending' returned
FALSE. (the announcement consumes the deferred change, so nothing stale may stay pending) Loc:
[../../tests/src/gui/ItemListPanelTest.cpp(567)]`, `Totals: 24 passed, 1 failed, 0 skipped`.

GREEN, after the fix:

```text
cmake --build build --target zene ItemListPanelTest -j4 > LOGS/build-2.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R '^ItemListPanelTest$' --output-on-failure > LOGS/test-2-green.log 2>&1; echo EXIT=$?
EXIT=0
```

`build-2.log` shows `Building CXX object src/CMakeFiles/lmmsobjs.dir/gui/AccessibleWidgets.cpp.o` and
`Linking CXX executable ../zene`, so the header change reached the application too.

Step 4b, product hunk reverted and restored:

```text
git diff -- src/gui/ValueAnnouncementState.h > LOGS/fix.patch; echo DIFF_EXIT=$?
DIFF_EXIT=0
git apply -R LOGS/fix.patch; echo REVERSE_APPLY_EXIT=$?
REVERSE_APPLY_EXIT=0
cmake --build build --target zene ItemListPanelTest -j4 > LOGS/build-3.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R '^ItemListPanelTest$' --output-on-failure > LOGS/test-3-red-without-fix.log 2>&1; echo EXIT=$?
EXIT=8
git apply LOGS/fix.patch; echo APPLY_EXIT=$?
APPLY_EXIT=0
cmake --build build --target zene ItemListPanelTest KnobKeyboardTest -j4 > LOGS/build-4.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R '^(ItemListPanelTest|KnobKeyboardTest)$' --output-on-failure > LOGS/test-4-green-restored.log 2>&1; echo EXIT=$?
EXIT=0
```

`test-3-red-without-fix.log` fails the same assertion at the same line; `test-4-green-restored.log` is
`100% tests passed out of 2` (`ItemListPanelTest`, and `KnobKeyboardTest` - the knob/fader/LCD/combo accessibility
suite that drives the same `ValueAnnouncer` owners - both passed). Only the product hunk was reverted for this
proof; the test file was never touched by the patch.

## Gates

```text
python3 .../feature_check.py /home/.../kads-new-p14-359 > LOGS/gates-1.log 2>&1; echo EXIT=$?   (2 changed files)
EXIT=0
python3 .../feature_check.py /home/.../kads-new-p14-359 > LOGS/gates-2.log 2>&1; echo EXIT=$?   (3 changed files, after the registration line)
EXIT=0
```

`gates-2.log`: `PASS fork-sources`, `PASS all-sources-reproduce`, `PASS no-upstream-regression`,
`PASS check-namespace`, `PASS no-tautology`, `PASS doc-figures`, `PASS complexity`, `PASS file-length`,
`RESULT: PASS`.

## GUI harness

```text
cd /home/.../kads-new-p14-359 && QT_QPA_PLATFORM=offscreen python3 LOGS/gui-value-announcement-driver.py build/zene LOGS/proof > LOGS/gui-harness-5.log 2>&1; echo EXIT=$?
EXIT=0
```

The driver starts the real `zene` binary through `tests/control_socket_harness.py`, shows the mixer, moves the
master channel's fader with `mixer.adjust` (the fader is a `ValueControl`, so its `ValueAnnouncer` is the one owner
of the flag), reads `window.accessibility_report` (the product audit that reads the same value text the announcer
compares; `"value":0` problems) and captures the product's own `window.screenshot`. All six checks held; the log
records `master volume: before=1 after=0.10000000149011612`.
Screenshot: `LOGS/proof/value-announcement-master-fader.png`, sha256
`718651fc78aec3274f786eef8d16c79037a4a0e6f8cacf98e85061b4e53db8d9`. I opened it: it is the mixer view at
1600x1000 with the Master strip and the fader sitting at the -20 dB position the drive left it in.

What that picture does not show: the announcement itself. `QAccessible::isActive()` is false under the offscreen
platform (no accessibility bridge), so `ValueAnnouncer::noteChange`'s event cannot be raised here - the same
limitation the previous cluster recorded (`docs/qwen-fixes-2026-10/cluster-new-p10-468.md`, "the configured Qt
offscreen platform reports `QAccessible::isActive() == false`"). The flag transition is therefore proven by the
unit regression, not by the image.

## Registration

- `src/gui/ValueAnnouncementState.h` is already a fork file in `tests/fork-sources.txt:2363`; no new product file.
- `tests/src/gui/ItemListPanelTest.cpp` is inherited, so the change is registered in
  `tests/upstream-modifications.txt` (last line, file still ends with a newline).

## Self-check

`submit_check.py <worktree> new-p14-359` (`LOGS/submit-1.log`): every mechanical item PASS - commits on the
branch, working tree clean, report, tests added or changed, gates - `RESULT: PASS - submit`, EXIT=0. Each ASK
item, answered:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Reverted: `test-3-red-without-fix.log` **EXIT=8**, `FAIL! ... '!pending' returned FALSE ... (ItemListPanelTest.cpp(567))`.
   Restored: `test-4-green-restored.log` **EXIT=0**, 2/2 tests passed. The first red run before any product change
   (`test-1-red.log`, **EXIT=8**) is the same failure, and the green run at the committed state
   (`test-5-green-final.log`, **EXIT=0**) passes with `1/1 Test #489: ItemListPanelTest ... Passed`.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."**
   The seam is the helper's own signature: `valueChangeAction(value, said, settling, pending)` takes the settling
   flag and the pending flag by value/reference, so the test injects "deferred" and "settled" directly. No timer,
   no `QTest::qWait`, no sleep, no thread, no wall clock.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."**
   One caller (`AccessibleWidgets.cpp:90-93`), three owners of `ValueAnnouncer` (value controls, combos, canvases),
   one sibling path (`announce()` at `:98`, the settle handler at `:77`) - listed under "Completeness" above and all
   consistent: `pending` now says exactly what is still owed after every return, and the caller's own reset is kept
   where it is still necessary (the timer path).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."**
   The change is one `bool` write on a GUI-only path: no persistence, no file format, no command, no undo, no
   audio-thread code, so no saved project can see it and old projects load as before. No limit or validation was
   added at all, so no caller can be newly rejected.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."**
   Not applicable: the verdict is FIXED (REAL), and the pre-fix code is cited above
   (`src/gui/ValueAnnouncementState.h:52` before the change).

Also: no control command was added or changed (the `ControlCommandsSnapshot` canary is untouched); nothing runs on
the audio thread; there is no undo step because no model, clip or project state is written.

## Other findings

- `src/gui/AccessibleWidgets.cpp:77` re-implements the announce decision inside the settle timeout lambda
  (`if (m_pending) { announce(); }`) instead of going through `noteChange()`. It is consistent today, but it is a
  second path into the same decision that the helper cannot see. Not changed here: out of this finding's scope.
- `tests/src/gui/KnobKeyboardTest.cpp:270` builds with a deprecation warning for the
  `QContextMenuEvent(Reason, const QPoint&)` constructor (Qt 6). Pre-existing, unrelated to this change; left as is.
- Observation, not investigated: in the GUI capture the mixer's Master strip shows `0` as its numeric readout
  before and after the drive moved the model to 0.1, while the fader handle does move. I did not determine what that
  readout is bound to, so I make no claim about it.
