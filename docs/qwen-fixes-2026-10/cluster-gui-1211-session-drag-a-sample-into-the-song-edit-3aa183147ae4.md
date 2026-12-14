FALSE-POSITIVE

# Cluster gui-1211-session-drag-a-sample-into-the-song-edit-3aa183147ae4 — "Sparse RMS samples missed the kick transient"

Finding: `src/core/MixerStrip.cpp:340` (050/m0-train-63, use `a-add-sample-to-song-editor`,
"Drag a sample into the Song Editor to create a clip"). No product code changed.

## Evidence

- Contract: per-period RMS is the documented reading. `include/Mixer.h:154-160` documents the strip
  meters as "pre-fader peak (held), RMS after the fader" and `src/core/MixerStrip.cpp:339-341` sets
  `m_rmsLeft/m_rmsRight` to the current period's RMS (`sqrt(sum/n) * volume`) on every period, while
  `:335-338` raises the held pre-fader peak (`m_prePeakLeft/Right`, `MeterValue::raise` at
  `include/MixerStrip.h:52`). Held-peak and per-period-RMS are separate readings on purpose. The
  control surface says so too: `mixer.strip_get` (`src/core/ControlCommandsMixerStrip.cpp:268-271`,
  `:372-378`) returns `pre_peak_*` as "held since the last clear" and `rms_*` as "RMS after the fader
  (this period)"; the same `rms_*` is what the tests pin
  (`tests/src/core/MixerStripTest.cpp:195`: a 0.5 block at fader 2 reads RMS 1.0;
  `tests/src/core/StripMeterModeTest.cpp:184-186`: "RMS is not VU: its reading is this period's RMS
  after the fader"). The GUI reads the same value (`src/gui/MixerViewOptions.cpp:139`,
  `:429`; `src/gui/shell/ChannelLevelMeter.cpp:100`), and its fader applies its own fall-off on top
  (`src/gui/MixerViewOptions.cpp:465-467`), so a displayed meter holding is view-side ballistics, not
  a property of `m_rmsLeft`.
- Signal reached the master in this use — the run's own held peak says so. Reading
  `…/m0-train-63/chunk-14/perf.jsonl` this session (812 rows; `meters` present on 82 playing rows):
  the use `a-add-sample-to-song-editor` has 3 playing samples, all `rms` 0, all `peak` 1.54779 with
  `clipped` true — i.e. the held pre-fader peak was raised inside this use (the first nonzero peak of
  the chunk appears at the first playing row of `a-transport-play-stop`, 0.773895 = the fixture's own
  kick peak; the 1.548 in this use is the dragged kick summed with the kick already at bar 1, the same
  arithmetic as `cluster-gui-1201-session-drag-a-sample-into-the-song-edit-005dcb217181.md`).
  Zero of the 82 playing rows in the chunk have `rms > 0`. A few-millisecond period value read once a
  second is expected to miss a short kick almost always; that is a sampling miss, not silence.
