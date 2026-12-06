FALSE-POSITIVE

# Cluster gui-1202-session-launcher-cell-record-audio-for-s-4a2f1a27cf19

gui-1202-session-launcher-cell-record-audio-for-s-4a2f1a27cf19: FALSE-POSITIVE

Finding: "Live rendering misses deadlines during session recording" (`src/core/AudioEngine.cpp:1243`, sweep
050/m0-train-60, use `c-session-record-audio-steps`: "2 late periods / xruns while playing (14 playing samples;
threshold 2)").

No product code was changed. The sweep's two late periods match the host-noise rate seen in the same chunk while
the transport was stopped. A controlled A/B run on the real binary shows no extra late periods when a session cell
recording is armed, recorded and finished. A read of the per-period recording path found nothing that allocates,
frees, locks, waits or logs on the render thread.

## 1. What the counter measures

- `src/core/AudioEngine.cpp:1136-1145` (`AudioEngine::noteLatePeriod`) records a period when
  `m_profiler.lastPeriodMicros()` (wall-clock time from `startPeriod` at `:1236` to `finishPeriod` at `:1311`) is
  greater than the period length. It runs every period (`:1312`), whether or not the song plays. Any host preemption
  of the render thread counts.
- `src/core/ControlCommandsTrackLooks.cpp:221-235` reports it as `late_periods` (count and marks).

## 2. The sweep's own data (chunk-11/perf.jsonl, marks.jsonl)

The `late` field is cumulative. In chunk-11 (1571 samples, Dummy output device) it rose 6 times:

| sample | t | playing | late after |
|---|---|---|---|
| 145 | 1796221894.252 | false | 1 |
| 261 | 1796222010.543 | false | 2 |
| 744 | 1796222496.238 | true (first playing sample; ping_s 0.114) | 3 |
| 751 | 1796222503.373 | true | 4 |
| 762 | 1796222514.417 | false | 5 |
| 794 | 1796222546.828 | false | 6 |

The use `c-session-record-audio-steps` ran from mark t=1796222460.13 to t=1796222509.85. Four of the six late
periods happened with the transport stopped, outside this use (two of them while other uses were running). The same
sweep flagged dropouts on unrelated uses (`a-loudness-meter-channel`, `b-cpu-diagnostics-dialog`,
`a-transport-play-stop`, `b-record-midi-takes-on`; PERF.md). So the late periods appear across the whole run and are
not tied to session recording.

## 3. A/B experiment (real `build/zene`, headless, Dummy device, control socket)

Driver: `logs/ab_record.py` (sha256 3e89456e…d1a5), built on `tests/control_socket_harness.py`. Each trial starts a
fresh instance and runs the same setup in both arms: it adds an audio column with an empty cell. The record arm then
calls `session.record_slot {track, scene, steps:16}`, the command the menu entry runs
(`src/gui/SessionGridMenus.cpp:116`). Both arms then play for 15 s and read `mixer.cpu_load.late_periods`. The arm
order alternates every pair. Period: 256 frames = 5804 us.

| command | EXIT | baseline late | record late | record final state |
|---|---|---|---|---|
| `python3 $L/ab_record.py build/zene tests 15 8 > $L/ab-run.log 2>&1` | 0 | 1 (8x15 s) | 2 (8x15 s) | `finishing`, 0 frames (no input on Dummy) |
| `python3 $L/ab_record.py build/zene tests 15 8 loop > $L/ab-run-loop.log 2>&1` (`LMMS_DUMMY_LOOPBACK=1` both arms) | 0 | 0 (8x15 s) | 0 (8x15 s) | `done`, 75600/75600 frames, 0 dropped, all 8 trials |

