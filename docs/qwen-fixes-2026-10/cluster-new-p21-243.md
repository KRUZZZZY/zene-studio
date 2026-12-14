FIXED

# new-p21-243: MidiClockMenu rebuildSourceItems deleteLaters menu-child actions before the event loop runs

## Verdict and scope

REAL in its load-bearing half, FIXED. One sub-claim in the finding is disproven and is not
relied on below (see "Double-free sub-claim" - destroying the parent first does not
double-free in Qt, verified by probe this session). The stale-group half is real and proven
by the regression test: the old code removed each retired action from the submenu's action
list but left it in the persistent exclusive `QActionGroup` (`items.sources`) and as a child
of the submenu until the event loop honoured its `deleteLater()`. Two rebuilds before that
turn therefore left 6 actions in the group for a 2-entry menu (RED run below).

Fix (`src/gui/MidiClockMenu.cpp:178-190`, in `rebuildSourceItems`): after
`items.source->removeAction(item)` the retiree is now synchronously detached -
`items.sources->removeAction(item)` and `item->setParent(nullptr)` - and only then
`item->deleteLater()`, so deferred deletion is the reaping step, not the detachment step.
Deletion stays deferred (not `delete`), so no action is destroyed inside a signal it might
still be emitting from; the rebuild's only trigger is `QMenu::aboutToShow` of the source
submenu (`src/gui/MidiClockMenu.cpp:252`), never a retiring action's own `triggered`.

## Double-free sub-claim (disproven, narrowed verdict reason)

The finding predicted a double free if the menu/parent is destroyed before the pending
deferred deletes run. Minimal Qt 6 probe this session (parent owns child, child
`deleteLater()`, `delete parent`, then `QCoreApplication::processEvents()`): printed
"parent deleted" / "survived", exit 0 (`logs/probe-run.log`, RUN_EXIT=0). Qt discards the
DeferredDelete for an object already destroyed via its parent, so that path does not crash
and is not claimed here. The fix still reparents to `nullptr` before `deleteLater()`, so the
retirees' lifetime no longer depends on the submenu at all - but the defect fixed and tested
is the synchronous group/child staleness, which is observable without any crash.

A second probe (`logs/probe2-run.log`, RUN_EXIT=0) pinned the ownership facts the fix relies
on: `QMenu::addAction` parents the action to the menu; `QActionGroup::addAction` does not
reparent it (parent stays the menu) but records group membership; `QMenu::removeAction`
leaves both parent and group membership intact; `QActionGroup::removeAction` clears group
membership (`actionGroup()==nullptr`) but leaves the parent as the menu. Hence both
detachment steps are needed; neither alone suffices.

## Test matrix

- Normal path: existing slots unchanged and passing in the same binary
  (`theSourceSubmenuDrivesTheSameCommand`,
  `theSourceSubmenuOffersOnlyNamesTheCommandAccepts`, `choosingASourceRefreshesTheLine` -
  choosing a source still drives exactly one `clock.slave_set`, mode untouched).
- Failure / exhaustion path (the bug): `rebuildRetiresOldSourceActionsSynchronously`
  (`tests/src/gui/MidiClockMenuTest.cpp:577-618`) - two `aboutToShow` rebuilds with NO
  event-loop turn between (the absence of a turn is the deterministic condition, no sleeps
  or wall clock anywhere). Without the fix the group holds 6 actions for a 2-entry menu;
  with it 2, retirees have `parent()==nullptr`, `actionGroup()==nullptr`, are absent from
  `group->actions()`, and are reaped by a dispatched DeferredDelete
  (`QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` - Qt documents
  that `processEvents()` alone does not deliver DeferredDelete; an earlier draft of this
  test that used `processEvents()` failed on that reap assertion and was corrected, see
  test-2-green.log, EXIT=8, superseded by test-3/test-5).
