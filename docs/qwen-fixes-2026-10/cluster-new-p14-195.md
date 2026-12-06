FIXED

# cluster new-p14-195: soloing a channel does not keep its sidechain sources processing

Verdict: REAL, fixed. Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-195.r2/logs`.

## Evidence the bug was real (code before the fix, base 23cd3568d9)
- `src/core/Mixer.cpp:545-567` `MixerChannel::unmuteForSolo()` and its helpers (`:576-619`) walk only `m_sends` / `m_receives`; `m_sidechainReceives` is never followed.
- `src/core/Mixer.cpp:1142-1150` `activateSolo()` mutes every channel (index >= 1, except solo-safe) first, so a sidechain source A of the soloed channel B stays muted.
- `src/core/Mixer.cpp:2484-2514` `prepareMasterMix` latches `m_muted` from the mute model, "instantly processes" a muted channel without `doProcessing()`, and clears its outgoing sidechain intermediates. `src/core/Mixer.cpp:2083` `mixToChannel` also drops instrument input into a muted channel. So B's detector reads silence.
- Same gap at the other solo entry points: `Mixer::applyGroupSolo` (`Mixer.cpp:1368-1375`) and `Mixer::applyAdditiveSolo` (`MixerStrip.cpp:461-462`).
- RED run (below): the detector signal was 0 instead of 0.5.

## Policy (the finding's): the detector keeps its signal, and the source stays audibly muted
While a solo is active, a channel that the solo muted (not the user) and whose signal reaches an audible channel's sidechain input is a **solo detector source**. Its regular upstream and its own sidechain sources count too. Such a channel:
- keeps processing, and its sidechain taps feed the detector;
- stays muted in the UI (`m_muteModel` true) and to the ear. Its regular sends deliver only to other detector-source channels, never to an audible one (or the master). Direct outs, cue mixes and AFL/PFL listen keep reading `m_muted` (still true), so they stay silent: `HardwareIo.cpp:117,146`, `MixerListen.cpp:113`. The send-level meter (`MixerStrip.cpp:155`) also keeps reading `m_muted`. Record routes do not tap the channel, and its strip meters read silence (`mixerstrip::silenceMeters`).

A source the user muted before the solo (`m_muteBeforeSolo`) is not kept, so it stays silent as before.

## The fix
- `include/Mixer.h`: `MixerChannel::m_soloDetector` is a control-thread atomic. `m_detectorOnly` is a per-period latch. `skipsProcessing()` means muted and not a detector source. Also added: `keepForSoloDetector()`, `MixerRoute::soloSilenced()` and `Mixer::keepSidechainSourcesForSolo()`.
- `src/core/Mixer.cpp`:
  - `MixerRoute::delivers` returns false for a solo-silenced route. In `doProcessing`, a compensated route that does not deliver advances its delay line with silence (`else if( compensate )`; before the fix that branch only covered `!enabled()`, which is equivalent for every pre-existing case).
  - `processed()`, the `doProcessing` guard and the `prepareMasterMix` instant-process loop use `skipsProcessing()`. `prepareMasterMix` latches `m_detectorOnly = muted && m_soloDetector` next to `m_muted`.
  - `mixToChannel` keeps the input of a detector source.
  - Record taps and meters go through small helpers that skip a detector source.
  - `activateSolo` / `deactivateSolo` clear `m_soloDetector`. `toggledSolo` and `applyGroupSolo` call `keepSidechainSourcesForSolo()` after their unmute walks.
- `src/core/MixerStrip.cpp`: `applyAdditiveSolo` makes the same call (one line).
- `src/core/MixerPostInserts.cpp`: `sendSource` uses `skipsProcessing()`, because its check means "this sender was not processed this period".

Realtime: on the audio thread the change adds only relaxed atomic loads and stores and branches; nothing allocates, locks, waits or logs. The new recursion (`keepForSoloDetector`) runs on the control thread inside the solo handlers, the same place as the existing solo walks; it stops on the flag. Races: `m_soloDetector` is written by the control thread and read once per period into the `m_detectorOnly` latch before any job is queued. Workers read the latch through the job queue's release/acquire pair, the same ordering `m_muted` relies on (D1 comment, `Mixer.h`). `mixToChannel` reads `m_soloDetector` directly, the same way it already reads the mute model. TSan does not run on this box; this is reasoned, not measured.

Undo: no new command, and no new undo step. The solo undo path (`ControlCommandsVcaMix.cpp` `restoreSoloState`) sets solo flags through `setValue`, which re-runs the solo handlers and so recomputes or clears the flags.

## Regression tests (`tests/src/core/PhaseDSidechainTest.cpp`)
- `soloKeepsASidechainSourceFeedingTheDetector`: A sidechains B (pre-fader), and B is soloed. The detector reads 0.5. A's mute model stays true. The master equals the B-only baseline (A not heard). After unsolo, the master equals the A+B baseline and A is unmuted (the reconfiguration path).
- `soloKeepsTheUpstreamOfASidechainSourceProcessing`: X regular-sends into A, A sidechains B, and B is soloed. The detector reads 0.5. Neither X nor A is heard on the master, and both stay muted in the UI.
- `aUserMutedSidechainSourceStaysSilentUnderSolo`: a source muted by the user before the solo stays silent. This is unchanged behaviour (it passes before and after the fix).

## Commands and exit codes (copied from the logs)
- RED, test first: `cmake --build build --target PhaseDSidechainTest -j4 > $LOG/build-1.log 2>&1` EXIT=0. `cd build/tests && ctest -R PhaseDSidechainTest --output-on-failure > $LOG/test-1.log 2>&1` EXIT=8 (24 passed, 2 failed: `PhaseDSidechainTest.cpp(1408)` and `(1450)`, detector signal 0 != 0.5).
- GREEN:
  - `cmake --build build -j4` was refused by the build guard ("build a named target ... full builds are the parent's job", `build-2.log`), so I built named targets.
  - `cmake --build build --target zene <the 30 test binaries of the family> -j4` (`build-5.log`) EXIT=0.
  - `ctest -R PhaseDSidechainTest --output-on-failure` (`test-2.log`) EXIT=0, 1/1.
  - `ctest -R "Mixer|VcaGroup|PhaseD|Pdc|HardwareIo|MixerListen|ControlVca|MixerStrip" --output-on-failure` (`test-4.log`) EXIT=0, "100% tests passed out of 35".
- Step 4b:
  - `git diff -- include/Mixer.h src/core/Mixer.cpp src/core/MixerPostInserts.cpp src/core/MixerStrip.cpp > $LOG/fix.patch && git apply -R $LOG/fix.patch` EXIT=0.
  - `cmake --build build --target zene PhaseDSidechainTest -j4 > $LOG/build-6.log 2>&1` EXIT=0.
  - `cd build/tests && ctest -R PhaseDSidechainTest --output-on-failure > $LOG/test-5.log 2>&1` EXIT=8 (2 failed, at lines 1408 and 1450).
  - `git apply $LOG/fix.patch` EXIT=0.
  - `cmake --build build --target zene PhaseDSidechainTest -j4 > $LOG/build-7.log 2>&1` EXIT=0.
  - `ctest -R PhaseDSidechainTest --output-on-failure > $LOG/test-6.log 2>&1` EXIT=0 ("100% tests passed out of 1").
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOG/gates-2.log 2>&1` EXIT=1, **BLOCKED**. The script never reached its checks: its baseline step `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` was refused by the guard ("is not allowed in a Bunny lane", exit 97, `CalledProcessError` at `feature_check.py:60`). I did not work around it. Manual checks instead:
  - **Registration:** `MixerStrip.cpp` and `MixerPostInserts.cpp` are fork sources (`tests/fork-sources.txt`). `include/Mixer.h` and `src/core/Mixer.cpp` got new reason lines in `tests/upstream-modifications.txt`, which ends with a newline.
  - **New functions:** all have at most two decision points (CCN <= 3).
  - **File lengths:** no new files. `MixerStrip.cpp` is at 467 lines (< 500).

