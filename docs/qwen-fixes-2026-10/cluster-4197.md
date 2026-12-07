FALSE-POSITIVE

4197: FALSE-POSITIVE

# Cluster 4197: "Reconfiguring the meter retains measurements from the old configuration"

## Verdict

The finding's scenario — feed audio, then change the sample rate or channel
count on the same `LufsMeter` — cannot happen through any reachable path.
`setSampleRate()` and `setChannelCount()` are private helper methods called
only from the constructor, before any audio has been fed. There is no public
reconfiguration API, and every owner constructs its meter once with the rate
and channel count it will use for that meter's lifetime. The setters do not
call `reset()` (`src/core/LufsMeter.cpp:99-111`), but that is unreachable
after measurement begins. No product code was changed.

## Evidence (file:line, read this session)

- Both setters are private: the `private:` section starts at
  `include/LufsMeter.h:186`, and the declarations are
  `include/LufsMeter.h:227` (`void setSampleRate(sample_rate_t sampleRate);`)
  and `include/LufsMeter.h:228` (`void setChannelCount(ch_cnt_t channelCount);`).
  The header (read in full, lines 1-291) has no `friend` declaration.
- The constructor is the only caller: `src/core/LufsMeter.cpp:93-97` runs
  `setChannelCount(channelCount)` then `setSampleRate(sampleRate)` on a
  freshly constructed object, before any `processBlock()`/`processPlanar()`
  feed (public declarations `include/LufsMeter.h:140` and `:148`). The
  accumulated members are default-initialised (`m_filterState{}`
  `include/LufsMeter.h:266`, `m_truePeak{}` `:267`, `m_pendingSum{}` `:269`,
  `m_ring{}` `:271`, histograms `:275`, `:280`), so there is no old
  measurement to retain at that point.