- Reconfiguration path: the device-list-driven rebuild is covered by the pre-existing
  `theSourceSubmenuOffersOnlyNamesTheCommandAccepts` slot (still passing); the new slot
  additionally uses the `DeviceListReply` seam with one holdable port ("PortA").
- Audio-thread constraints: GUI-thread menu code only; nothing on any realtime path was
  touched, nothing allocated/freed/locked/logged there. No command added or changed, so no
  ControlCommandsSnapshot movement and undo is untouched (a source choice is still the
  same single `clock.slave_set` recorded step, as before).
- Platform/build: `QActionGroup::removeAction`, `QObject::setParent`, `deleteLater` are
  Qt 5/6-common API (Qt 6.12 docs read this session via qtdocs: `QObject::deleteLater`,
  `QActionGroup::removeAction`); no header changed, so no wider rebuild obligation.
  Local TSan does not run on this box (stated per rules); the change is single-threaded
  GUI-object bookkeeping and `deleteLater` retains its documented thread-safe,
  loop-delivered semantics, so no new race is introduced - the reparenting strictly
  removes the retirees' dependence on the submenu's lifetime.

## Evidence (file:line)

- `src/gui/MidiClockMenu.cpp:173-196` - `rebuildSourceItems`; fix at `:187-189`
  (`items.sources->removeAction(item); item->setParent(nullptr); item->deleteLater();`),
  group created once at `:222` (`new QActionGroup(source)`, `setExclusive(true)` at
  `:224`) and therefore persistent across rebuilds - the stale-membership carrier.
- `src/gui/MidiClockMenu.cpp:113-131` - `addSourceItem` adds every entry to that same
  group (`:128`) and checks it (`:129`); a stale checked retiree in the group competes
  with the live entry until reaped.
- `src/gui/MidiClockMenu.cpp:252` - the rebuild runs on the source submenu's own
  `aboutToShow`; `:253` runs it once at construction.
- `tests/src/gui/MidiClockMenuTest.cpp:577-618` - the regression slot (above);
  `:187-202` (`retiredLines`) counts still-in-group / parent-null / group-null over the
  retired QPointers, `:209-227` computes the observed membership text from the live
  objects at capture time and `:233-254` renders it beside the submenu.
- Registration: `src/gui/MidiClockMenu.cpp` and the test already appear in
  `tests/fork-sources.txt` (lines 2483 and 3726 at base); no new file, so no list change.
  `feature_check` PASS below confirms.

## Siblings inspected (no change - each already drops its container synchronously, or has no persistent group)

- `src/gui/RenderPresetMenu.cpp:135-152` - `clearMenu` deleteLaters the old group children
  and `addApplyItems` creates a fresh `QActionGroup` per rebuild; no persistent group
  survives into the next generation.
- `src/gui/LayoutMenu.cpp:46-54` (`clearRebuiltMenu`), `src/gui/ChainPresetMenu.cpp:105-112`,
  `src/gui/RecordingRecoveryMenu.cpp:93-100` - same remove+`deleteLater` shape but no
  `QActionGroup` at all; nothing else holds the retirees.
- `src/gui/SessionGridView.cpp:197-228`, `src/gui/TakeLanesPanel.cpp:340-346`,
  `src/gui/TaskIndicator.cpp:150-162` - `deleteLater` widgets, but each clears its own
  member list synchronously (`m_cells.clear()` etc. / `m_auditions.clear()` /
  `m_live.clear()`), so no stale reference survives to the next rebuild. MidiClockMenu was
  the odd one out: its only container besides the menu list was the group, left stale.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-243.r1/logs; ctest run from build/tests)

RED (test written first, product untouched):

- `cmake --build build --target MidiClockMenuTest -j4 > build-1.log 2>&1` EXIT=0
- `ctest -R MidiClockMenuTest --output-on-failure > test-1-red.log 2>&1` EXIT=8 -
  `FAIL! rebuildRetiresOldSourceActionsSynchronously() Actual (group->actions().size()): 6
  Expected (2)` at MidiClockMenuTest.cpp:520; all other slots passed.

