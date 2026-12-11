FIXED

# Cluster 311: a locked peer clip could be moved outside the song range

Finding (Luna patrol): `src/core/ControlCommandsVcaShared.h:239-240` - "The requested anchor position is
bounded, but the command does not validate the resulting positions of other locked clips. A peer clip
starts at tick 0 and overlaps an anchor at tick 100. Moving the anchor to tick 0 applies delta -100 and
moves the peer to tick -100. Fix: preflight every resulting position and refuse the edit if any falls
outside the supported song range."

Round 1 fixed the below-zero end. Review sent it back: the UPPER end was missing - a peer destination
past `tick_t::max()` still succeeded and clamped, silently changing the locked offset instead of
refusing. This report covers both rounds (round-1 logs are in the `311.r1` run folder; round-2 logs
below).

## Decision: REAL (verified in this session)

- The anchor's destination is schema-bounded: `vca.edit_move`'s `position` is
  `integerProperty(0, MaxSongLength)` (`src/core/ControlCommandsVcaEdit.cpp` argsSchema) and arguments
  are schema-validated before the handler (`ControlRegistry.cpp:251`).
- The handler captured the anchor span, computed `delta = to - from`, and moved the anchor plus every
  member clip in `clipsInSpan` by that delta with NO check on any resulting position (base
  `9e83f6734b`).
- `moveLockedClip` (`src/core/ControlCommandsVcaShared.h:264-266`) computes the destination in 64 bits
  and clamps it into `[0, tick_t::max()]` (the unit-new-p22-87 wrap fix), so a destination outside the
  type is silently parked on the boundary (`Clip::movePosition` also clamps below zero,
  `src/core/Clip.cpp:297`): the lock's offset breaks while the command reports success. Both RED runs
  below prove it (`'!refused.ok' returned FALSE` at each end).
- Sibling precedent in the same surface: `vca.edit_trim` refuses the whole lock when any locked clip's
  planned start would be `< 0` (`src/core/ControlCommandsVcaEditMore.cpp:219-229`), and the single-clip
  `clip.move` refuses a destination end past `tick_t::max()` (`src/core/ControlCommandsClip.cpp:208-214`).
  The locked move was the one path missing both bounds.

## Change (product: two files)