`$L` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-launcher-cell-record-audio-for-s-4a2f1a27cf19.r1/logs`.

The three late marks in the no-loopback run were (tick, playing, took_us/period_us):
- record: 791, true, 6544/5804
- record: 0, **false**, 6376/5804
- baseline: 1066, true, 7162/5804

The largest overrun was in the baseline arm, and one record-arm mark came with the transport stopped. With the take
fully recorded and landed (loopback run), neither arm had a late period. Host 1-minute load averages were
15.4-22.4 on a shared box (from `uptime` in both logs). This is the condition behind the sweep's sporadic marks.

Build before the experiment: `cmake --build build --target zene -j4 > $L/build-1.log 2>&1` gave EXIT=0 (already up
to date at 30e6778447).

## 4. Render-thread audit of the session recording path

I read each of these lines myself:
- `src/core/Song.cpp:486` calls `audioRecorder().push(...)` once per period.
- `src/core/SessionAudioRecorder.cpp:173-190` (`push`): returns after one atomic state load unless the state is
  Recording or Finishing. Otherwise it does arithmetic and calls `take`.
- `src/core/SessionAudioRecorder.cpp:192-200` (`take`): `m_accum->append` plus atomics.
- `include/SampleFrameRingBuffer.h:81-96` (`writeBlock`): a bounded copy into the pre-allocated ring, with acquire
  and release atomics. No allocation.
- `src/core/SessionAudioRecorder.cpp:136-154` (`slotStarted`) and `:156-171` (`slotStopped`): atomics and
  arithmetic. `MidiClock` is touched only when `clock_sync` is set.
- On the control thread, `recorder.arm` (`SessionAudioRecorder.cpp:64-82`) allocates the ring and starts the drain
  thread before the state becomes Armed. `armAndLaunch` takes the engine lock only on its failure path.

Nothing new runs per period that could explain a deadline miss, so there is no cause to fix and no regression test
to write.

## Commands and exits

- `cmake --build build --target zene -j4 > $L/build-1.log 2>&1` → EXIT=0
- `python3 $L/ab_record.py build/zene tests 15 8 > $L/ab-run.log 2>&1` → EXIT=0
- `python3 $L/ab_record.py build/zene tests 15 8 loop > $L/ab-run-loop.log 2>&1` → EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-1.log 2>&1` →
  EXIT=0. All 8 gates passed: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length. RESULT: PASS.

## Self-check

- Verdict evidence: the code references are `src/core/AudioEngine.cpp:1136-1145` and
  `src/core/SessionAudioRecorder.cpp:173-200`. The measurements are in §2 and §3.
- Regression test: none, because no product change was made (FALSE-POSITIVE).
- Product files changed: none. Only this report is committed.
- ASK "the regression test FAILS reverted and PASSES with the fix": not applicable. There is no product change to
  revert, because the verdict is FALSE-POSITIVE. The evidence is the code reference plus the A/B measurement, not a
  red/green test.
- ASK "the test is deterministic": no test was added. The A/B driver is an investigation tool, not a regression
  test. It uses wall-clock playback, which is why it reports counts per arm rather than asserting.
- ASK "the fix is at the cause and complete; callers and siblings checked": no fix. The sibling entry "Record Bars
  with MIDI Clock Start/Stop..." (`SessionGridMenus.cpp:118`) runs the same `session.record_slot` and the same
  `push`/`slotStarted`/`slotStopped` path. Its only extra step is the `MidiClock` capture calls
  (`SessionAudioRecorder.cpp:152,166`), which were not measured.
- ASK "no collateral damage": no product, test or data files changed (`git show --stat HEAD` lists only this
  report), so projects and saved data load exactly as before.
- ASK "FALSE-POSITIVE: the code (file:line) or contract that shows it": `src/core/AudioEngine.cpp:1136-1145`
  counts every wall-clock overrun, playing or not. `src/core/SessionAudioRecorder.cpp:173-200` and
  `include/SampleFrameRingBuffer.h:81-96` are the whole per-period recording cost: atomics and a bounded ring
  copy. The measurement is in §2 (4 of 6 chunk late periods with the transport stopped) and §3 (0 vs 0 late
  periods with the take fully recorded).
- `submit_check.py` (`$L/submit-1.log`): EXIT=0, RESULT: PASS - submit.
- Realtime, undo and commands: unchanged. No control command was added.
- Not verified: behaviour on a real (non-Dummy) audio device and with `clock_sync` (MIDI clock) enabled. The
  experiment used the Dummy backend, and Steps without clock sync, as in the finding's first path.
- Process note: the Sonnet worker wrote a helper `00-search.py` in the log folder that walked `src/` and `include/`
  with `os.walk` to search code, which the session's search rules do not allow. I deleted it. It did not affect the
  measurements or the code lines cited above, which I re-read with the allowed tools.

Delegation: Sonnet built zene, wrote and ran the A/B driver (`ab_record.py`, both runs), and audited the
render-thread recording path. I verified its logs and re-read the cited lines. Haiku ran `feature_check.py` and
reported the table.

## Other findings

- The sweep's `c-session-record-audio-steps` use also reported a functional FAIL: the cell stayed at "Rec" after
  playback passed the 16 steps. In the no-loopback run above, the record arm also stayed in `finishing` with 0
  frames, because the Dummy device has no capture input. This is likely the same cause (no input on Dummy, as
  `src/core/AudioEngine.cpp` STAGE 4's comment describes), but it was not investigated here.