GREEN:

- `cmake --build build --target MidiClockMenuTest -j4 > build-2.log 2>&1` EXIT=0
- `ctest -R MidiClockMenuTest --output-on-failure > test-2-green.log 2>&1` EXIT=8 -
  SUPERSEDED draft: main assertions passed, only the final reap used `processEvents()`,
  which does not deliver DeferredDelete (probe3-run.log: after `processEvents()` both a
  reparented and a still-child orphan were still alive; after
  `sendPostedEvents(..., DeferredDelete)` both were gone). Test corrected to dispatch
  DeferredDelete explicitly; product code unchanged by this step.
- `cmake --build build --target MidiClockMenuTest -j4 > build-3.log 2>&1` EXIT=0
- `ZENE_MIDI_CLOCK_SHOT_DIR=<log folder>/shots ctest -R MidiClockMenuTest --output-on-failure > test-3-green.log 2>&1` EXIT=0 (1/1 passed)

Proof the test catches the bug (procedure 4b), product file only:

- `git diff -- src/gui/MidiClockMenu.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0
- `cmake --build build --target MidiClockMenuTest -j4 > build-4-red-proof.log 2>&1` EXIT=0
- `ctest -R MidiClockMenuTest --output-on-failure > test-4-red-proof.log 2>&1` EXIT=8 -
  same FAIL (group size 6 vs 2, MidiClockMenuTest.cpp:522)
- `git apply logs/fix.patch` EXIT=0
- `cmake --build build --target MidiClockMenuTest -j4 > build-5-green-proof.log 2>&1` EXIT=0
- `ZENE_MIDI_CLOCK_SHOT_DIR=<log folder>/shots ctest -R MidiClockMenuTest --output-on-failure > test-5-green-proof.log 2>&1` EXIT=0 (1/1 passed)

Main binary and gates:

- `cmake --build build --target zene -j4 > build-6-zene.log 2>&1` EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > feature-check-1.log 2>&1` EXIT=0 - RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS)

## Screenshot (GUI evidence)

Round 1's menu-only screenshot (`clock-source-rebuilt.png`) was sent back as
test-proves-nothing, correctly: both implementations render the same two visible entries,
so it did not show the changed action-group state; it is demoted and no longer used as
evidence. Superseded by a membership panel captured from the same real rebuild sequence,
extended at the diagnostic checkpoint with the retired parent/actionGroup counts. The
changed entry point is the Clock Source submenu (`src/gui/MidiClockMenu.cpp:252`). No
control-socket command opens menus (searched `menu.open`/`menu.trigger`/`ui.menu` in
`src/core/*.cpp` in round 1 - no such command), so the harness is the QtTest itself
driving the widget: the slot emits the submenu's own `aboutToShow` twice (the real
rebuild trigger), then `saveRebuildShot`
(`tests/src/gui/MidiClockMenuTest.cpp:233-254`) grabs the rendered submenu beside lines
computed at capture time from the live submenu, group and retired actions
(`rebuildMembershipText` `:209-227` plus `retiredLines` `:187-202`, which counts
still-in-group, `parent()==nullptr` and `actionGroup()==nullptr` over the retired
QPointer list) - nothing in the text is hard-coded. The capture runs BEFORE any of the
slot's QCOMPARE/QVERIFY assertions (`:600`, assertions from `:603`), so a
reverted-product run records the stale state in the identical shot shape. Product fix
(`src/gui/MidiClockMenu.cpp:187-189`) and existing assertions are untouched this round
(`git diff HEAD -- src/gui/MidiClockMenu.cpp` is empty, verified this session).

