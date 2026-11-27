FIXED

# cluster new-p9-285: Feedback sends bypass post-fader inserts

Verdict: REAL, fixed.

## Diagnosis (evidence from this branch before the fix)

- `src/core/Mixer.cpp` `MixerChannel::doProcessing`: the sender wrote every feedback snapshot
  (`senderRoute->writeFeedback( m_buffer, fpp )`, then at ~line 1011) before
  `updatePostFaderBuffer` and before `m_postInserts.process(...)`. So the snapshot was the pre-fader,
  pre-insert block.
- `src/core/MixerPostInserts.cpp` `bakedFor()` returned `false` for every feedback route, so the receiver
  multiplied that snapshot by the sender's raw fader (`faderValue`/`faderBuffer`). The receive loop
  (`src/core/Mixer.cpp` ~line 898) reads `senderRoute->feedbackCommitted()` for a feedback route instead of
  `postinserts::sendSource()`.
- Result: an ordinary post-fader send of a sender with post-fader devices gets fader x devices. A
  feedback (cycle-permitted) post-fader send of the same sender gets the fader only, and the devices are
  skipped. A limiter placed after the fader to tame a loop therefore never sees the loop.
- The old header contract ("a feedback send keeps the pre-fader snapshot it always carried",
  `include/MixerPostInserts.h`) wrote this down, but it was a shortcut rather than an intended behaviour.
  Before MX-082 the loop delivered fader x signal, the same as an ordinary send, and MX-082 broke that
  match. The probable reason for the exclusion: the receiver of a feedback edge can run at the same time
  as the sender's worker, so it cannot read the sender's live `m_postInserts.baked()`. That flag also
  describes the current period, while the snapshot belongs to the previous one.

## Fix (at the cause)

- `src/core/MixerPostInserts.cpp:119` `postinserts::writeFeedback(sender, frames)` is new. It runs on the
  sender's worker after the post-fader inserts (`src/core/Mixer.cpp:1022`, replacing the old loop before
  the fader). Each feedback send gets the source an ordinary send of its kind reads (`sendSource` rule):
  - a post-fader send gets the baked buffer (`m_buffer`);
  - a pre-fader send gets the kept pre-fader copy (`m_postInserts.preFader()`).
  It also passes the route a `baked` flag.
- `include/Mixer.h:450,454,487` and `src/core/Mixer.cpp:277,318`: `MixerRoute` keeps the baked flag next to
  the snapshot, through the same intermediate -> committed path as the quiet flag:
  - `writeFeedback` writes it;
  - `clearFeedback` and `setFeedback` reset it;
  - `commitFeedback` publishes it in `prepareMasterMix`, while no worker runs.
- `src/core/MixerPostInserts.cpp:46` `bakedFor()`: for a feedback route, read
  `route->feedbackCommittedBaked()`, never the sender's live flag. As a result `faderValue` and
  `faderBuffer`, plus every caller (the stereo receive branches, `addPannedSend` in `MixerSendPan.cpp:75`,
  and `stereoSendGain` in `MixerSurroundMix.cpp:87`), treat a baked snapshot as carrying the fader.
- Sibling: `src/core/MixerStrip.cpp:156` `sendLevel()` (the send meter) also excluded feedback routes from
  the baked peak. It now matches what the send carries.
- `include/MixerPostInserts.h:55,109`: the contract comment and the declaration are updated.

Behaviour without post-fader devices is unchanged, bit for bit:
- `process()` returns before touching `m_buffer` while the chain is empty.
- Nothing between the old and new write points writes `m_buffer`. `updatePostFaderBuffer` writes
  `m_postFaderBuffer` (`src/core/Mixer.cpp:698`). `writeSidechainTaps` reads.
  `recordertaps::channelAt` takes `const MixerChannel&` (`src/core/RecorderTaps.cpp:168`).
- The flag stays false, so the receiver applies the fader exactly as before. The test's second half
  checks this (snapshot 1.0, fader 0.5).

Realtime: the new code runs on the audio thread but only copies into the route's preallocated vector and
writes a bool. It does not allocate, lock or log. Concurrency (local TSan does not run on this box, so this
is reasoned, not tool-checked): the sender worker writes only the intermediate flag. `prepareMasterMix`
copies it while no worker runs, and the receiver reads only the committed copy, which is the existing
#709 rule. Before the fix, the receiver evaluated `sender.m_postInserts.baked()` first even for feedback
routes, which was a racy read whose result was then discarded. That read is now gone. No control commands
were added, and no save format changed.

## Regression test

`tests/src/core/W3EngineTest.cpp:474` `feedbackSendCarriesThePostFaderInserts`:
1. Sets up a loop A->B (amount 0, only closes the loop) and a feedback edge B->A.
2. Sets B's fader to 0.5, renders one silent period to use up the setter's one-period ramp, and adds a
   0.5 post-fader device.