- The public configuration surface is the constructor only:
  `include/LufsMeter.h:118-125` documents the rate/channel-count parameters.
  The only public mutators are feeds and `reset()` (`:127-128`,
  "Drops every measurement and filter state; the meter is as if just
  built"). `sampleRate()`/`channelCount()` (`:130-131`) are getters only.
  Exact fff searches for `meter.setSampleRate` and `meter.setChannelCount`
  returned 0 exact matches in this tree; the `setChannelCount` hits under
  `src/core` belong to `AudioPortsModel`, a different class.
- `reset()` already clears everything the finding lists:
  `src/core/LufsMeter.cpp:113-124` zeroes the filter state, true-peak state,
  pending sums, ring, ring position/sub-block counters and both gating
  histograms. It is the public fresh-start path at a fixed configuration,
  and the existing test asserts it clears integrated loudness and true peak
  (`tests/src/core/LufsMeterTest.cpp:389-391`).
- Every owner constructs the meter once with its configuration and never
  reconfigures it:
  - `MasterLoudnessTap` (`src/core/MasterLoudnessTap.cpp:59-60`) holds one
    meter constructed with the engine rate; its header states the meter is
    "constructed with the engine's rate and channel count; never replaced"
    (`include/MasterLoudnessTap.h:218-220`), and `AudioEngine` constructs
    the tap once, off the audio path (`src/core/AudioEngine.cpp:533-537`).
    Re-arming goes through `reset()` (`MasterLoudnessTap.cpp:111`), not
    reconfiguration.
  - `LoudnessReport` (`src/core/LoudnessReport.cpp:86-87`) forwards its
    constructor rate/channel count to the meter. A new report (hence a new
    meter) is built per render (`src/core/ProjectRenderer.cpp:208-209`)
    and per file measurement
    (`src/core/ControlCommandsMeterFile.cpp:239`).
  - `StripLoudness` (`src/core/StripMeters.cpp:38-39`) constructs its meter
    once with the output rate and stereo channels; fresh starts use
    `requestReset()`/`reset()` (`StripMeters.cpp:43-47`).
- A mismatched feed cannot contaminate the state either:
  `processBlock()` ignores blocks on a meter with more than 2 channels
  (`src/core/LufsMeter.cpp:159`) and `processPlanar()` ignores a block whose
  channel count differs from the meter's (`src/core/LufsMeter.cpp:172`).
- Sibling consistency: cluster 3231 judged the channel-count-only variant
  of this same finding FALSE-POSITIVE on the same private-setter evidence
  (`docs/qwen-fixes-2026-10/cluster-3231.md:7-20`). This report extends that
  to the sample-rate setter, which has the identical visibility and single
  constructor caller.

Why I did not apply the finding's fix: adding `reset()` calls to the private
setters would change no observable behaviour (their only calls happen on a
fresh object), and making them public to make the fix testable would invent
a reconfiguration API that no caller uses and that contradicts the stated
construction contract of every owner above. If a public reconfiguration
path is ever added, the setters must call `reset()` (`:113-124`) — noted
below as a follow-up, not done here.

## Commands run (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/4197.r1/logs`)

| Command | Exit |
| --- | --- |
| `ctest -N -R LufsMeter` (from `build/tests`) `> 01-ctest-list.log` | EXIT=0 — `Test #146: LufsMeterTest` registered (executable not yet built) |
| `cmake --build build --target LufsMeterTest -j4 > 02-build-LufsMeterTest.log 2>&1` | EXIT=0 |
| `ctest -R LufsMeterTest --output-on-failure` (from `build/tests`) `> 03-test-LufsMeterTest.log 2>&1` | EXIT=0 — `1/1 Test #146: LufsMeterTest ... Passed`, 100% passed |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-4197 > 04-feature-check.log 2>&1` | EXIT=0 — every row PASS, `RESULT: PASS` (run before this report was committed, on the unchanged tree) |

No RED/GREEN regression run and no `fix.patch` reversal (procedure step
4b): the verdict is not-real and no product code changed, so there is
nothing to revert. The `LufsMeterTest` run above is a baseline sanity check
that the existing suite (including the `reset()` assertions it contains)
passes on this branch, not a regression test for this finding.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes):** not applicable. Verdict is FALSE-POSITIVE, no
  product change was made and no new test was added — there is no reachable
  failing behaviour to pin, because the setters are private and
  constructor-only (evidence above). Baseline: existing `LufsMeterTest`
  built (02, EXIT=0) and passed (03, EXIT=0).
- **Deterministic test (no wall-clock timing, sleeps or races):** not
  applicable, no new test. The baseline suite run feeds fixed sample
  buffers through `processBlock()` with no timing or threading involved.
- **Fix at the cause and complete; every caller and sibling checked:** no
  fix. Both setters were checked (sample rate and channel count), along
  with every owner that constructs a meter (`MasterLoudnessTap`,
  `LoudnessReport` in both render and file-measure paths, `StripLoudness`),
  the public `reset()` path, and the mismatched-feed guards in
  `processBlock()`/`processPlanar()` (`src/core/LufsMeter.cpp:159`, `:172`).
  The sibling finding on `setChannelCount` alone (cluster 3231) reached the
  same verdict; this report is consistent with it.
- **No collateral damage:** the only committed change is this report;
  no product code, schema, saved-data format or test changed. Old projects
  load and render exactly as before. No limit or check was added.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** `include/LufsMeter.h:186`
  (`private:` section start), `:227-228` (private setter declarations),
  `:118-133` (constructor-only configuration, getters, public `reset()`),
  `src/core/LufsMeter.cpp:93-97` (constructor is the only caller),
  `:99-111` (the setters the finding cites), `:113-124` (`reset()` clears
  all listed state), `:159` and `:172` (mismatched feeds ignored).
- **Realtime / undo / commands:** no product change, so nothing new runs on
  the audio thread (no allocation, lock, logging or signal), no undo step
  is affected, and no control command was added.

## Other findings

- Prevent-recurrence for a future change, not a defect today: if a public
  reconfiguration path is ever added to `LufsMeter`, `setSampleRate()` and
  `setChannelCount()` (`src/core/LufsMeter.cpp:99-111`) must call `reset()`
  (`:113-124`) so filter state, pending energy, ring history, peaks and
  histograms from the old configuration cannot mix into new readings. No
  such path exists in this tree, so nothing was changed here.