- GREEN (fix applied): `logs/shots-green/clock-source-group-rebuilt.png` sha256
  `4c0e9d30f37275367b39ba316965d73865b961689b7b7a51e1284d16d3a6d821` - opened and checked
  this session: submenu pixmap (Any Input checked, PortA) plus
  "submenu actions: 2 [Any Input, PortA]" / "group actions: 2 [Any Input, PortA]" /
  "checked in group: [Any Input]" / "retired gen1 still in group: 0 of 2" /
  "retired gen1 parent==nullptr: 2 of 2" / "retired gen1 actionGroup==nullptr: 2 of 2".
- RED (only the MidiClockMenu.cpp patch reverse-applied, see diagnostic commands below):
  `logs/shots-red/clock-source-group-rebuilt.png` sha256
  `3264ec4fc064f611422c7f66f9190c8d64ea4e9860f8998e212e028e93f7ab13` - opened and checked:
  IDENTICAL submenu pixmap (Any Input checked, PortA) plus "submenu actions: 2 [...]" /
  "group actions: 6 [Any Input, PortA, Any Input, PortA, Any Input, PortA]" /
  "checked in group: [Any Input]" / "retired gen1 still in group: 2 of 2" /
  "retired gen1 parent==nullptr: 0 of 2" / "retired gen1 actionGroup==nullptr: 0 of 2".
  The pair isolates exactly the changed behaviour - synchronous group membership and
  detachment - which the menu rendering alone cannot show.

### Round-2 commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-243.r2/logs; ctest from build/tests)

The round-1 product fix is already committed (`b445a2ebd1`), so the 4b patch was taken
against its parent (`git diff HEAD^ -- src/gui/MidiClockMenu.cpp`), which is the same
patch the round-1 `git diff` produced.

- `cmake --build build --target MidiClockMenuTest -j4 > build-1.log 2>&1` EXIT=0
- `ZENE_MIDI_CLOCK_SHOT_DIR=<r2 logs>/shots-green ctest -R MidiClockMenuTest --output-on-failure > test-1-green.log 2>&1` EXIT=0 (1/1 passed; green shot above)
- `git diff HEAD^ -- src/gui/MidiClockMenu.cpp > fix.patch && git apply -R fix.patch` EXIT=0
- `cmake --build build --target MidiClockMenuTest -j4 > build-2-red.log 2>&1` EXIT=0
- `ZENE_MIDI_CLOCK_SHOT_DIR=<r2 logs>/shots-red ctest -R MidiClockMenuTest --output-on-failure > test-2-red.log 2>&1` EXIT=8 - FAIL group size 6 vs 2 at MidiClockMenuTest.cpp:588 (red shot above)
- `git apply fix.patch` EXIT=0
- `cmake --build build --target MidiClockMenuTest -j4 > build-3-green.log 2>&1` EXIT=0
- `ZENE_MIDI_CLOCK_SHOT_DIR=<r2 logs>/shots-green ctest -R MidiClockMenuTest --output-on-failure > test-3-green.log 2>&1` EXIT=0 (1/1 passed; green shot regenerated, hash above)
- `cmake --build build --target zene -j4 > build-4-zene.log 2>&1` EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > feature-check-1.log 2>&1` EXIT=0 - RESULT: PASS (all gates PASS)

### Diagnostic-checkpoint commands (same r2 log folder; panel extended with parent/actionGroup counts)

- `cmake --build build --target MidiClockMenuTest -j4 > build-5.log 2>&1` EXIT=0
- `ZENE_MIDI_CLOCK_SHOT_DIR=<r2 logs>/shots-green ctest -R MidiClockMenuTest --output-on-failure > test-4-green.log 2>&1` EXIT=0 (1/1 passed; green panel above)
- `git diff b445a2ebd1^ -- src/gui/MidiClockMenu.cpp > fix2.patch && git apply -R fix2.patch` EXIT=0 (b445a2ebd1 is the round-1 fix commit; only the product patch reversed)
- `cmake --build build --target MidiClockMenuTest -j4 > build-6-red.log 2>&1` EXIT=0
- `ZENE_MIDI_CLOCK_SHOT_DIR=<r2 logs>/shots-red ctest -R MidiClockMenuTest --output-on-failure > test-5-red.log 2>&1` EXIT=8 - FAIL group size 6 vs 2 at MidiClockMenuTest.cpp:603 (red panel above)
- `git apply fix2.patch` EXIT=0
- `cmake --build build --target MidiClockMenuTest -j4 > build-7-green.log 2>&1` EXIT=0
- `ZENE_MIDI_CLOCK_SHOT_DIR=<r2 logs>/shots-green ctest -R MidiClockMenuTest --output-on-failure > test-6-green.log 2>&1` EXIT=0 (1/1 passed; green panel regenerated, hash above)
- `cmake --build build --target zene -j4 > build-8-zene.log 2>&1` EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > feature-check-2.log 2>&1` EXIT=0 - RESULT: PASS (all gates PASS)

