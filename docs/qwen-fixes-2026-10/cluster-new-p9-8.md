FIXED

# cluster new-p9-8 — Trim and slip actions remain available on locked clips

`FIXED`: the Trim and Slip items of a clip locked against editing (the clip itself, or its track
through `EditLocks`) are now disabled in the clip's context menu, and a stale menu built before the
lock writes nothing when triggered. The mutation path already refused `clip.trim` / `clip.slip` on a
locked clip before its handler ran; the regression test asserts that too, so the menu fix does not
rely on it.

## The defect, and why it is REAL

Pre-fix `addClipTrimActions` (`src/gui/ClipEditsMenu.cpp`, was `:194`/`:200`/`:211`) enabled the two
trim items whenever the playhead was inside the clip and the two slip items whenever a beat still
fit the tick range — no `EditLocks` check. A locked clip's context menu therefore offered all four,
and clicking one dispatched `clip.trim` / `clip.slip` (the command then refused and a warning box
explained). The arranger's generic paths check the lock up front instead: cut/delete keep locked
clips and announce them (`src/gui/clips/ClipView.cpp:415`, `:1143`, `:1322`, `:1385`), paste refuses
(`ClipView.cpp:1353`), and other menu/build paths ask `EditLocks::instance().locks(clip)`.

The command side was already safe, which is why the verdict is FIXED rather than "mutation
succeeds": `clip.trim` and `clip.slip` are registered `mutating = true`
(`src/core/ControlCommandsClipTrim.cpp:191`, `:248`), and the registry refuses a mutating call on a
locked track/clip before the handler runs (`src/core/ControlRegistry.cpp:381-384`, `:490-497`,
via `EditLocks::refuses` at `src/core/EditLocks.cpp:205-216`, whose `clip` group at `:49-58` covers
both verbs). So the bug was the offered action, not a successful edit — and the fix makes the menu
match the lock, with a trigger-time guard so a stale menu cannot dispatch either.

## The fix

`src/gui/ClipEditsMenu.cpp` and the doc comment in `include/ClipEditsMenu.h` only (no command, no
schema, no new command id, nothing on the audio thread):

- `:105` `isLocked(clip)` — `EditLocks::instance().locks(clip)`: the clip itself or its track
  (`src/core/EditLocks.cpp:180-184`), the same predicate the clip views ask.
- `:205`, `:208`, `:214` — the trim items are enabled only when the playhead is inside the clip
  *and* it is not locked.
- `:225` — the slip items are enabled only when not locked *and* a beat still fits the tick range
  (the pre-existing `slippedOffset` check is unchanged).
- `:109-115` `slipBy` and `:118-122` `trimTo` — re-ask the lock at trigger time and write nothing
  when locked, the same stale-menu guard `slipBy` already had for the tick range.
- `include/ClipEditsMenu.h:56-60` documents that none of the four items is offered on a locked clip.

The only product caller of `addClipTrimActions` is the sample clip's context menu
(`src/gui/clips/SampleClipView.cpp:149`); it gets the fixed items with no change there. The rebuild
covered `zene` (which includes `ClipEditsMenu.h` via `SampleClipView`) and the test target.

## The regression test, and how the menu is driven

`tests/src/gui/ClipEditsMenuTest.cpp:315` `ClipEditsMenuTest::lockedClipTrimAndSlipAreNotOffered`
(plus an `EditLocks.h` include and a `cleanup()` slot at `:115-118` that clears locks after every
test). It drives the real `QAction`s `addClipTrimActions` builds — `isEnabled()` and `trigger()` —
not the commands alone. Test matrix:

