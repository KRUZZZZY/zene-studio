FIXED

# Cluster 311: a locked peer clip could be moved before the song start

Finding (Luna patrol): `src/core/ControlCommandsVcaShared.h:239-240` - "The requested anchor position is
bounded, but the command does not validate the resulting positions of other locked clips. A peer clip
starts at tick 0 and overlaps an anchor at tick 100. Moving the anchor to tick 0 applies delta -100 and
moves the peer to tick -100."

## Decision: REAL (verified in this session)

- The anchor's destination is schema-bounded: `vca.edit_move`'s `position` is
  `integerProperty(0, MaxSongLength)` (`src/core/ControlCommandsVcaEdit.cpp:201` at base
  `9e83f6734b`; line moved by this change) and arguments are schema-validated before the handler
  (`ControlRegistry.cpp:251`).
- The handler (`ControlCommandsVcaEdit.cpp`, base `:110-142`) captured the anchor span, computed
  `delta = to - from`, and moved the anchor plus every member clip in `clipsInSpan` by that delta with
  NO check on any resulting position.
- `moveLockedClip` (`src/core/ControlCommandsVcaShared.h:264-266`) computes the destination in 64 bits
  and clamps it into `[0, tick_t::max()]` (the unit-new-p22-87 overflow fix), so a peer pushed to
  -100 does not go negative - it is silently parked at tick 0 (`Clip::movePosition` also clamps below
  zero, `src/core/Clip.cpp:297`). Either way the lock's offset is broken and the reply's per-move `to`
  reports the clamped value, claiming a move that did not happen as asked. The RED run below proves
  the command SUCCEEDED with the peer clamped (`'!refused.ok' returned FALSE`).
- Sibling precedent in the same family: `vca.edit_trim` already refuses the whole lock when any locked
  clip's planned start would be `< 0` (`src/core/ControlCommandsVcaEditMore.cpp:219-229`). The move
  was the one locked verb missing that preflight.

## Change (product: two files)