## Self-check

- Decision with evidence: FIXED (narrowed). Real defect = deferred-only detachment left
  retirees in the persistent exclusive group and as submenu children (RED: group 6 vs 2).
  The finding's double-free consequence was probed and did NOT reproduce (probe-run.log,
  "survived", EXIT=0); the verdict does not rely on it. Fix cites
  `src/gui/MidiClockMenu.cpp:187-189`.
- Regression test fails without / passes with: test-1-red.log EXIT=8 and
  test-4-red-proof.log EXIT=8 (product patch reverse-applied) vs test-3-green.log /
  test-5-green-proof.log EXIT=0 (patch applied); re-proved unchanged in round 2 with the
  membership capture added (r2 test-2-red.log EXIT=8 with the fix reversed /
  r2 test-3-green.log EXIT=0 restored), and again at the diagnostic checkpoint with the
  parent/actionGroup counts added (r2 test-5-red.log EXIT=8 / test-6-green.log EXIT=0 -
  see Screenshot section). Deterministic: synchronous emits and
  synchronous assertions, DeferredDelete dispatched explicitly; no sleeps, timers or
  wall clock added (the pre-existing `QTRY_COMPARE_WITH_TIMEOUT` slot is untouched).
- Complete at the cause: the only retiree path is `rebuildSourceItems`; both holders
  (menu list via existing `removeAction`, group + parent via the new lines) are detached.
  Every sibling rebuild pattern was inspected (section above) - none shares the
  persistent-group shape, so none needed the same change; changing them would be scope
  creep on GUI code.
- No collateral damage: visible menu content, checked entry and `clock.slave_set`
  behaviour are unchanged (all pre-existing slots pass unmodified, exact strings intact);
  no saved-data, schema, command or undo path touched, so old projects and saved data
  load exactly as before; no limit or check was added, so no caller can be newly rejected;
  only GUI-object lifetime bookkeeping changed. Nothing new on the audio thread (GUI
  thread only).
- ALREADY-FIXED / FALSE-POSITIVE citation: not applicable - the verdict is FIXED; the
  only rejected sub-claim (double free on early parent destruction) is answered with the
  probe evidence in "Double-free sub-claim" above (probe-run.log, EXIT=0), not with a
  not-real verdict for the whole finding.
- Registration/gates: no new files; both changed files already in
  `tests/fork-sources.txt`; feature_check EXIT=0, RESULT PASS (feature-check-1.log).
  No test, gate or ratchet weakened; no skip added (`QSKIP`/`QEXPECT_FAIL` etc. - none);
  new test function CCN well under 10 (two loops, no branches beyond them; feature_check
  complexity PASS).

## Other findings

None fixed here. For the record only: `RenderPresetMenu::clearMenu`
(`src/gui/RenderPresetMenu.cpp:143-146`) also leaves its old group/actions to deferred
deletion, but it abandons the whole group per rebuild, so no stale entry can compete with
a live entry - assessed not the same defect and left untouched.

