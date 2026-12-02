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

`tests/src/core/MixerListenTest.cpp:289` `feedbackSendCarriesThePostFaderInserts` (moved there from
W3EngineTest.cpp, which the file-length gate then counted at 557 lines; W3EngineTest.cpp is back to its
base content):
1. Sets up a loop A->B (amount 0, only closes the loop) and a feedback edge B->A.
2. Sets B's fader to 0.5, renders one silent period to use up the setter's one-period ramp, and adds a
   0.5 post-fader device (`partd::FixedGainEffect`).
3. Renders 1.0 into B and commits the snapshot (`prepareMasterMix`). The loop delivers
   `feedbackCommitted()[3][0] * faderValue(B, edge)`, which must be 0.25 (1 x fader 0.5 x device 0.5).
4. Reconfiguration: removes the device and renders again. The snapshot must be 1.0 and the fader 0.5,
   the old behaviour exactly.

Deterministic: periods are rendered by hand (`mixToChannel` / `prepareMasterMix` / `masterMix`) with
constant inputs. There is no clock, sleep or thread.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-285.r1/logs, W = worktree)

Final proof (test in MixerListenTest.cpp, product fix in commit 7c490bc931):

| Step | Command | EXIT |
|---|---|---|
| green build | `cmake --build build -j4 --target zene MixerListenTest W3EngineTest > L/build-8-green.log` | 0 |
| green single | `./MixerListenTest feedbackSendCarriesThePostFaderInserts > L/test-8-green-single.log` | 0 |
| 4b reverse | `git diff HEAD~1 -- include/Mixer.h include/MixerPostInserts.h src/core/Mixer.cpp src/core/MixerPostInserts.cpp src/core/MixerStrip.cpp > L/fix.patch && git apply -R L/fix.patch` | 0 |
| 4b red build | `cmake --build build -j4 --target zene MixerListenTest > L/build-9-red.log` | 0 |
| 4b RED | `cd build/tests && ./MixerListenTest feedbackSendCarriesThePostFaderInserts > L/test-9-red.log` | 1: `Actual (withDevice): 0.5`, `Expected (0.25f): 0.25`, `Loc: MixerListenTest.cpp(347)`, Totals 2 passed, 1 failed |
| 4b re-apply | `git apply L/fix.patch` (then `git diff --stat HEAD` shows only the two test files) | 0 |
| 4b green build | `cmake --build build -j4 --target zene MixerListenTest W3EngineTest > L/build-10-green.log` | 0 |
| 4b GREEN | `cd build/tests && ./MixerListenTest feedbackSendCarriesThePostFaderInserts > L/test-10-green.log` | 0: Totals 3 passed, 0 failed |
| ctest | `ctest -R "MixerListenTest\|W3EngineTest" --output-on-failure > L/test-10b-green-ctest.log` | 0: 100% tests passed out of 2 |

Earlier runs, while the test still sat in W3EngineTest.cpp (same body):