| path | what the test does | expected |
| --- | --- | --- |
| normal / reconfiguration | unlocked clip, playhead 1 bar inside a 4-bar clip: "Slip content +1 beat" enabled and slips (`:365-369`); the pre-existing `aClipIsTrimmedAndSlippedFromTheMenu` still trims and slips | offered and runs, one undo step as before |
| failure (locked clip) | `setClipLocked(id, true)` (`:326`): all four items disabled (`:333-336`), triggering trim/slip writes nothing (`:337-340`), and direct `clip.trim` / `clip.slip` invokes refuse (`:341-346`) with the clip unchanged | not offered, not written |
| failure (locked track) | `setTrackLocked(trackId, true)` (`:358`): trim-end and slip-minus disabled (`:361-362`) | a track lock covers its clips, via `locks()` |
| stale menu | menu built unlocked (`:348-350`), clip locked afterwards (`:351`), trim/slip triggered (`:352-353`) | writes nothing (`:354-355`) — the trigger-time guard, not only the enabled state |
| reconfiguration back | unlock (`:356`, `:363`): slip offered and runs again (`:365-369`) | lock rejects only while locked |
| exhaustion | tick-range boundary is the pre-existing `slipStopsAtTheTickRange`; the locked check is a separate `&&` and does not change its outcomes | unchanged (that test still passes) |
| audio thread | GUI-thread `QMenu` building only; `isLocked` is a set lookup, no allocation/lock/log/signal added to any process/render path | realtime-safe |
| platforms | `EditLocks::instance().locks(const Clip*)` only — no Qt-6-only API, no POSIX paths | Qt 5.15 / MSVC portable |

