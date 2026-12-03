FALSE-POSITIVE

# Cluster new-p9-287: "Feedback sends double-apply the fader after post-fader inserts bake it"

new-p9-287: FALSE-POSITIVE

## The claim
The finding says a feedback send reads the sender's baked `m_buffer` through `postinserts::sendSource()`. That buffer already carries the fader and the post-fader inserts. `postinserts::faderValue()` then returns the fader gain for feedback routes, so the fader would be applied twice.

## Why it does not happen (checked on HEAD 23cd3568d9; lines saved in logs/02-code-evidence.log)
1. **A feedback route never reads `sendSource()` or `m_buffer`.** At `src/core/Mixer.cpp:898-900`:
   ```cpp
   const SampleFrame* ch_buf = feedback
       ? senderRoute->feedbackCommitted()
       : senderRoute->compensatedBuffer(postinserts::sendSource(*sender, *senderRoute), fpp);
   ```
   A feedback route takes the route's committed snapshot. `sendSource()` runs only for non-feedback routes, so its `!route.feedback()` clause (`src/core/MixerPostInserts.cpp:112`) never matters for a feedback route.
2. **The feedback snapshot is pre-fader and pre-post-insert.** `MixerChannel::doProcessing` writes it at `src/core/Mixer.cpp:1007-1013` (`senderRoute->writeFeedback( m_buffer, fpp )`). That happens after the first insert chain (`processInserts`, :997) but before `updatePostFaderBuffer(v, fpp)` (:1016). It is also before `m_postInserts.process( *this, v, fpp )` (:1027), the only place that bakes the fader into `m_buffer` (`src/core/MixerPostInserts.cpp:55-70`). `prepareMasterMix` copies the snapshot into `feedbackCommitted` with `route->commitFeedback()` (`src/core/Mixer.cpp:2175`, defined at :302-314). So the committed snapshot never contains the fader or the post-fader inserts.
3. **So the fader must be applied exactly once by the receiver, and it is.** `bakedFor()` excludes feedback routes (`src/core/MixerPostInserts.cpp:43-46`). As a result, `faderValue()` and `faderBuffer()` (:101-109) return the real fader gain or buffer for them, and the receiver multiplies the pre-fader snapshot by that gain once (`src/core/Mixer.cpp:926-944`). This is the documented contract: "a feedback send keeps the pre-fader snapshot it always carried" (`include/MixerPostInserts.h:54`). It also matches "1 when the sender's inserts baked it this period (except a feedback send, whose snapshot is pre-fader)" in the `faderValue` comment.
4. **The siblings agree.**
   - Panned sends: `addPannedSend( m_buffer, ch_buf, ... )` (`src/core/Mixer.cpp:908`) gets the same `ch_buf`, the feedback snapshot. `src/core/MixerSendPan.cpp:75-77` applies `faderValue`/`faderBuffer` once for a post-fader route. The surround panner `surround::panSend(route, src, frames)` (`src/core/MixerSendPan.cpp:68`) gets that same `src` and the same gain (`stereoSendGain`, `src/core/MixerSurroundMix.cpp:83-88`).
   - Surround side channels skip feedback routes entirely (`src/core/MixerSurroundMix.cpp:255`).
   - Pre-fader feedback sends apply no fader at all (`src/core/Mixer.cpp:910-922`), which is right for a pre-fader snapshot.
   - PDC: `Mixer::sendTapLatency` (`src/core/Mixer.cpp:2308-2314`) does not apply, because feedback routes suspend compensation (comment at `src/core/Mixer.cpp:893-897`).

The finding's suggested fix ("use the kept pre-fader snapshot for feedback sends too") is what the code already does by another route. The feedback snapshot is captured before the bake, so it already equals `PostFaderInserts::preFader()`. Changing `sendSource()` would have no effect on audio, because feedback routes never reach it.

## Commands and exit codes
- Code evidence capture: `sed -n` of the lines above into `logs/02-code-evidence.log` (EXIT=0).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/01-feature-check.log 2>&1; echo EXIT=$?`: see "Gates" below.

No product code changed, so there is no regression test and no red/green run: there is no defect for a test to catch.

## Gates
BLOCKED (the step, not the verdict). `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-287 > logs/01-feature-check.log 2>&1; echo EXIT=$?` printed **EXIT=1** and no PASS/FAIL table. The lane guard refused the script's own baseline checkout, which runs outside this worktree:
```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
...
  File "/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py", line 60, in base_listings
subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568d9...']' returned non-zero exit status 97.
```
Per the run rules, I did not work around the guard. This commit adds only this Markdown report; no product file, test, CMake file or registration list changed. The registration, complexity and file-length gates have nothing new to measure. The gate tooling still needs to be fixed by whoever owns the guard (see Other findings).

## Self-check
- **Regression test red/green:** not applicable. The verdict is FALSE-POSITIVE and no product code changed, so there is no fix to revert and no defect for a test to catch.
- **Determinism:** not applicable. No test was added.
- **Fix at the cause, callers and siblings:** no fix. Every reader of a sender's fader and buffer was checked for feedback routes: the stereo send loop (`src/core/Mixer.cpp:898-944`), panned sends (`src/core/Mixer.cpp:908`, `src/core/MixerSendPan.cpp:68,75-77`), surround stereo gain (`src/core/MixerSurroundMix.cpp:83-88`), surround side channels (`src/core/MixerSurroundMix.cpp:255`, which skips feedback), the master output (`src/core/Mixer.cpp:2557,2568`, route nullptr, not a send), listen (`src/core/MixerListen.cpp:55-57`, route nullptr) and PDC tap latency (`src/core/Mixer.cpp:2308-2314`, where feedback compensation is suspended). In every one, a feedback route's source is `feedbackCommitted()`. That snapshot is written pre-fader at `src/core/Mixer.cpp:1007-1013`, before the bake at :1027, and the receiver applies the fader to it exactly once.
- **No collateral damage:** no product file changed (`git show --stat` lists only this report), so loading, saving and rendering are unchanged.
- **FALSE-POSITIVE evidence:** `src/core/Mixer.cpp:898-900`. A feedback route reads `senderRoute->feedbackCommitted()`, never `postinserts::sendSource()` or the baked `m_buffer`. `src/core/Mixer.cpp:1007-1013` writes that snapshot from `m_buffer` before `updatePostFaderBuffer` (:1016) and `m_postInserts.process` (:1027, the bake, `src/core/MixerPostInserts.cpp:55-70`). The contract is `include/MixerPostInserts.h:54`: "a feedback send keeps the pre-fader snapshot it always carried". The cited lines are saved in `logs/02-code-evidence.log`.
- **Completion check:** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-287` before the commit gave EXIT=1 (`logs/03-submit-check.log`). It reported no commit yet, an untracked report, and the gates FAIL above. The first two are cleared by committing this report. The gates item stays FAIL only because the guard refused the gate script, as shown above.

Delegation: Haiku ran the feature_check gate and located the proof-manifest schema. I kept the diagnosis (reading Mixer.cpp, MixerPostInserts.cpp/.h, MixerSendPan.cpp and MixerSurroundMix.cpp), the report and the commit. No Sonnet start was needed: the verdict rests on a single branch condition, and there was no fix or test to write.

## Other findings
- `feature_check.py` cannot run in this lane: its `base_listings` step (`feature_check.py:60`) runs `git checkout --detach` in the shared `gate-baselines/tree`, and the bunny-guard refuses that with exit 97. Every lane that runs the gate will hit this until the tool or the guard changes.
