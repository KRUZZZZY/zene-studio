FALSE-POSITIVE

# Cluster new-p22-26: Low-latency addChannel can recurse infinitely on send loops

## Verdict evidence

The finding claims the sends recursion in `addChannel` relies on the mixer refusing
send loops, so a loop would recurse until stack overflow. On this branch the recursion
carries its own visited guard, inserted **before** the sends are followed:

- `src/core/ControlCommandsLowLatency.cpp:89-97` (`addChannel`):
  - `:93` `if (out->contains(&channel->m_fxChain)) { return; }` — a channel already
    expanded on this walk is cut before its sends are followed again.
  - `:94` `out->insert(&channel->m_fxChain);` — the channel is marked visited before
    the rack loop (`:95`) and before the sends recursion (`:96`).
  - `:96` `for (const MixerRoute* send : channel->m_sends) { addChannel(send->receiverIndex(), out); }`
  - The comment at `:93` ("the mixer refuses send loops besides") names the mixer rule
    as a second defence, not the only one.
- The visited key is a per-channel member: `include/Mixer.h:84` declares
  `EffectChain m_fxChain;` inside `MixerChannel`, and `mixerChannel(int)`
  (`include/Mixer.h:695-700`) returns `m_mixerChannels[_ch]`, a distinct heap object
  per channel. So "chain already in the set" is exactly "channel already expanded":
  each distinct channel expands at most once, the visited set grows monotonically and
  is bounded by `numChannels()`, and a cycle A -> B -> A terminates at the second
  arrival at A (`:93` returns before `:96` is reached again). Infinite recursion is
  impossible in this function regardless of the routing graph.
- Real send loops do exist on this branch and are not covered by the mixer's refusal:
  the cycle-permitted submode accepts a loop-closing send as a feedback route
  (`include/Mixer.h:451-459` on `MixerRoute::feedback()`, `:836-842` on
  `feedbackMode()`/`setFeedbackMode()`). The guard above is what makes
  `transport.low_latency` safe on such a graph, which the pin test below proves
  end-to-end (it asserts the loop-closing send really is a feedback send).
- History: the sends recursion and the `:93` guard landed in the same hunk
  (`git show da48346fe1 -- src/core/ControlCommandsLowLatency.cpp` adds both the
  `out->contains` line and the `m_sends` loop); the parent version had no sends
  recursion at all. There was no unguarded interval on this branch to fix, hence
  FALSE-POSITIVE rather than ALREADY-FIXED.

Sibling send-graph walks checked, same insert-before-recurse idiom:

- `Mixer::checkInfiniteLoop(from, to, visited)` — `src/core/Mixer.cpp:2048-2052`
  cuts a revisited channel; `:2044-2047` comments the feedback-cycle case explicitly.
- `MixerChannel::unmuteSenderForSolo` — `src/core/Mixer.cpp:599` inserts `this` into
  `senderVisited` and returns on revisit; `unmuteReceiverForSolo` — `:623`, same shape.
- `include/Mixer.h:350-354` states the rule for those walks: feedback mode permits
  real cycles, so each walk expands a channel at most once per direction.
  `addChannel` follows the same rule via the fxChain key.

## Reproduction (pin test, unchanged product code)

`tests/src/core/MixerListenTest.cpp:352-392`, new slot
`lowLatencyTerminatesOnAFeedbackSendLoop`: builds channels 1 (A) and 2 (B), puts a
1000-frame `partd::LatentDelayEffect` on B's fx chain, enables feedback mode, creates
A -> B and the loop-closing B -> A, then calls `transport.low_latency`
(`enabled`, `max_ms` 1, `scope` all). It asserts the loop send is a feedback send, the
command returns ok, B's latent effect is bypassed (`dontRun()` — the walk reached B
through the loop), and `enabled:false` restores it. Cleanup as in the neighbouring
feedback test: probe removed/deleted, feedback mode off, project cleared, channels
1..3 re-created for later slots. Registered in `tests/upstream-modifications.txt`
(last line). No product file is changed.

Test matrix:

- Normal path: the same slot verifies ordinary low-latency behaviour on the looped
  graph (bypass on, restore on off); `scope:all` is the path that walks every
  channel's sends.
- Failure: ordinary send created, loop-closing send created and `feedback()` true —
  i.e. a real cycle, not a refused send.
- Exhaustion/revisit: A -> B -> A revisits A; the walk must cut there and still have
  reached B's chain (asserted via `bypassed`).
- Reconfiguration: feedback mode switched off, low-latency switched off (effect
  restored), project cleared.
- Audio thread: no product change; the slot drives the control command on the test
  thread (one `renderNextPeriod()` to settle the probe's reported latency, as the
  neighbouring latent-effect tests do). Nothing new runs per period.
- Platform: the existing Qt test target `MixerListenTest` builds and runs in this
  worktree (see commands).

Sensitivity (mutation probe, not committed): deleting the `:93` guard line makes the
pin slot die with a stack-overflow segfault (EXIT=139, `test-3-mutation.log`), so the
test does catch the defect pattern if the guard is ever removed. The guard was then
restored verbatim; `git diff -- src/core/ControlCommandsLowLatency.cpp` is empty.