`captureMenu()` (pre-existing helper, `tests/src/gui/ClipEditsMenuTest.cpp:91-98`) renders the built
menu to `$ZENE_CLIP_MENU_SHOT_DIR/clip-trim-slip-locked.png` when that directory is named: the GUI
harness for this entry point, because no control command opens or clicks a context menu
(`window.tool_menu` is headless by design, as the helper's comment records).

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-8.r1/logs`.

RED, test written first, product code untouched:

```
cmake --build build --target ClipEditsMenuTest -j4                                   -> EXIT=0 (build-1-red.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure                     -> EXIT=8 (test-1-red.log)
  QINFO : locked clip: trim start enabled, slip +1 beat enabled
  FAIL!  : ClipEditsMenuTest::lockedClipTrimAndSlipAreNotOffered() '!item(...)->isEnabled()' returned FALSE.
     Loc: [../../tests/src/gui/ClipEditsMenuTest.cpp(333)]
```

GREEN, after the fix:

```
cmake --build build --target zene ClipEditsMenuTest -j4                              -> EXIT=0 (build-2-green.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure                     -> EXIT=0 (test-2-green.log)
cd build/tests && ZENE_CLIP_MENU_SHOT_DIR=<logs> ./ClipEditsMenuTest lockedClipTrimAndSlipAreNotOffered -> EXIT=0 (gui-menu-capture-2.log)
  QINFO : locked clip: trim start disabled, slip +1 beat disabled
cmake --build build --target ClipEditsTest LinkedClipEditsTest LinkedClipGroupEditsTest ProjectStateTest SampleClipContextMenuTest -j4 -> EXIT=0 (build-3-family.log)
cd build/tests && ctest -R "ClipEditsMenuTest|ClipEditsTest|LinkedClipEditsTest|LinkedClipGroupEditsTest|SampleClipContextMenuTest|ProjectStateTest" --output-on-failure -> EXIT=0 (test-4-family.log, 6/6 passed)
```

The first family run (`test-3-family.log`, EXIT=8) was five "Not Run" executables that had never
been built in this tree; after building them (`build-3-family.log`) the same family passed 6/6 —
not a product failure.

Screenshot: `clip-trim-slip-locked.png`, sha256
`7ef223c5f6bddee6969b6db21d80d2be130c722c1a119afa13b84d2507264635` — the four items of
`addClipTrimActions` on a locked clip with the playhead inside it: "Trim start to playhead",
"Trim end to playhead", "Slip content -1 beat" and "Slip content +1 beat" all greyed out. I opened
the image and checked all four are disabled; the transcript (`gui-menu-capture-2.log`, sha256
`4a73a91edac4670c5cd77628b0666486715609d115b0dd76e8d4c5016ba6de2`) shows the driven trigger leaving
the clip unchanged and the test passing.

Prove-the-test-catches-it (procedure 4b), product files only in the patch:

```
git diff -- src/gui/ClipEditsMenu.cpp include/ClipEditsMenu.h > <logs>/fix.patch    -> DIFF_EXIT=0
git apply -R <logs>/fix.patch                                                        -> APPLY_REVERSE_EXIT=0
cmake --build build --target ClipEditsMenuTest -j4                                   -> BUILD_RED_EXIT=0 (build-4-red-reverted.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure                     -> TEST_RED_EXIT=8 (test-5-red-reverted.log, same FAIL at ClipEditsMenuTest.cpp:333)
git apply <logs>/fix.patch                                                           -> APPLY_EXIT=0
cmake --build build --target zene ClipEditsMenuTest -j4                              -> BUILD_GREEN_EXIT=0 (build-5-green-reapplied.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure                     -> TEST_GREEN_EXIT=0 (test-6-green-reapplied.log)
```

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>  -> EXIT=0 (gates-1.log)
  PASS fork-sources | all-sources-reproduce | no-upstream-regression | check-namespace |
       no-tautology | doc-figures | complexity | file-length        RESULT: PASS
```

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Yes: RED `EXIT=8` (`test-1-red.log`, `test-5-red-reverted.log`, FAIL at
   `tests/src/gui/ClipEditsMenuTest.cpp:333` — trim item enabled on a locked clip) and GREEN
   `EXIT=0` (`test-2-green.log`, `test-6-green-reapplied.log`), with the apply/rebuild steps and
   their exits listed above.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** Yes: no sleep, clock or
   thread — the test sets the lock state directly (`EditLocks::setClipLocked/setTrackLocked`,
   `ClipEditsMenuTest.cpp:326`, `:351`, `:358`), seeks the playhead to a fixed tick
   (`transport.seek`, `:323-324`), builds the menu synchronously and triggers its `QAction`s. The
   seam is the public `EditLocks` singleton the clip views themselves ask.
3. **The fix is at the cause and complete: every caller and sibling checked.** The cause was
   `addClipTrimActions` never asking `EditLocks`; its only caller is
   `src/gui/clips/SampleClipView.cpp:149`, unchanged and now correct. Both siblings in the function
   are covered: the two trim items (`ClipEditsMenu.cpp:208`, `:214`) and the two slip items
   (`:225`), each with a trigger-time guard (`trimTo` `:118-122`, `slipBy` `:109-115`) so a stale
   menu is refused too. The wider path the values flow into — `clip.trim`/`clip.slip` through the
   registry — already refuses locked clips (`ControlRegistry.cpp:497`,
   `EditLocks.cpp:205-216`); the test asserts that directly (`ClipEditsMenuTest.cpp:341-346`), so
   the menu guard is defence in depth, not the only lock. No `ControlCommands*` file changed, so
   there is no sibling-command set to re-check and no new command id. Other `ClipEditsMenu.cpp`
   entry points (gain, fades, warp, record, step edits) are outside this finding; they dispatch
   through the same registry refusal and are listed under Other findings.
4. **No collateral damage: old projects load as before, and the check does not hit legitimate
   callers.** No schema, command, saved attribute or undo behaviour changed: a locked clip's
   trim/slip was already refused by the command, and an unlocked clip's items and one-step undo are
   exactly as before (pre-existing `aClipIsTrimmedAndSlippedFromTheMenu` passes, and the new test's
   unlock-and-slip-again case at `:365-369` proves the guard rejects only while locked). The
   tick-range slip guard is untouched, so no offset `clip.slip` would accept loses its item.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable** — the verdict is FIXED. The one
   already-true half (registry-level refusal) is cited above with file:line and asserted in the
   test, but the offered-on-locked-clip half was genuinely broken (RED log) and is what this fix
   closes.

## Other findings (not fixed here)

- The other mutating items built in `src/gui/ClipEditsMenu.cpp` — clip gain, fades, fade shape,
  polarity, warp mode and repeat rate (`addClipEditsMenu`, `addClipWarpModeMenu`), record arming
  (`addClipRecordAction`) and step chance/ratchet (`addStepEditsMenu`) — are likewise offered
  enabled on a locked clip. They all dispatch through `ControlRegistry`, so the lock still refuses
  the edit (with a warning box rather than a disabled item), but the menu does not grey them. Same
  class as this finding, different entry points; outside the reported trim/slip scope, reported
  only.
- A locked clip's context menu still offers actions that mutate the clip through non-command paths
  (for example SampleClipView's "Reverse sample" and drop handling at
  `src/gui/clips/SampleClipView.cpp:127-132`, `:189-198`); those are not `ClipEditsMenu` actions and
  are outside this finding.