- The finding's own root cause agrees: Luna's note says the denser 250 ms listener recorded sound
  (maximum RMS 0.179784), and the owner's "expected" reading — that sparse one-second RMS polls must
  stay above -80 dBFS during a heard use — asks the per-period reading to be a held one. The held-peak
  reading already exists for exactly that polling shape, and the harness already collects it
  (`uxperf.py` `parse_meters`: "peak is the held pre-fader peak (max of left/right), rms the
  post-fader RMS of the current period") but judges `audio-silence` from the RMS values alone
  (`uxperf.py` levels check, ~line 529). That file is outside this repository, so there is nothing to
  change here.
- Changing `m_rmsLeft` to held/decaying semantics would alter a documented meter contract read by
  `mixer.strip_get`, the GUI meters and the pinning tests above, and would remove the only
  current-period post-fader RMS the surface exposes. It is a design change beyond this finding, not a
  defect fix. Three earlier clusters reached the same verdict on the same mechanism and were merged:
  `cluster-gui-1201-session-play-and-stop-silence-e7d694fc07a6.md`,
  `cluster-gui-1203-session-drag-a-sample-into-the-song-edit-3b4bd1c257a9.md` and
  `cluster-gui-1204-session-drag-a-sample-into-the-song-edit-3121c182d6f2.md` (the last is what
  closed the one gap left open before: the held peak rising inside the use, which the data above
  confirms for this run too).
- Not ALREADY-FIXED: no commit between m0-train-58 and this branch changes the RMS semantics —
  `git log -- src/core/MixerStrip.cpp` shows only merges and unrelated strip work, and the two RMS
  commits in the log are the gui-1203/gui-1204 reports themselves. The mechanism is unchanged and
  correct, which is why the verdict is FALSE-POSITIVE rather than ALREADY-FIXED.

## Test matrix

| Path | What governs it | State after this cluster |
|---|---|---|
| Normal path (RMS of the current period) | `mixerstrip::updateMeters` (`src/core/MixerStrip.cpp:339-341`) | unchanged; `MixerStripTest::theMetersAndTheClipLight` PASS |
| Failure path (short transient between 1 Hz polls) | held pre-fader peak (`:335-338`, raised, cleared by `mixer.clear_clips` at `src/core/ControlCommandsMixerStrip.cpp:317-327`) | unchanged; the peak is the polling-safe reading and the run shows it raised |
| Exhaustion path | none: no bounded resource, no limit added | not applicable |
| Reconfiguration path | saved strip settings (`mixerstrip::save/load`) do not persist meter values | unchanged |
| Audio-thread constraints | `updateMeters` is mixer-worker code | no product line changed: nothing new allocates, locks, waits or logs |
| Supported-platform build | no product change, no header touched | no new Qt API, no extra rebuild obligation |

## Commands run, with exit codes

`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1211-session-drag-a-sample-into-the-song-edit-3aa183147ae4`;
`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-drag-a-sample-into-the-song-edit-3aa183147ae4.r1/logs`.

| Step | Exact command | Exit |
|---|---|---|
| Read the run's perf log (this use, first nonzero peak, nonzero-RMS count) | read-only `python3` over `…/m0-train-63/chunk-14/perf.jsonl` (812 rows; `a-add-sample-to-song-editor`: 3 playing samples, `rms` 0, `peak` 1.54779, `clipped` true; 0 of 82 playing rows with `rms > 0`) | 0 |
| Read the harness parser/judgement | `sed -n '180,200p;520,545p' …/ux-sweep/session/uxperf.py` (`parse_meters` documents held peak vs per-period RMS; `audio-silence` judged from RMS levels alone) | 0 |
| History | `git log --oneline -8 -- src/core/MixerStrip.cpp`; `git log --oneline -5 --grep=RMS`; `git merge-base --is-ancestor 642b46a768 HEAD` | 0 (`ancestor-yes`; the RMS commits are the gui-1203/gui-1204 FALSE-POSITIVE reports) |
| Build the pins | `cmake --build build --target MixerStripTest StripMeterModeTest -j4 > LOGS/build-1.log 2>&1; echo EXIT=$?` | **0** (`build-1.log`) |
| Run the pins | `cd WT/build/tests && ctest -R 'MixerStripTest\|StripMeterModeTest' --output-on-failure > LOGS/test-1.log 2>&1; echo EXIT=$?` | **0** — `2/2 Passed` (`test-1.log`: MixerStripTest 3.58 s, StripMeterModeTest 3.15 s) |
| Gates | `python3 …/feature_check.py WT > LOGS/gate-1.log 2>&1; echo EXIT=$?` | **0** — `RESULT: PASS`, all eight rows PASS (`gate-1.log`) |

Product code changed by this cluster: **none**. The only added file is this report; there is no
red/green pair to show, which `submit_check.py` accepts for a FALSE-POSITIVE (claim-only closure).

What I did **not** do: I did not re-run the UX sweep or replay the drag, so the kick's duty cycle is
inferred from the recorded counts, not measured under load. I did not verify the finding's quoted
250 ms listener numbers (max RMS 0.179784) from a file this session; the verdict rests on the
contract and on the chunk-14 rows read above.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  No product change exists: the verdict is FALSE-POSITIVE, a claim-only closure which
  `submit_check.py` accepts for that verdict. The behaviour the finding names is already pinned by
  deterministic tests I built and ran: `MixerStripTest` (its `theMetersAndTheClipLight`,
  `tests/src/core/MixerStripTest.cpp:190-201`, feeding fixed values into `updateMeters` and reading
  the atomics) and `StripMeterModeTest` (`tests/src/core/StripMeterModeTest.cpp:184-186`), both PASS
  (`test-1.log`, EXIT=0).
- **"The test is deterministic: no wall-clock timing, sleeps or races."** Yes. Both pins feed fixed
  synthetic blocks through `mixerstrip::updateMeters` with the device thread stopped
  (`tests/src/core/StripMeterModeTest.cpp:117`, `tests/src/core/MixerStripTest.cpp:113`); no sleeps,
  timers or threads of their own. I added no test, so no new seam was needed.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."**
  There is no fix. For completeness I walked every reader of `m_rmsLeft/m_rmsRight` and its siblings:
  `mixer.strip_get` (`src/core/ControlCommandsMixerStrip.cpp:268-271`), the GUI fader feed
  (`src/gui/MixerViewOptions.cpp:135-150`, `:439-469`), the meter tooltip readout (`:425-431`), the
  shell level meter (`src/gui/shell/ChannelLevelMeter.cpp:100`) and `src/gui/MixerWindows.cpp:93`;
  the held sibling `m_prePeakLeft/Right` (`src/core/MixerStrip.cpp:335-338`) and the speech peak
  (`src/core/Mixer.cpp:904-905`, read by `meter.speak` at
  `src/core/ControlCommandsMeterSpeech.cpp:68`) were checked too — the per-period set at
  `MixerStrip.cpp:340` and the held raise at `:335` are consistent across all of them, and
  `silenceMeters` (`:347-359`) zeroes both shapes for a muted channel.
- **"No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers."** Nothing was changed, so loading, saving and rendering are
  untouched; no limit was added. The change the finding asks for (held RMS) *would* be the collateral
  damage: it rewrites the documented `rms_*` readings of `mixer.strip_get` and the GUI meters for
  every caller, including the ones that poll densely and correctly today.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it."** §Evidence: `include/Mixer.h:154-160` and
  `src/core/MixerStrip.cpp:335-341` (held peak vs per-period RMS, by design), `include/MixerStrip.h:52`
  (`raise`), `src/core/ControlCommandsMixerStrip.cpp:268-271` and `:372-378` (the documented
  "this period" contract on the surface the sweep polls), the pins at
  `tests/src/core/MixerStripTest.cpp:195` and `tests/src/core/StripMeterModeTest.cpp:184-186`, and the
  chunk-14 rows showing the held peak raised inside this use while every 1 Hz RMS poll read 0.

## Other findings

- The sweep harness `uxperf.py` judges `audio-silence` from the per-period RMS alone while already
  collecting the held peak. It should also require the held peak `mixer.strip_clear`-reset at the
  start of the use to stay at the floor (the same note as gui-1201/gui-1203/gui-1204). That file is
  outside this repository; I did not change it.
- `meter.speak` (`src/core/ControlCommandsMeterSpeech.cpp:68`) reads the current-period speech peak,
  so a screen-reader user asking "what is the level?" just after a transient hears silence the same
  way. That is the documented "sample peak" reading, and the held pre-fader peak is available via
  `mixer.strip_get`; I did not change it here, as it is outside this finding.
