FIXED

# Cluster new-p10-30: `clip.move` can overflow the destination end calculation

Finding (Luna patrol, its line numbers are historical): `clip.move` computed `target + clip length` in signed
`tick_t` without a checked add, so a move whose destination end does not fit wraps and the overlap detection
receives a wrapped end.

## Verdict: REAL, and reproduced

- The calculation is at HEAD `src/core/ControlCommandsClip.cpp:208` (the finding's `:191` moved):
  `&& !arrangement::overlapEffects(ref.clip, target, target + ref.clip->length().getTicks()).isEmpty();`
- `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`), so that sum is 32-bit signed arithmetic; overflowing it is
  undefined behaviour, not merely a wrong number.
- The POSITION is schema-bounded to `0..MaxSongLength` (`src/core/ControlCommandsClip.cpp:184` at HEAD;
  `MaxSongLength = 9999 * 192 = 1,919,808` at `include/Song.h:81`), but a clip's LENGTH is not:
  `MidiClip::loadSettings` reads `len` with `toInt()` and calls `changeLength(len)` with no upper bound
  (`src/tracks/MidiClip.cpp:553-560`). A project file with a large `len` loads a clip whose length is near `INT_MAX`.
- What the wrapped (negative) end does at HEAD:
  - `overlapEffects` (`src/core/ArrangementEdits.cpp:424-435`) skips every clip, because `otherStart >= end` holds for a
    negative `end`. So `landsOnClips` is false and the clip's own checkpoint is taken instead of the track's.
  - `applyOverlap` (`src/core/ArrangementEdits.cpp:448-465`) recomputes `moved->endPosition()`
    (`include/Clip.h:131`, itself an int32 sum) and trims/crossfades nothing although the trim mode is on and the clip
    really covers the clips under it.
  - With a ripple mode on, `rippleAfterMove` (`src/core/ArrangementEdits.cpp:268-274`) computes
    `oldStart + moved->length().getTicks()` the same way, so `rippleShift` gets a negative `from` and moves EVERY clip
    on the rippled tracks.
- Reproduced before the fix (RED run, below): a clip of length `INT_MAX` moved to tick 192 through `clip.move` was
  APPLIED - `FAIL! : ArrangementModesTest::aMoveWhoseDestinationEndWrapsTheTickRangeIsRefused() '!refused.ok' returned
  FALSE`. The new slot then also observed the start moved to 192.
- Reachability: no command builds such a clip (`clip.add` and `clip.resize` bound `length` to `1..MaxSongLength`,
  `src/core/ControlCommandsClip.cpp:98` and `:262`); it comes from a hand-edited or corrupt project file - the same
  case the sibling `note.move` overflow was fixed for (`docs/qwen-fixes-2026-10/cluster-new-p8-29.md`; guard at
  `src/core/ControlCommandsNotes.cpp:269-275`). Real; not reachable from a well-formed project.

## Change (smallest fix at the cause)

`src/core/ControlCommandsClip.cpp:208-214` - the destination end is summed in 64 bits before anything is captured,
and a move whose end cannot be represented is refused before the checkpoint, so nothing changes and no undo step is
taken:

```cpp
const qint64 destinationEnd = static_cast<qint64>(target) + static_cast<qint64>(ref.clip->length().getTicks());
if (destinationEnd > std::numeric_limits<tick_t>::max())
{
	return ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("a move would put the clip's end past the largest tick: position %1 + length %2 ends at %3 ticks; "
			"nothing was changed").arg(target).arg(ref.clip->length().getTicks()).arg(destinationEnd));
}
```

`overlapEffects` then receives the checked end (`:222`, an explicit `static_cast<tick_t>` of the value the guard
proved fits), so no signed overflow remains on this path.

- Error kind `Refused`, not `InvalidArgs`: the `position` argument is schema-legal; the tick-range refusals of this
  command family use `Refused` (`clip.scale`, `src/core/ControlCommandsClipArrange.cpp:172-176`; `clip.join`, `:307-311`).
- Why not a `MaxSongLength` end check (what `note.move` does): a clip may legitimately end past the song limit today -
  `clip.add` can build one (position and length are each `<= MaxSongLength`, so the end can reach `2 * MaxSongLength`)
  and the arranger lets a clip end there. Refusing that would reject moves that are fine, a behaviour change outside
  this bug. The guard tests representability only, so an end exactly on `tick_t::max()` is still taken (second half
  of the regression slot).
- The guard is mode-independent, which also covers the ripple case above: a wrapped end is refused under
  `overlap=free` too, where the handler would otherwise hand the wrapped `from` to `rippleAfterMove`.

## The same command's other path into the same function

`EditLocks::moveRefused` (`src/core/EditLocks.cpp:99-113`) is the pre-dispatch lock hook for `clip.move`; it summed
`start + ref.clip->length().getTicks()` itself before calling `arrangement::lockedUnder`. It now does the same 64-bit
sum (`:108-113`) and, when the end cannot be represented, returns false so the handler produces the accurate refusal.
Behaviour is unchanged - with a wrapped negative end `lockedUnder` found nothing before either - and the signed
overflow is gone.

