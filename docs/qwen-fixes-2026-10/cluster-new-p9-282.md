ALREADY-FIXED

# cluster new-p9-282: Clearing voices can race with a note-on and leave voices active after stop

new-p9-282: ALREADY-FIXED

## Finding
`src/core/ModulationVoices.cpp:75` (historical): `clear()` set every slot to `Free`, including slots in `Writing`, so a
note-on that was filling a slot could publish it as `Live` after the clear, or a second worker could claim the slot
that was freed too early.

## Evidence that this branch already fixes it
This is the same defect as cluster new-p14-197. It was fixed by `0c03cbf6b8` ("a cleared voice pool retires claims in
flight instead of freeing their slots") and `75dd02968f` ("a claim takes only a slot nobody owns, judged at the
generation it reads"). `git merge-base --is-ancestor 0c03cbf6b8 HEAD` printed `ANCESTOR`. Its report is
`docs/qwen-fixes-2026-10/cluster-new-p14-197.md` (verdict FIXED).

The code on this branch:
- `src/core/ModulationVoices.cpp:128-134`: `clear()` writes no slot. It only bumps `m_generation`
  (`fetch_add`), so a slot in `Writing` stays owned by its worker.
- `src/core/ModulationVoices.cpp:58-68`: `claimable()` returns true only for `Free`, or for a `Live` voice of a strictly
  older generation. A `Writing` slot is never claimable, so two workers cannot fill the same slot.
- `src/core/ModulationVoices.cpp:94-109`: `publish()` stores `Live` stamped with the *claim's* generation. A note-on
  that spans a clear therefore publishes a retired voice.
- `src/core/ModulationVoices.cpp:30-44`, `:136-148`, `:150-160`: `find()`, `voice()` and `activeCount()` only see
  `Live` slots of the current generation. No voice from before the clear stays active, and retired slots can be
  claimed again (`claimable()`).
- Audio thread: `noteOn`/`noteOff`/`claim`/`publish` use only atomics and a bounded compare-exchange loop. Nothing
  allocates, locks or waits (`src/core/ModulationVoices.cpp:46-126`).

Existing regression tests that cover exactly the scenarios in this finding
(`tests/src/core/InstrumentRoutingTestParts1.h`):
- `clearingThePoolDoesNotHandOutAHalfFilledSlot` (line 431): claim, clear, then a second claim must not get the
  slot that is still being filled. Only the note claimed after the clear is live.
- `aClaimThatSpansAClearStaysOutOfThePool` (line 466): a claim published after a clear is not a voice
  (`activeCount() == 0`), and a full cleared pool hands out every slot again.
- `aStaleClaimSnapshotCannotTakeANewerVoice` (line 505): a stale claimer cannot steal a voice of the newer generation.
These were proven red without the fix and green with it in cluster new-p14-197.

## Commands run this session (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-282.r1/logs)
- `cmake --build build --target zene InstrumentRoutingTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`
  (log tail: `[100%] Built target InstrumentRoutingTest`)
- `cd build/tests && ctest -R InstrumentRoutingTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` ->
  `EXIT=0` (`100% tests passed out of 1`)
- `cd build/tests && ./InstrumentRoutingTest clearingThePoolDoesNotHandOutAHalfFilledSlot aClaimThatSpansAClearStaysOutOfThePool aStaleClaimSnapshotCannotTakeANewerVoice > .../logs/test-2.log 2>&1; echo EXIT=$?`
  -> `EXIT=0` (`Totals: 5 passed, 0 failed, 0 skipped, 0 blacklisted`; all three functions `PASS`)

No product code was changed, so there is no new regression test and no red/green patch run. The proof is a
code reference.

Delegation: Haiku ran the build, the ctest run and the direct per-function test run, and reported the exit codes. I
checked each one against the log tails. DeepSeek was not used: no edit or search was large enough to hand off. Sonnet
was unavailable.

## Other findings
- `include/ModulationVoices.h` (`stateWord`/`generationOf`): the slot word keeps only 30 bits of generation, but
  `m_generation` is a full 32-bit counter and `voice()`/`find()`/`activeCount()` compare
  `generationOf(state) != currentGeneration()`. After 2^30 clears no voice would match the current generation and
  per-voice modulation would stop. That many clears (transport stops, layer edits) is unrealistic in one session.
  Not fixed here.

## Self-check
- **Red without the fix, green with it:** not applicable. This session changed no product code (the diff is this
  report only), so there is no patch to reverse. The fix tests were proven red and green when the fix landed, in cluster
  new-p14-197 (`docs/qwen-fixes-2026-10/cluster-new-p14-197.md`, commits `0c03cbf6b8`, `75dd02968f`). In this session they are green:
  `./InstrumentRoutingTest clearingThePoolDoesNotHandOutAHalfFilledSlot aClaimThatSpansAClearStaysOutOfThePool aStaleClaimSnapshotCannotTakeANewerVoice`
  -> `EXIT=0`, `Totals: 5 passed, 0 failed` (logs/test-2.log). `ctest -R InstrumentRoutingTest` -> `EXIT=0`, `100% tests
  passed out of 1` (logs/test-1.log).
- **Deterministic:** yes. The tests run the interleaving on one thread through the `claim()`/`publish()` seam
  (`include/ModulationVoices.h`, private, opened to `InstrumentRoutingTest` by `friend`) and `currentGeneration()`.
  They make no wall-clock calls, use no sleeps and start no threads.
- **At the cause and complete:** the cause is `clear()` writing `Free` over `Writing` slots. On this branch `clear()`
  (`src/core/ModulationVoices.cpp:128-134`) writes no slot. Its siblings were checked and agree: `claimable()`
  (`:58-68`) never takes a `Writing` slot, `publish()` (`:94-109`) stamps the claim's generation, `noteOff()`
  (`:111-126`) frees only a `Live` slot it found, and `find()`/`voice()`/`activeCount()` (`:30`, `:136`, `:150`) only
  see the current generation. I made no change, so I checked no new callers.
- **No collateral damage:** this commit changes only this report. No product code, project format or limit changed.
  The gates pass: `feature_check.py` -> `EXIT=0`, `RESULT: PASS` (logs/gates-1.log).
- **ALREADY-FIXED evidence:** `src/core/ModulationVoices.cpp:128-134` (`clear()` only runs
  `m_generation.fetch_add`) and `src/core/ModulationVoices.cpp:58-68` (`claimable()` refuses `Writing`). Fix commit
  `0c03cbf6b8` is an ancestor of HEAD (`git merge-base --is-ancestor` printed `ANCESTOR`).