## Commands and EXIT codes

Run from the worktree root unless noted. Logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-26.r1/logs/`.

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target MixerListenTest -j4` | 0 | `build-1.log` |
| 2 | `ctest -R '^MixerListenTest$' --output-on-failure` (from `build/tests`) | 0 | `test-1.log` (1/1 passed) |
| 3 | `./MixerListenTest lowLatencyTerminatesOnAFeedbackSendLoop -v2` (from `build/tests`) | 0 | `test-2-pin.log` (PASS, all five QVERIFYs) |
| 4 | mutation: guard line removed, rebuild same target | 0 | `build-2-mutation.log` |
| 5 | `timeout 120 ./MixerListenTest lowLatencyTerminatesOnAFeedbackSendLoop` (mutation build) | 139 | `test-3-mutation.log` (segfault, stack overflow) |
| 6 | guard restored; `git diff -- src/core/ControlCommandsLowLatency.cpp` empty | 0 | (no output) |
| 7 | `cmake --build build --target MixerListenTest -j4` | 0 | `build-3.log` |
| 8 | `ctest -R '^MixerListenTest$' --output-on-failure` (from `build/tests`) | 0 | `test-4.log` (1/1 passed) |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` (8 PASS rows, RESULT: PASS) |

RED/GREEN (procedure 4b) does not apply in the usual sense: there is no product
change to revert. The pin passes on the unchanged product code — the expected result
for a behaviour that already holds — and commands 4-5 show it fails (crashes) when
the guard that provides the behaviour is removed.

Not run: `InstrumentLatencyPdcTest` / `InstrumentLowLatencyMonitorTest` (the other
`transport.low_latency` suites). No product code changed, so their behaviour cannot
move; the changed test family is `MixerListenTest`, run above.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it
   (exit codes).** There is no product change to revert — the verdict is that no
   defect exists. The equivalent evidence: the pin passes on the unchanged product
   code (commands 1-3 and 7-8, EXIT=0), and with the one guard line that provides
   the behaviour removed it dies with a stack-overflow segfault (commands 4-5,
   EXIT=139). So the test fails when the protective behaviour is removed and passes
   when it is present.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** Yes: fixed
   channels/sends, one `renderNextPeriod()` settle as in neighbouring tests, no
   clocks, sleeps or threads. The injected values are the feedback-mode loop
   A -> B -> A and the 1000-frame probe effect against a 1 ms threshold.
3. **The fix is at the cause and complete: every caller and sibling checked.** No
   code change was warranted. Siblings `checkInfiniteLoop` (`Mixer.cpp:2048-2052`)
   and the solo walks (`Mixer.cpp:599`, `:623`) already use
   visited-insert-before-recurse; `addChannel` (`ControlCommandsLowLatency.cpp:93-96`)
   matches them, and its only callers are `chainsInScope` (`:100-113`), all passing
   the same visited set.
4. **No collateral damage: old projects still load, no added limit hits other
   callers.** No product file changed (`git diff` on
   `ControlCommandsLowLatency.cpp` empty after the mutation probe) and no limit or
   check was added; saved/loaded projects and all existing behaviour are untouched.
   Only a test slot and its registration line were added.
5. **Verdict evidence (FALSE-POSITIVE code/contract).**
   `src/core/ControlCommandsLowLatency.cpp:89-97` (insert-before-recurse at `:93-94`,
   sends at `:96`), `include/Mixer.h:84` (per-channel `m_fxChain`), `:695-700`
   (distinct channel objects), `:451-459` and `:836-842` (feedback loops are real
   and permitted — the guard, not a mixer refusal, is what cuts them); commit
   `da48346fe1` landed guard and recursion together; pin run `test-2-pin.log`,
   mutation `test-3-mutation.log`.
6. **Audio thread / undo / commands.** Nothing added to any audio path; no control
   command added or changed (snapshot canary unaffected — `feature_check` PASS
   includes no-tautology and the other gates). `transport.low_latency` remains
   session state; the pin also checks off restores the effect.
7. **Old projects load as before.** Unchanged: no product code.
8. **Portability.** The slot uses only idioms already in `MixerListenTest.cpp`
   (`setFeedbackMode`, `createChannelSend`, `partd::LatentDelayEffect`, `run(...)`).
9. **Registration and gates.** `tests/upstream-modifications.txt` gained the
   `MixerListenTest.cpp` line (file ends with newline); `feature_check.py` EXIT=0,
   all rows PASS (`gates-1.log`).

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-26`
→ EXIT=0 (`submit-1.log`): commits PASS, working tree clean PASS, report PASS, tests
PASS (claim-only closure), gates PASS; RESULT: PASS - submit. Its five ASK items are
answered by Self-check items 1-5 above.

## Other findings

- Depth, not cycles: `addChannel` recursion depth is bounded by the number of
  distinct channels on one sends path, so termination on cycles is proven, but a
  pathological acyclic chain of tens of thousands of channels would still recurse
  that deep. That is not this finding (which is about loops), the sibling walks have
  the same shape, and no reachable overflow was demonstrated; converting to an
  explicit stack would be hardening, so it is left as a follow-up note here rather
  than changed in this unit.