Callers of `overlapEffects` / `lockedUnder` / `applyOverlap` found and checked: `src/core/ControlCommandsClip.cpp:222,228`
(the guard now precedes both), `src/core/ArrangementEdits.cpp:291,310` (inside `afterUserMove`/`applyOverlap`, reached
here only after the guard), `src/core/EditLocks.cpp:107` (fixed above), `src/gui/ArrangerEditPreview.cpp:140` and
`src/gui/clips/ClipView.cpp:1098` (the GUI drag path, which uses the clip's current end; see Other findings).
No other control command passes a computed `start + length` to these: `clip.scale` and `clip.join` already sum in
64 bits with their own refusals (`src/core/ControlCommandsClipArrange.cpp:167-176,305-311`), and `clip.quantize`
carries its own wide check from `cluster-new-p10-49`.

## Test matrix (written before the test)

| path | case | where |
|---|---|---|
| normal | an ordinary move still trims what it lands on and undoes as one step | existing slot `aCommandMoveTrimsUnderTheOverlapModeAndUndoesAsOne()` |
| failure | destination end unrepresentable -> `Refused`, start and length unchanged, undo depth unchanged | new slot, first half |
| boundary | an end exactly on `tick_t::max()` is representable and is taken | new slot, second half |
| exhaustion | no pool or budget on this path; the exhausted resource is the tick range itself, covered by the failure case | - |
| reconfiguration | overlap `trim` (the default) runs the wrapped-end query; `free`/`crossfade`/ripple are covered by a mode-independent guard | new slot sets `trim`, cleanup restores the modes |
| audio thread | `clip.move` is a main-thread control command; no allocation, lock, wait or log was added to process/render code (`overlapEffects` already allocates there and is unchanged) | reasoning, no test |
| platforms | no Qt-6-only API, no POSIX path, no new header; `qint64`/`std::numeric_limits` are portable, MSVC/Qt 5 unaffected | reasoning, no test |

## Regression test

`tests/src/core/ArrangementModesTest.cpp` - `aMoveWhoseDestinationEndWrapsTheTickRangeIsRefused()`, in the file that
already owns `clip.move` + arrangement modes. It sets the clip's model length to `tick_t::max()` (what
`MidiClip::loadSettings` can produce from a file), moves it to tick `Bar` through `clip.move`, and requires:
`Refused`, start still 0, length unchanged, and the undo depth unchanged. The second half moves the same clip so its
end lands exactly on `tick_t::max()` and requires it to be taken. No clock, no sleep, no thread: fixed tick values and
a model seam (`Clip::changeLength`, used the same way by the file's `clipAt` helper).

## Commands and exit codes

LOGS = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-30.r1/logs`. Every build used `-j4`.

| # | command | EXIT | log / result |
|---|---|---|---|
| 1 | `cmake --build build --target ArrangementModesTest -j4` (RED: test added, product unchanged) | 0 | `build-1-red.log` |
| 2 | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure` | 8 | `test-1-red.log`: `FAIL! : aMoveWhoseDestinationEndWrapsTheTickRangeIsRefused ... '!refused.ok' returned FALSE`, `Totals: 18 passed, 1 failed` |
| 3 | `cmake --build build --target zene ArrangementModesTest -j4` (GREEN) | 0 | `build-2-green.log` |
| 4 | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure` | 0 | `test-2-green.log`: `1/1 Test #321: ArrangementModesTest ... Passed` |
| 5 | `git diff -- src/core/ControlCommandsClip.cpp src/core/EditLocks.cpp > LOGS/fix.patch` | 0 | `fix.patch` (the final product diff) |
| 6 | `git apply -R LOGS/fix.patch` | 0 | product code back at HEAD, test kept |
| 7 | `cmake --build build --target zene ArrangementModesTest -j4` | 0 | `build-10-final-reversed.log` |
| 8 | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure` | 8 | `test-10-final-reversed.log`: same `FAIL!`, `Totals: 18 passed, 1 failed` |
| 9 | `git apply LOGS/fix.patch` | 0 | fix restored |
| 10 | `cmake --build build --target zene ArrangementModesTest -j4` | 0 | `build-11-final-restored.log` |
| 11 | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure` | 0 | `test-11-final-restored.log`: `1/1 ... Passed` |
| 12 | `cmake --build build --target ClipJoinRippleTest AutomationLanesTest ControlEditCommandsTest -j4` | 0 | `build-12-family3.log` |
| 13 | `cd build/tests && ctest -R 'ArrangementModesTest\|ClipJoinRippleTest\|AutomationLanesTest\|ControlEditCommandsTest' --output-on-failure` | 0 | `test-12-family3.log`: `4/4 passed` |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-3.log`: every row PASS |

Step 4b semantics: steps 5-11 are the reverse-then-restore proof. The product diff was reversed and the tree rebuilt
(steps 6-7); the test failed (step 8, exit 8) with the same assertion as the first RED run; the patch was re-applied
and the tree rebuilt (steps 9-10); the test passed (step 11, exit 0).

The same cycle was run once earlier, while `fix.patch` still covered `ControlCommandsClip.cpp` only
(`build-3-reversed.log` 0, `test-3-reversed.log` 8, `build-4-restored.log` 0, `test-4-restored.log` 0; then
`build-7-reversed2.log` 0, `test-7-reversed2.log` 8, `build-8-restored2.log` 0, `test-8-restored2.log` 0 after
`EditLocks.cpp` joined the patch). Steps 5-11 above are the final, authoritative run for the committed diff.

One environment note, reported because it was a failure I saw: the first family run (`test-5-family.log`, exit 8)
failed 8 `AutomationLanesTest` slots with `QWARN ... "The plugin \"tripleoscillator\" wasn't found or could not be
loaded!"`. The plugin simply was not built in this tree; `cmake --build build --target tripleoscillator -j4` exited 0
(`build-6-plugin.log`) and the same family ran green (`test-6-family.log`, exit 0). `LMMS_PLUGIN_DIR` was not set.

## Files committed

- `src/core/ControlCommandsClip.cpp` - the 64-bit destination end and the refusal (already in `tests/fork-sources.txt`
  and `tests/all-sources.txt`).
- `src/core/EditLocks.cpp` - the same sum in the `clip.move` lock hook (already registered).
- `tests/src/core/ArrangementModesTest.cpp` - the regression slot (already registered).
- `docs/qwen-fixes-2026-10/cluster-new-p10-30.md` - this report.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: step 8, exit 8, with
  `FAIL! : ArrangementModesTest::aMoveWhoseDestinationEndWrapsTheTickRangeIsRefused() '!refused.ok' returned FALSE.
  (a move whose destination end wraps the tick range was applied)` (`test-10-final-reversed.log`). Restored: step 11,
  exit 0 (`test-11-final-restored.log`).
- **The test is deterministic.** No clock, no sleep, no thread, no race. Values are injected directly: the clip's model
  length is set to `std::numeric_limits<tick_t>::max()` (and `- Bar` for the boundary half) with `Clip::changeLength`,
  a model seam the file's own `clipAt` helper already uses, and the moves use fixed ticks (`Bar = 192`).
- **The fix is at the cause and complete.** The one unchecked sum on the `clip.move` path
  (`ControlCommandsClip.cpp:208` at HEAD) is now 64-bit, and `overlapEffects` gets the checked value. The same
  command's pre-dispatch path into the same function (`EditLocks::moveRefused`, `EditLocks.cpp:107` at HEAD) was
  fixed the same way. Every caller of `overlapEffects`/`lockedUnder`/`applyOverlap` was checked (list above); the two
  GUI call sites read the clip's current end and are unchanged (Other findings). `clip.scale`/`clip.join` already sum
  wide with their own refusals, so they stay consistent.
- **No collateral damage.** The guard only fires when the end cannot be represented in `tick_t`, which no well-formed
  project reaches: `clip.add`/`clip.resize` cap length at `MaxSongLength` (1,919,808) and the position at the same, so
  the largest reachable end is 3,839,616, far below `INT32_MAX`. Clips ending past `MaxSongLength` are still moved (the
  boundary half moves one whose end is exactly `INT32_MAX`). No save/load code, project format or schema was touched;
  the reply fields, command ids and `ControlCommandsSnapshot` are unchanged (no new command).
- **Undo.** The refusal happens before `addJournalCheckPoint()`, so a refused move takes no undo step - asserted by
  comparing `control.undo_depth` before and after in the new slot. A taken move still takes exactly one, as before.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the RED run above shows the
  defect at HEAD.
- **Sibling commands in the changed command file (`ControlCommandsClip.cpp`).** `clip.move` is the only handler there
  that computes a destination end: `clip.add`/`clip.resize` set a length bounded by `1..MaxSongLength` and never call
  `overlapEffects`; `clip.split`, `clip.delete`, `clip.duplicate` and the rest do not sum a proposed position with a
  length. The `clip.*` commands that do compute a landing span (`clip.scale`, `clip.join`) already use 64-bit sums with
  their own `Refused` messages, and `clip.quantize`'s wide check came with `cluster-new-p10-49`; none of them gained a
  new limit here. `clip.resize` can still be given a length on a clip whose start is already past the tick range (a
  corrupt project only); it computes no end itself, so it is listed under Other findings rather than changed here.

## Other findings

- `include/Clip.h:131` `endPosition()` sums `m_startPosition + m_length` in `tick_t` for the whole tree, so a
  corrupt-length clip still reports a wrapped end to anything that asks (song length, previews, render bookkeeping).
  Changing it would change behaviour everywhere, so it is not touched here.
- The GUI drop path computes the same span from the clip's current end (`src/gui/ArrangerEditPreview.cpp:140`,
  `src/gui/clips/ClipView.cpp:1098`) and would show the same wrapped preview for a corrupt clip. Not fixed: it is
  outside this finding, and it changes no data (the drop itself goes through `arrangement::afterUserMove`).
- `clip.resize` (`src/core/ControlCommandsClip.cpp:262` schema, `:279` the `changeLength`) sets a length with no end check, so a clip whose start is near
  `tick_t::max()` (corrupt project) can be resized to end past the representable range. Not fixed here: it computes no
  destination end and does not feed the overlap detection.
