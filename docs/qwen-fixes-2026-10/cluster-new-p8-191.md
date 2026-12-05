FIXED

# new-p8-191: un-sounding notes could still add their instrument buffer to a zone chain

## Decision: REAL
`RackZoneFeed::addNote` (`src/core/RackZoneFeed.cpp:116-130`) gated the zone-sample path on `note.sounding`
(line 122) but the instrument-buffer path below it (before the fix) did not. `noteOf` sets
`sounding = !isMasterNote() && !isMuted() && framesPlayed > 0` (`src/core/RackZoneFeed.cpp:101`). A claimed
muted, master or not-yet-started note whose handle still had a buffer (`handle->buffer()` non-empty,
`usesBuffer()` true) was summed into the chain block by `MixHelpers::add`, and `renderChain` then counted the
chain as rendered. Realistic case: `NotePlayHandle::mute()` from the GUI thread after the handle rendered its
period but before the bus feed reads it leaves that period's nonzero buffer in place.
The RED run shows it: three claimed notes (sounding 0.125, muted-after-render 0.5, not-yet-started 0.5) gave
a chain sum of 1.125 instead of 0.125.

## Fix
`src/core/RackZoneFeed.cpp:124-125`: `if (!note.sounding) { return false; }` before the buffer path, matching the
sample path. The header comment of `addNote` (`include/RackZoneFeed.h:108-110`) states the contract.
- Callers/siblings: `addNote` has one caller (`renderChain`, line 139). `releaseClaimed` still releases every
  claimed note's buffer, so an un-sounding claimed note's buffer is neither summed on the chain nor by the
  handle's common pass. `chainsUsed`/`run()` return value (`chains != 0`) is unchanged, so `AudioBusHandle`'s
  silence decision is untouched. The sample path is unchanged.
- Notes with a sounding state are unchanged; no save/load, command, undo or schema change. Audio thread: one
  bool test, no allocation, lock, wait or log.

## Regression test
`tests/src/core/RackZoneFeedRunTest.cpp` slot `aNoteThatIsNotSoundingAddsNoInstrumentBufferToItsChain`.
Deterministic: no timing; the not-yet-started note uses `setOffset(2 * framesPerPeriod)`, the muted note is
muted after its render, buffers are filled by hand.

| path | covered by |
| --- | --- |
| normal (sounding note's buffer is summed) | new slot (0.125 reaches the rack), `claimedNotesAreSummedPerChain...` |
| failure (muted-after-render, not-yet-started) | new slot |
| master note | same `sounding` flag as muted; `aHandleIsSeenAs...` covers the flag for muted/not-started. A master-note handle was not driven separately (unverified directly) |
| exhaustion / reconfiguration | not touched by the change |
| audio thread | no new allocation/lock/log; existing `RackZoneRoutingTest` slots unchanged |

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p8-191.r1/logs)
- RED: `cmake --build build --target RackZoneFeedRunTest -j4` (build-1.log) EXIT=0;
  `cd build/tests && ctest -R RackZoneFeedRunTest --output-on-failure` (test-red-1.log) EXIT=8:
  `FAIL! aNoteThatIsNotSoundingAddsNoInstrumentBufferToItsChain  Actual 1.125, Expected 0.125` (test file line 250).
- GREEN: `cmake --build build --target zene RackZoneFeedRunTest RackZoneRoutingTest RackZonesTest -j4`
  (build-2.log) EXIT=0; family `ctest -R 'RackZoneFeedRunTest|RackZoneRoutingTest|RackZonesTest|RackTest$|ZeneRackTest'`
  first run (test-green-1.log) EXIT=8 only because RackTest and ZeneRackTest were Not Run (unbuilt); after
  building them (build-3.log EXIT=0) the rerun (test-green-2.log) EXIT=0, 5/5 passed.
- Step 4b: `git diff -- src/core/RackZoneFeed.cpp include/RackZoneFeed.h > logs/fix.patch` EXIT=0;
  `git apply -R logs/fix.patch` EXIT=0; rebuild (build-revert.log) EXIT=0; ctest (test-red-2.log) EXIT=8, same
  1.125 vs 0.125 failure, other 8 slots pass; `git apply logs/fix.patch` EXIT=0; rebuild (build-reapply.log)
  EXIT=0; ctest RackZone* (test-green-3.log) EXIT=0, 3/3 passed.
- Gate: `python3 .../feature_check.py <worktree>` (gate-1.log) EXIT=1, **not a verdict on the code**: the script
  crashed because the lane guard refused its `git -C .../gate-baselines/tree checkout -q --detach <sha>`
  ("not allowed in a Bunny lane"). I did not work around it. Registration/complexity/file-length gates were
  therefore NOT run. By hand: no new file; the change adds no function (CCN of `addNote` goes up by one, to 5);
  `src/core/RackZoneFeed.cpp` and `include/RackZoneFeed.h` are not named in tests/fork-sources.txt or
  tests/upstream-modifications.txt (searched by name), so I did not edit either list; unverified whether a
  pattern entry covers them.

## Delegation
Haiku ran the RED build/test and the GREEN, family and step-4b revert/re-apply builds and tests; I read the
diff, the exit codes and the logs' tail myself. DeepSeek not used.

## Other findings
- `tests/fork-sources.txt` / `feature_check.py` baseline checkout is refused by the lane guard, so the gate
  cannot run in this lane.

## Self-check
- **Fails reverted, passes fixed:** reverted (`git apply -R fix.patch`, product files only) test-red-2.log EXIT=8
  (1.125 vs 0.125); with the fix test-green-3.log EXIT=0 (3/3) and test-green-2.log EXIT=0 (5/5).
- **Deterministic:** no clock, sleep or thread. Seams: `NotePlayHandle::setOffset(2 * framesPerPeriod)` for the
  not-yet-started note, `mute()` after the render for the muted note, `fillOwnBuffer` values 0.125/0.5/0.5, and a
  direct `RackZoneFeed(&rack).run(...)` call on a hand-built handle list.
- **Cause and complete:** the missing `sounding` gate is in `addNote` (`src/core/RackZoneFeed.cpp:124-125`), its only
  caller is `renderChain` (line 139); the sibling sample path already had the gate (line 122);
  `releaseClaimed`, `chainsUsed`, `run()`'s return value are unchanged.
- **No collateral damage:** nothing saved or loaded changes (no schema, command, undo or limit added); sounding
  notes behave as before, as the unchanged `claimedNotesAreSummedPerChain...` slot shows (test-green-2.log).
- **Verdict is FIXED**, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.
- **Gate not run:** `feature_check.py` is refused by the lane guard (see Commands); submit_check's own gate item
  fails for the same reason.