## Self-check
Completion check (`submit_check.py ... new-p14-195 > $LOG/submit-1.log`, EXIT=1): PASS for commits, clean tree, report and tests. FAIL for gates only, because `feature_check.py` is BLOCKED in this lane (its baseline `git checkout --detach` is refused by the guard, exit 97; see Gates). That failure is environmental, not a gate verdict on this diff, and I did not work around it.
- Test fails with the product change reverted and passes with it: `git apply -R $LOG/fix.patch` (EXIT=0) followed by a rebuild and `ctest -R PhaseDSidechainTest` gave EXIT=8 (`test-5.log`, failures at `PhaseDSidechainTest.cpp(1408)` and `(1450)`). `git apply $LOG/fix.patch` (EXIT=0) followed by a rebuild and the same ctest gave EXIT=0 (`test-6.log`).
- Deterministic: there is no wall clock, no sleep and no thread race. The tests drive one period at a time on the calling thread through `PeriodHarness::render()` (`PhaseDMixerTestSupport.h:140`, `prepareMasterMix` + `masterMix`). They inject constant DC inputs (0.5 / 0.1) through `mixToChannel` and read the detector through the `TapProbeEffect` seam (`PhaseDMixerTestSupport.h:335`, sidechain sample 0). The master is compared against baselines rendered in the same test.
- Not ALREADY-FIXED / FALSE-POSITIVE: the verdict is FIXED (evidence of the bug above).
- Every sibling path covered: all three solo entry points (exclusive, VCA group, additive) call `keepSidechainSourcesForSolo()`. All readers of `m_muted` under `src/` were classified: scheduling reads (`processed`, the `doProcessing` guard, `prepareMasterMix`, `sendSource`) now use `skipsProcessing()`; audible readers (`HardwareIo.cpp:117,146`, `MixerListen.cpp:113`, `MixerStrip.cpp:155`) are unchanged. Only the exclusive path is exercised by a test; the group and additive paths are a one-line call to the same function.
- No collateral damage. No limit or check was added that another caller could exceed. Old projects: nothing is saved or loaded differently (no new persisted state). Without an active solo, `m_soloDetector` is false, so `skipsProcessing() == m_muted` and every path behaves exactly as before.
- Known limit, unchanged in kind: like the existing solo walk, the marking is computed when the solo is applied. A route created while a solo is active takes effect at the next solo change.

## Other findings
- The feature-check gate script cannot run in this lane, because its baseline checkout is refused by the guard (see Gates above).

Delegation: Haiku inventoried the audio-thread readers of channel audio and the solo-undo path (file:line), and ran the step-4b revert/rebuild/test cycle. Sonnet wrote the three regression tests and implemented the designed fix across the four product files, with the RED/GREEN builds and the family ctest run. DeepSeek was not used. I did the diagnosis, the design, the diff review, the registration lines, the report and the commit.