- `src/core/ControlCommandsVcaShared.h`: `checkMoveDestinations()` beside `checkLockable()` preflights
  every planned destination of a locked move - the anchor clip and every member clip in
  `clipsInSpan(member, from, spanEnd)` - in 64 bits. A destination `< 0` OR `> tick_t::max()` yields a
  typed `Refused` naming the anchor track, the requested position, the member track and the offending
  destination ("before the song start" / "past the largest tick - so the locked move is refused and
  nothing moved"). Round 1 added the lower bound; round 2 adds the upper bound, worded after
  `clip.move`'s own refusal.
- `src/core/ControlCommandsVcaEdit.cpp`, `editMove`: calls the preflight after `checkLockable` and the
  span/delta capture, before any `addJournalCheckPoint` or `movePosition`, so a refused lock writes
  nothing at all. The command description now states both refusals (result/args schemas unchanged; no
  new command, so the ControlCommandsSnapshot canary is untouched).

(The preflight lives in the shared helper because an inline version took `editMove` to CCN 14;
`submit_check.py` flagged it. Final CCN: `editMove` 10, `checkMoveDestinations` 7, new test slots 5
each - all at or under the gate's 10.)

No collateral damage: the preflight refuses only destinations the type cannot carry (below 0 or past
`tick_t::max()` - both unrepresentable by `Clip::movePosition` anyway). Boundary destinations are
inclusive and still move: exactly tick 0 (lower slot) and exactly `tick_t::max()` (near-tick-max slot).
Every representable move - including past-`MaxSongLength` destinations a loaded project can carry - is
bit-for-bit unchanged. Loading and saved data are untouched; old projects load exactly as before. No
audio-thread code is touched; undo stays the one merged checkpoint step; no control command is added.

Siblings checked: `vca.edit_trim` already preflights `s < 0` (above). `vca.edit_split` cuts at a
schema-bounded tick strictly inside the anchor (`ControlCommandsVcaEditMore.cpp` `inside()` check),
`vca.edit_slip` moves only content offsets, `vca.edit_fade` sets lengths - none moves a clip start
outside the range, and all four plus `edit_move` are green in the family run below.
`moveLockedClip`'s only caller is `editMove`, now after the preflight.

## Resolving the tick-max test conflict (round 2)

The pre-existing slot `aLockedMoveNearTickMaxDoesNotWrapTheMember` (unit new-p22-87) asserted that a
member destination PAST `tick_t::max()` clamps to the top and the move succeeds. The review requires
that case to refuse - the two contracts cannot both hold for that fixture, and this unit is not a
test-repair job, so no assertion was changed or deleted. Instead the slot's FIXTURE moved one step
down to the boundary its name always described: `memberStart` is now `tickMax - MaxSongLength`, so
the same delta (`MaxSongLength`, to the schema's top) lands the member at EXACTLY `tick_t::max()`.
Every assertion is verbatim and still true: `moved.ok`, `delta == MaxSongLength`,
`moved_count == 2`, anchor at `MaxSongLength`, member at `tickMax` (not tick 0), and ONE undo
restoring both. The genuinely-overflowing case (one tick further, `memberStart =
tickMax - MaxSongLength + 1`, destination `tickMax + 1`) is owned by the new slot
`aLockedMovePastTickMaxRefusesAndWritesNothing`, which asserts the refusal and that nothing moved.
The slot's contract - the member never wraps to tick 0 - holds at the boundary by representation and
beyond it by refusal.

## Test

`tests/src/core/ControlVcaEditGroupsTest.cpp` (existing registered suite), three relevant slots:

- `aLockedMoveThatWouldPushAPeerBeforeTheSongStartWritesNothing` (round 1): anchor at 100, peer at 0;
  move to 0 refuses (`Refused`, "before the song start"), both untouched. Boundary leg: peer at 50,
  move anchor to 50 - both move, peer lands exactly on 0, ONE undo restores both.
- `aLockedMoveNearTickMaxDoesNotWrapTheMember` (pre-existing, fixture at the boundary, assertions
  unchanged): member destination exactly `tick_t::max()` succeeds; one undo restores both.
- `aLockedMovePastTickMaxRefusesAndWritesNothing` (round 2, new): member destination `tick_t::max() + 1`
  refuses (`Refused`, "past the largest tick"), anchor AND peer untouched - proving a refused edit
  writes nothing (no checkpoint, no partial move).

Deterministic: fixed tick constants (`tickMax`, `tickMax - MaxSongLength`, `tickMax - MaxSongLength + 1`,
`MaxSongLength`); no timers, threads, sleeps or audio device; fixtures built through
`Clip::changeLength`/`Clip::movePosition`, the calls the project loaders make.

Test matrix: normal path (existing slots) | below-zero failure + exact-0 boundary (round-1 slot) |
exact-tickMax boundary (pre-existing slot) | past-tickMax overflow refusal, nothing written (new slot) |
lock-off/outsider/single-member refusals (existing slot) | audio thread untouched | platforms:
qint64/`std::numeric_limits` only, Qt 5.15/Qt 6 and MSVC clean.

## Commands and exit codes

Log folder `LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/311.r2/logs` (round 2; round-1 logs
under `311.r1/logs`).

| Step | Command | Exit | Log |
|---|---|---|---|
| RED build | `cmake --build build --target ControlVcaEditGroupsTest -j4` | 0 | `build-1-red.log` |
| RED run | `ctest -R ControlVcaEditGroupsTest --output-on-failure` (from `build/tests`) | **8** | `test-1-red.log` |
| GREEN build | same, fix applied | 0 | `build-2-green.log` |
| GREEN run | same ctest | **0** | `test-2-green.log` |
| Family build | `cmake --build build --target zene ControlVcaCommandsTest ControlVcaNestTest ControlVcaLockedEditsTest -j4` | 0 | `build-3-family.log` |
| Family run | `ctest -R "ControlVca" --output-on-failure` | **0** (5/5) | `test-3-family.log` |
| 4b patch | `git diff -- src/core/ControlCommandsVcaEdit.cpp src/core/ControlCommandsVcaShared.h > LOGS/fix.patch` (55 lines) | 0 | `fix.patch` |
| 4b revert / RED run | `git apply -R LOGS/fix.patch`; build; ctest | 0 / 0 / **8** | `build-4-reverted.log`, `test-4-reverted.log` |
| 4b reapply / GREEN run | `git apply LOGS/fix.patch`; build; ctest | 0 / 0 / **0** | `build-5-reapplied.log`, `test-5-reapplied.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0**, all rows PASS | `gate-1-feature-check.log` |

RED/4b-reverted failure text: `FAIL! : ControlVcaEditGroupsTest::aLockedMovePastTickMaxRefusesAnd
WritesNothing() '!refused.ok' returned FALSE. (a locked move pushed a peer past tick_t's top and
clamped it)` with `Totals: 10 passed, 1 failed` - the re-pointed boundary slot passes without the
product change (it guards the wrap contract), only the new overflow slot needs the fix.

## Self-check

- **Decision with evidence:** REAL - the handler applied the delta with no resulting-position check
  (base); `moveLockedClip` clamps out-of-type destinations to the boundary; RED proved success at
  both ends (`'!refused.ok' returned FALSE`, round 1 below-zero and round 2 past-tickMax).
- **Regression test fails without / passes with the fix:** round 2 RED exit 8 (`test-1-red.log`);
  final-patch 4b: reverted exit 8 (`test-4-reverted.log`), reapplied exit 0
  (`test-5-reapplied.log`); `ctest -R ControlVca` exit 0, 5/5 (`test-3-family.log`).
- **Deterministic:** fixed tick constants (`tickMax`, `tickMax - MaxSongLength`,
  `tickMax - MaxSongLength + 1`); no wall-clock, sleeps, threads or races; no skip macros anywhere.
- **Fix at the cause, complete:** one preflight (`checkMoveDestinations`, called by `editMove` before
  any write) covering the anchor and every `clipsInSpan` member - the exact set the move loop moves -
  at BOTH bounds. Siblings: `edit_trim` (preflights), `edit_split`, `edit_slip`, `edit_fade` (no start
  movement outside the range), `clip.move` (already refuses past-tickMax) - all consistent; family
  suite green.
- **No collateral damage:** refusal fires only outside `[0, tick_t::max()]`, which `movePosition`
  cannot represent anyway; boundary destinations (exactly 0, exactly `tick_t::max()`) still move;
  past-`MaxSongLength`-but-representable moves unchanged; no loader/serializer touched. The one
  behaviour change beyond the boundary is the requested one: past-`tick_t::max()` destinations now
  refuse instead of clamp (matching `clip.move`), and the pre-existing slot's assertions are
  preserved verbatim at the representable boundary (see the conflict section).
- **Realtime/undo/commands:** control-thread handler only; no new allocation/lock/log on any audio
  path; checkpoints and the merged one-undo-step contract unchanged; no command added, schemas
  unchanged (description text only).
- **Gates:** `feature_check.py` unpiped exit 0, every row PASS (`gate-1-feature-check.log`; CCN:
  `editMove` 10, `checkMoveDestinations` 7, test slots 5).
- **Registration:** no new product file; both product files and the test file are existing registered
  sources - nothing to add to `fork-sources.txt` / `upstream-modifications.txt`.
- **Sibling commands** (as `submit_check.py` lists them): `vca.edit_move` is the changed command;
  `vca.edit_trim` already preflights; `vca.edit_split`/`edit_slip`/`edit_fade` never move a clip
  start; `vca.assign`, `vca.color_members`, `vca.create`, `vca.get_state`, `vca.list`, `vca.remove`,
  `vca.rename`, `vca.set_gain`, `vca.set_links`, `vca.set_mute`, `vca.set_phase_lock`, `vca.set_solo`,
  `vca.track_add`, `vca.track_remove`, `vca.unassign` touch channels, gain, colour or membership -
  no tick arithmetic. All green in the family run.

## Other findings

- The clamp in `moveLockedClip` is retained as a belt-and-braces guard for the type boundary; the
  preflight is what makes it unreachable from `vca.edit_move`. A future caller of the helper must
  preflight the same way (helpers in this header document that beside `checkLockable`).
- `editMove`'s own `spanEnd = max(endPosition(), from + 1)` overflows when the anchor sits at
  `tick_t::max()`; noted in cluster-new-p22-87, needs corrupt-file data, left for its own unit.
- Round-2 note: an untracked `Testing/` directory was present before review and left intact (the
  committed tree carries no untracked files from this unit).