3. Renders 1.0 into B and commits the snapshot. The loop delivers
   `feedbackCommitted()[3][0] * faderValue(B, edge)`, which must be 0.25 (1 x fader 0.5 x device 0.5).
4. Reconfiguration: removes the device and renders again. The snapshot must be 1.0 and the fader 0.5,
   the old behaviour exactly.

No timing, sleeps or threads are involved.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-285.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED (test only, before fix) | `cmake --build build --target zene W3EngineTest -j4 > logs/build-1-red.log` | 0 |
| RED | `ctest -R W3EngineTest --output-on-failure > logs/test-1-red.log` | 8 (1 failed: withDevice 0.5, expected 0.25) |
| full build attempt | `cmake --build build -j4 > logs/build-3-green-full.log` | 97 (bunny-guard: full builds refused, named targets only) |
| GREEN build (12 targets) | `cmake --build build -j4 --target zene W3EngineTest MixerStripTest ... MixerBusFreezeTest > logs/build-4-green.log` | 0 |
| first GREEN run | `./W3EngineTest feedbackSendCarriesThePostFaderInserts > logs/test-4a-green-single.log` | 1 (0.497: the fader setter's ramp; the test now spends that ramp first) |
| 4b reverse | `git diff -- include/Mixer.h include/MixerPostInserts.h src/core/Mixer.cpp src/core/MixerPostInserts.cpp src/core/MixerStrip.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b red build | `cmake --build build -j4 --target zene W3EngineTest > logs/build-5-red.log` | 0 |
| 4b RED | `./W3EngineTest feedbackSendCarriesThePostFaderInserts > logs/test-5-red.log` | 1 (`Actual (withDevice): 0.5`, `Expected (0.25f): 0.25`, W3EngineTest.cpp(532); Totals 2 passed, 1 failed) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b green build | `cmake --build build -j4 --target zene W3EngineTest > logs/build-6-green.log` | 0 |
| 4b GREEN | `./W3EngineTest feedbackSendCarriesThePostFaderInserts > logs/test-6-green.log` | 0 (Totals 3 passed, 0 failed) |
| GREEN ctest | `ctest -R W3EngineTest --output-on-failure > logs/test-6b-green-ctest.log` | 0 (100% passed out of 1) |
| family build | `cmake --build build -j4 --target zene W3EngineTest MixerStripTest MixerToolsTest MixerListenTest MixerRoutingBackwardCompatTest MixerConcurrencyTest PdcMixerTest SurroundTest MixingRoutingTest PhaseDSidechainTest MixerAbRegressionTest MixerBusFreezeTest > logs/build-7-family.log` | 0 |
| family ctest | `ctest -R "W3EngineTest\|MixerStripTest\|...\|MixerBusFreezeTest" --output-on-failure > logs/test-7-family.log` | 0 (100% tests passed out of 12) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log` | 1, see below |

Gates (procedure step 5): BLOCKED by the environment, not by this change. `feature_check.py` stops at its
own baseline preparation (`feature_check.py:60`, `git -C .../gate-baselines/tree checkout -q --detach
23cd3568d9...`), which the lane's bunny-guard refuses with exit 97 ("not allowed in a Bunny lane").
No PASS/FAIL table was produced (`logs/gates-1.log`). The brief says to report a refused command and not
work around it. Checked by hand:
- The two new functions are well under CCN 10: `postinserts::writeFeedback` has one loop, one `if`, two
  `&&` and one `?:`, about 6. `bakedFor` is about 3.
- `doProcessing` lost a loop and an `if`.
- No new file was added. `MixerPostInserts.cpp` is about 135 lines.
- `include/Mixer.h` and `src/core/Mixer.cpp` are registered in `tests/upstream-modifications.txt` with
  this cluster's reason (the file ends with a newline). The other changed files are already in
  `tests/fork-sources.txt`.

The full test suite (all of ctest) was not run: only named-target builds are allowed, so only the 12 mixer
targets above were rebuilt and run.

Delegation:
- Sonnet wrote the regression test and ran the first RED build and ctest. I then changed the A->B amount to
  0 and added the ramp warm-up period.
- Haiku: the first run tried the full build (refused by the guard). The second built the 12 named targets
  and ran the tests. The third ran the 4b reverse/rebuild/RED, then re-apply/rebuild/GREEN sequence. The
  fourth rebuilt and ran the 12-test mixer family.
- DeepSeek was not used.
- I did the diagnosis, the fix itself (about 30 lines in files I already had open), the reviews, the
  registration, the report and the commit.

## Self-check

(see below; filled from submit_check.py output)

## Other findings

- `src/core/MixerSurroundMix.cpp:92` `sideSendGain()`: surround side channels of a send always take the raw
  fader and never pass the post-fader inserts, which the code says is intended. This was not changed here.