- `src/core/ControlCommandsVcaShared.h`: new `checkMoveDestinations()` beside `checkLockable()`
  (the shared header is where the group's preflight rules live). It preflights every planned
  destination of a locked move - the anchor clip and every member clip in
  `clipsInSpan(member, from, spanEnd)` - in 64 bits; a destination `< 0` yields a typed `Refused`
  naming the anchor track, the requested position, the member track and the offending destination
  ("before the song start ... nothing moved").
- `src/core/ControlCommandsVcaEdit.cpp`, `editMove`: calls the preflight after `checkLockable` and
  the span/delta capture, before any `addJournalCheckPoint` or `movePosition`, so a refused lock
  writes nothing at all. The command description gains the matching refusal clause (result/args
  schemas unchanged; no new command, so the ControlCommandsSnapshot canary is untouched).

(The preflight was extracted into the shared helper after the first inline version took `editMove`
to CCN 14; `submit_check.py` flagged it. `editMove` is back at CCN 10, the helper is CCN 6, the new
test slot is CCN 4 - all at or under the gate's 10.)

No collateral damage: the preflight only fires on a destination below tick 0, which no legitimate
caller can want - every representable in-range move is bit-for-bit unchanged, including the
tick-max clamp behaviour from new-p22-87 (`aLockedMoveNearTickMaxDoesNotWrapTheMember` still passes)
and destinations past `MaxSongLength` (a peer left past the song limit keeps its offset; only the
below-zero end is refused, which `Clip::movePosition` could never represent anyway). Loading and
saved data are untouched. No audio-thread code is touched; undo stays the one merged checkpoint step;
no control command is added.

Siblings checked: `vca.edit_trim` already preflights (above). `vca.edit_split` cuts at a tick strictly
inside the anchor (schema-bounded, `:172-183`), `edit_slip` moves only content offsets, `edit_fade`
sets lengths - none moves a clip start before 0, and all four plus `edit_move` are green in the family
run below. `moveLockedClip`'s only caller is `editMove` (`ControlCommandsVcaEdit.cpp:129`, `:140` at
base; both now after the preflight).

## Test

`tests/src/core/ControlVcaEditGroupsTest.cpp` (existing registered suite): new slot
`aLockedMoveThatWouldPushAPeerBeforeTheSongStartWritesNothing`. Anchor at tick 100 (length 500), peer
at tick 0 in the locked group; `vca.edit_move` to position 0 must refuse (`Refused`, message contains
"before the song start") with BOTH clips untouched. Boundary leg: peer at tick 50, move anchor to 50
(delta -50) - both move, peer lands exactly on tick 0, and ONE `control.undo` restores both.
Deterministic: fixed ticks, no timers/threads/sleeps/audio device.

Test matrix: normal path (existing slots, green) | failure = peer before tick 0 (new slot) | boundary
= peer exactly at 0 (new slot) | exhaustion at tick_t max (existing slot, green) | refusals for lock-off/
outsider/single-member (existing slot, green) | audio thread untouched | platforms: qint64/clamp only,
Qt 5.15/Qt 6 and MSVC clean.

## Commands and exit codes

Log folder `LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/311.r1/logs`.

| Step | Command | Exit | Log |
|---|---|---|---|
| RED build | `cmake --build build --target ControlVcaEditGroupsTest -j4` | 0 | `build-1-red.log` |
| RED run | `ctest -R ControlVcaEditGroupsTest --output-on-failure` (from `build/tests`) | **8** | `test-1-red.log` |
| GREEN build | same, fix applied | 0 | `build-2-green.log` |
| GREEN run | same ctest | **0** | `test-2-green.log` |
| Family build | `cmake --build build --target zene ControlVcaCommandsTest ControlVcaNestTest ControlVcaLockedEditsTest -j4` | 0 | `build-3-family.log` |
| Family run | `ctest -R "ControlVca" --output-on-failure` | **0** (5/5) | `test-4-family.log` |
| 4b patch (first, inline version) | `git diff -- src/core/ControlCommandsVcaEdit.cpp > LOGS/fix.patch` (53 lines) | 0 | `fix.patch` |
| 4b revert / RED / reapply / GREEN | `git apply -R`, build, ctest **8**; `git apply`, build, ctest **0** | 0 / 8 / 0 | `build-4-reverted.log`, `test-5-reverted.log`, `build-5-reapplied.log`, `test-6-reapplied-green.log` |
| Gates (inline version) | `feature_check.py <worktree>` | **0**, all rows PASS | `gate-1-feature-check.log` |
| Submit check (inline version) | `submit_check.py <worktree> 311` | **1** | `check-1-submit.log` |
| Refactor build+family | `cmake --build build --target ControlVcaEditGroupsTest -j4`; `ctest -R "ControlVca"` | 0 / **0** (5/5) | `build-6-refactor-green.log`, `test-7-family-refactor.log` |
| Gates (final) | `feature_check.py <worktree>` | **0**, all rows PASS | `gate-2-refactor.log` |
| 4b patch (final) | `git diff --cached -- src/core/ControlCommandsVcaEdit.cpp src/core/ControlCommandsVcaShared.h > LOGS/fix-final.patch` (76 lines) | 0 | `fix-final.patch` |
| 4b revert / RED run | `git apply -R LOGS/fix-final.patch`; build; `ctest -R ControlVcaEditGroupsTest` | 0 / 0 / **8** | `build-7-reverted-final.log`, `test-8-reverted-final.log` |
| 4b reapply / GREEN run | `git apply LOGS/fix-final.patch`; build; same ctest | 0 / 0 / **0** | `build-8-reapplied-final.log`, `test-9-reapplied-final.log` |

RED/4b-reverted failure text: `FAIL! : ControlVcaEditGroupsTest::aLockedMoveThatWouldPushA
PeerBeforeTheSongStartWritesNothing() '!refused.ok' returned FALSE. (a locked move pushed a peer
before the song start)` with `Totals: 9 passed, 1 failed`. (Note: the first family run,
`test-3-family.log` exit 8, was three binaries not yet built in this tree - "Not Run" - not a code
failure; after building them, `test-4-family.log` is 5/5 exit 0.)

## Self-check

- **Decision with evidence:** REAL - `ControlCommandsVcaEdit.cpp` (base `:110-142`) applied the delta
  with no resulting-position check; `ControlCommandsVcaShared.h:264-266` clamps a below-zero
  destination to tick 0; RED proved the command succeeded. Cited above.
- **Regression test fails without / passes with the fix:** RED exit 8 (`test-1-red.log`); final-patch
  4b: reverted exit 8 (`test-8-reverted-final.log`), reapplied exit 0
  (`test-9-reapplied-final.log`); `ctest -R ControlVca` exit 0, 5/5 (`test-7-family-refactor.log`)
  on the final code.
- **Deterministic:** fixed tick constants (anchor 100 -> 0, peer 0; boundary peer 50 -> 0); no
  wall-clock, sleeps, threads or races.
- **Fix at the cause, complete:** one preflight (`checkMoveDestinations`, called by `editMove` before
  any write) covering the anchor and every `clipsInSpan` member - the exact set the move loop moves
  (same span, same clips). Siblings `edit_trim` (already preflights), `edit_split`, `edit_slip`,
  `edit_fade` verified not to move a start below 0; family suite green.
- **No collateral damage:** refusal fires only below tick 0 (unrepresentable by `Clip::movePosition`
  anyway); in-range, past-`MaxSongLength` and tick-max-clamped moves unchanged; no loader/serializer
  touched; old projects load exactly as before.
- **Realtime/undo/commands:** control-thread handler only; no new allocation/lock/log on any audio
  path; checkpoints and the merged one-undo-step contract unchanged; no command added, schemas
  unchanged (description text only).
- **Gates:** `feature_check.py` unpiped exit 0, every row PASS, on the final code
  (`gate-2-refactor.log`; CCN: `editMove` 10, `checkMoveDestinations` 6, test slot 4).
- **Registration:** no new product file; both product files and the test file are existing
  registered sources - nothing to add to `fork-sources.txt` / `upstream-modifications.txt`.
- **Submit check:** first run exit 1 (`check-1-submit.log`) - its CCN-14 FAIL is fixed by the helper
  extraction and its three commit-dependent FAILs cleared when the commit landed. Final run on the
  committed tree: `submit_check.py <worktree> 311` exit **0**, every row PASS, `RESULT: PASS -
  submit` (`check-3-committed.log`). The `?` items are answered by the bullets above; the sibling
  item it lists is answered here: `vca.edit_trim` already preflights (ControlCommandsVcaEditMore.cpp:
  219-229); `vca.edit_split` cuts at a schema-bounded tick strictly inside the anchor, `vca.edit_slip`
  moves only content offsets, `vca.edit_fade` sets lengths - none moves a clip start below 0;
  `vca.assign`, `vca.color_members`, `vca.create`, `vca.get_state`, `vca.list`, `vca.remove`,
  `vca.rename`, `vca.set_gain`, `vca.set_links` (ControlCommandsVcaNest.cpp), `vca.set_mute`,
  `vca.set_phase_lock`, `vca.set_solo`, `vca.track_add`, `vca.track_remove`, `vca.unassign` touch
  channels, gain, colour or membership - no tick arithmetic. The full `ControlVca` family (5/5,
  `test-7-family-refactor.log`) covers all of them unchanged.

## Other findings

- The same silent-clamp in `moveLockedClip` parks a below-zero destination at tick 0 for any future
  caller that skips the preflight; the helper's clamp is retained for the tick-max end (new-p22-87).
  A defensive refusal inside the helper would require threading an error out of it - left as is.
- `editMove`'s own `spanEnd = max(endPosition(), from + 1)` (`ControlCommandsVcaEdit.cpp:111` base)
  overflows when the anchor sits at `tick_t::max()`; noted already in cluster-new-p22-87, needs
  corrupt-file data, left for its own unit.