| Step | Command | EXIT |
|---|---|---|
| RED (test only, before fix) | `cmake --build build --target zene W3EngineTest -j4 > L/build-1-red.log` / `ctest -R W3EngineTest > L/test-1-red.log` | 0 / 8 (withDevice 0.5, expected 0.25) |
| full build attempt | `cmake --build build -j4 > L/build-3-green-full.log` | 97 (bunny-guard: full builds refused, named targets only) |
| first GREEN | `./W3EngineTest feedbackSendCarriesThePostFaderInserts > L/test-4a-green-single.log` | 1 (0.497: the fader setter's ramp; the test now spends that ramp first) |
| 4b RED / GREEN | `L/test-5-red.log` / `L/test-6-green.log` | 1 (0.5 vs 0.25) / 0 |
| mixer family build | `cmake --build build -j4 --target zene W3EngineTest MixerStripTest MixerToolsTest MixerListenTest MixerRoutingBackwardCompatTest MixerConcurrencyTest PdcMixerTest SurroundTest MixingRoutingTest PhaseDSidechainTest MixerAbRegressionTest MixerBusFreezeTest > L/build-7-family.log` | 0 |
| mixer family ctest | `ctest -R "W3EngineTest\|MixerStripTest\|...\|MixerBusFreezeTest" --output-on-failure > L/test-7-family.log` | 0: 100% tests passed out of 12 |

## Gates (procedure step 5): partly BLOCKED by the environment

- `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > L/gates-1.log`: EXIT=1. It
  produced no table. The script's baseline step (`feature_check.py:60`, `git -C
  .../gate-baselines/tree checkout -q --detach 23cd3568d9...`) is refused by the lane's bunny-guard with
  exit 97 ("not allowed in a Bunny lane"). As the brief requires, I did not work around this.
- Before that point the script had already run its six simple gates on this tree. Their logs in
  `W/build/feature-check/` all read PASS:
  - fork-sources: "PASS: every tracked source in scope is registered";
  - all-sources-reproduce: "REPRODUCES";
  - no-upstream-regression: "PASS: every change to upstream-inherited code ... is declared";
  - check-namespace: "0 errors.";
  - no-tautology: "PASS";
  - doc-figures: "RESULT: PASS".
- I ran the ratchet scripts directly:
  - `bash tests/file-length-gate.sh --check > L/gate-file-length-2.log`: EXIT=0, 0 REGRESSION lines,
    after the test moved. The earlier run, `L/gate-file-length.log` (EXIT 1), had flagged
    W3EngineTest.cpp (557).
  - `bash tests/complexity-gate.sh --check > L/gate-complexity.log`: EXIT=2, "complexity-gate: lizard is
    not installed". It is not installable from this lane without changing the shared machine.
  - CCN, counted by hand: `postinserts::writeFeedback` has 1 loop, 1 `if`, 2 `&&` and 1 `?:`, so CCN
    about 6. `bakedFor` has 1 `if` and 1 `&&`, so about 3. `MixerChannel::doProcessing` lost one loop
    and one `if`. `sendLevel` lost one `&&`.
- Registration: `include/Mixer.h` and `src/core/Mixer.cpp` have new lines in
  `tests/upstream-modifications.txt` (the file ends with a newline). `MixerPostInserts.*`,
  `MixerStrip.cpp` and `MixerListenTest.cpp` are already in `tests/fork-sources.txt`.

Not run: the whole ctest suite. The guard refuses full builds, so only the 13 named targets above were
rebuilt and run.

Delegation:
- Sonnet:
  - wrote the regression test and ran the first RED build and ctest;
  - later moved the test to MixerListenTest.cpp and redid the 4b RED/GREEN proof and the file-length gate.
- Haiku:
  - run 1 tried the full build (refused by the guard);
  - run 2 built the 12 named targets and ran the tests;
  - run 3 ran the first 4b sequence;
  - run 4 rebuilt and ran the 12-test mixer family.
- DeepSeek was not used.
- I did the diagnosis, the fix itself (about 30 lines in files I already had open), the test corrections
  (loop-return amount 0, ramp warm-up), the reviews, the registration, the gate triage, the report and
  the commits.

## Self-check

- Test fails without the fix and passes with it: yes. With the product patch reversed,
  `./MixerListenTest feedbackSendCarriesThePostFaderInserts` gave EXIT=1 (Actual 0.5, Expected 0.25,
  `L/test-9-red.log`). With it re-applied, EXIT=0 (Totals 3 passed, `L/test-10-green.log`). The same pair
  also held while the test sat in W3EngineTest (`L/test-5-red.log` EXIT 1, `L/test-6-green.log` EXIT 0).
- Deterministic: yes. The seam is rendering periods by hand on the test thread (`mixToChannel`,
  `prepareMasterMix`, `masterMix`, `incrementPeriodCounter`) with constant injected inputs (1.0 and 0.0),
  a fixed fader of 0.5 (its setter ramp is spent in a silent warm-up period) and a fixed-gain 0.5 device.
  No clock, no sleep, no second thread.
- Fix at the cause and complete: the snapshot is now taken after the post-fader inserts, from the source
  an ordinary send uses (`MixerPostInserts.cpp:119`, called at `Mixer.cpp:1022`). Siblings checked:
  - every reader of the fader for a route goes through `bakedFor`, so all stay consistent:
    `faderValue`/`faderBuffer` in the stereo receive branches of `Mixer.cpp`, `MixerSendPan.cpp:75`
    and `MixerSurroundMix.cpp:87`;
  - `sendSource` keeps excluding feedback, because the receiver reads the snapshot instead;
  - surround side channels (`sideSendGain`) never pass the post inserts, by design (comment in that file);
  - the send meter (`MixerStrip.cpp:156`) is updated;
  - the muted-sender clear (`clearFeedback`, called at `Mixer.cpp` ~2523) and `setFeedback` reset the flag;
  - `commitFeedback` (`prepareMasterMix`) publishes it;
  - `MixerListen.cpp` reads with a nullptr route, so it is unaffected;
  - PDC: a feedback send's delay stays 0, so `sendTapLatency` is not on its path.
- No collateral damage:
  - no save format, command or undo change;
  - with no post-fader devices, `m_buffer` is identical at the new write point (only reads happen in
    between: `Mixer.cpp:698` writes `m_postFaderBuffer`, `RecorderTaps.cpp:168` takes `const&`) and the
    flag stays false, so old projects render bit for bit (asserted by the test's second half);
  - no limit or check was added;
  - the mixer family of 12 test binaries passed (`L/test-7-family.log`).
- ALREADY-FIXED / FALSE-POSITIVE: not applicable (verdict FIXED). The old header line, "a feedback send
  keeps the pre-fader snapshot it always carried", was reviewed and rejected as the intended contract:
  before MX-082 a loop delivered the same fader x signal as an ordinary send, and MX-082 broke that match.
- Completion-check FAIL left: `gates (feature_check.py)`. The only cause is the guard refusing the
  script's own `git checkout` in the shared baseline tree (`L/gates-1.log`). Everything the script could
  check passed, and the file-length ratchet passes when run directly. The complexity ratchet cannot run
  here (lizard missing). This step is BLOCKED by the environment, not by the change.

## Other findings

- `src/core/MixerSurroundMix.cpp:92` `sideSendGain()`: surround side channels of a send always take the raw
  fader and never pass the post-fader inserts, which the code says is intended. This was not changed here.
