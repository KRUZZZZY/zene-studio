FIXED

Cluster new-p9-291: "Strip latency text omits post-fader insert latency"

## Verdict

REAL, now FIXED. The strip tooltip (and `pdc.report`'s wire field) reported only the
pre-fader fx chain's latency, while the PDC graph compensates for the post-fader inserts'
latency too. Both reporters now name the same sum the graph uses.

## Evidence (verified in this session, current code)

- `src/gui/MixerStripInfo.cpp:261` (pre-fix) passed only
  `channel->m_fxChain.latencyFrames()` to `mixerLatencyText`; `m_postInserts` was never read.
- PDC gate counts both chains: `src/core/Mixer.cpp:2376-2377`
  (`input + max(0, fxChain) + max(0, postInserts.chain())`, MX-082), and the master total
  likewise at `src/core/Mixer.cpp:2510-2511`.
- Contract: `include/MixerPostInserts.h:53` - "Its latency is added to the channel's output
  in the PDC graph."
- Formatter is innocent: `include/MixerLatencyText.h:47-50` prints whatever `chainFrames`
  it is given; the omission was the caller's argument.
- Each chain's cached `latencyFrames()` is already >= 0 (`src/core/EffectChain.cpp:125`
  sums `max(0, compensatedLatencyFrames())`), so summing matches PDC exactly.

## Fix

- `src/gui/MixerStripInfo.cpp` (`describeStrip`): pass
  `max(0, m_fxChain.latencyFrames()) + max(0, m_postInserts.chain().latencyFrames())`.
  Cached atomic loads only - no `refreshLatency()` on the tooltip path (it may qWarning).
  `describeStrip` is the sole tooltip builder; both callers (`MixerView.cpp:607` sync,
  `:768` updateMixerChannel) are covered.
- `src/core/ControlMixerSupport.cpp:163` (`channelLatencyJson`, the `pdc.report` /
  `bus.list` wire field `chain_latency_frames`): same sum. The scout flagged this as a
  decision; taken deliberately: it is the same quantity, its comment already said "what
  this channel's own effect chain adds to its output", and with empty post chains (every
  byte-exact baseline: values are all `0`) the sum is byte-identical, so no baseline or
  snapshot churn (`commands_snapshot.json` description unchanged and still accurate).

Deliberately NOT changed (correct per-tap semantics, verified):
- `src/core/Mixer.cpp:2392` `sendTapLatency` and `:2402` `sidechainTapLatency` subtract
  post-insert latency for pre-fader/sidechain taps - correct.
- `src/core/AutomationLatency.cpp:86,111` - post chain start / fader position, not channel totals.

## Regression test

`MixerInsertLatencyTest::aPostFaderInsertLatencyCountedInStripAndReport`
(`tests/src/gui/MixerInsertLatencyTest.cpp`), the existing GUI harness: `tooltipOf()` drives
the real strip via `MixerView::syncWithMixer()`; `pdcChannel()` reads `pdc.report`.
A GUI-safe latent probe device (real `EffectControls` - the rack builds an `EffectView`
per device, which dereferences `controls()` at `src/gui/EffectView.cpp:120`; the core
tests' `partd::LatentDelayEffect` returns null controls and segfaults here, seen this
session) reporting 441 frames is appended to `m_fxChain`, then to `m_postInserts.chain()`.
Asserts: tooltip names 441 after the first, 882 after the second; `chain_latency_frames`
441 then 882; and 0 / no Effects line after removal. No sleeps or timing: `appendEffect`
refreshes the cached latency synchronously (`EffectChain.cpp:295`).

GUI harness screenshot: the strip beside Qt's own tooltip (QTipLabel grab, the
`MixerMeteringTest` pattern) plus the main window via the product's `window.screenshot`.
Pre-fix the tooltip reads "Effects latency: 441 frames (10.0 ms)"; post-fix
"Effects latency: 882 frames (20.0 ms)". Both images opened and checked this session.

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-291.r1/logs/`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (first, null-controls crash found) | `cmake --build build --target MixerInsertLatencyTest -j4` | 2 then 0 | `build-red-*.log` |
| RED run (crash in EffectView ctor) | `cd build/tests && ctest -R '^MixerInsertLatencyTest$'` | 8 | `test-red-1.log` |
| RED run (clean fail: 441 vs 882) | same | 8 | `test-red-2.log` |
| GREEN build | `cmake --build build --target zene MixerInsertLatencyTest MixerLatencyTextTest -j4` | 0 | `build-green-1.log` |
| GREEN run | `cd build/tests && ctest -R '^(MixerInsertLatencyTest\|MixerLatencyTextTest)$'` | 0 | `test-green-1.log` |
| Family | `ctest -R '^(MixerInsertLatencyTest\|MixerLatencyTextTest\|PdcMixerTest)$'` | 0 (3/3) | `test-green-family2.log`, `test-green-final.log` |
| 4b RED (patch reverted) | `git diff -- <product> > fix.patch && git apply -R fix.patch`, rebuild, `ZENE_POSTFADER_SHOT=shots-before ctest -R '^MixerInsertLatencyTest$' -V` | build 0, test 8 | `test-4b-red3.log` |
| 4b GREEN (patch restored) | `git apply fix.patch`, rebuild, `ZENE_POSTFADER_SHOT=shots-after ctest -R '^MixerInsertLatencyTest$'` | build 0, test 0 | `test-4b-green2.log` |
| Instrument latency family | build + `ctest -R '^InstrumentLatencyPdcTest$'` | 0 | `test-instlat.log` |
| Gates | `python3 .../feature_check.py <worktree>` | 0, RESULT: PASS | `gates-1.log` |

## Collateral damage check

- Old projects / saved data: unchanged - no save-format, undo or registration change;
  empty post chain reports 0, so the common case is byte-identical.
- Wire: `chain_latency_frames` value changes only when a channel has a latent post-fader
  device (previously under-reported). No new command, no schema change.
- Realtime: nothing added to any render path; `latencyFrames()` is an atomic load
  (`include/EffectChain.h:97-100`).
- Registration: both product files are fork-new (`tests/fork-sources.txt`), test file
  already registered; `upstream-modifications.txt` needs no entry. Gates pass.

## Other findings

- `src/core/AutomationLatency.cpp:72` sums `effect->latencyFrames()` rather than
  `compensatedLatencyFrames()` (the override-honouring accessor used by
  `EffectChain::refreshLatency`). A user's latency override on a device therefore shifts
  automation read-times differently from PDC. Out of scope here; noted for a follow-up.

## Self-check

`submit_check.py ... new-p9-291` run this session: RESULT: PASS (exit 0, no FAIL);
`submit-check-1.log`. Its ASK items, with evidence:

- RED/GREEN exit codes: product patch reverted (`git apply -R fix.patch`), rebuilt,
  `ctest -R '^MixerInsertLatencyTest$'` EXIT=8 - `aPostFaderInsertLatencyCountedInStripAndReport`
  FAIL, tooltip "Effects latency: 441 frames (10.0 ms)" (`test-4b-red3.log`). Patch restored
  (`git apply fix.patch`), rebuilt, same command EXIT=0 (`test-4b-green2.log`).
- Determinism: no wall-clock, sleeps or races. The probe device reports a fixed 441 frames;
  `appendEffect` refreshes the cached chain latency synchronously
  (`src/core/EffectChain.cpp:295`), and the tooltip is read after the mixer view's own
  `syncWithMixer()` - the same seam the file's pre-existing cases use. No QSKIP anywhere.
- Cause and completeness: root cause was both reporters reading only `m_fxChain`. Callers
  checked: `describeStrip` (sole tooltip builder; `MixerView.cpp:607,768` covered),
  `channelLatencyJson` (`pdc.report` + `bus.list` via `ControlCommandsBus.cpp:68,169`).
  Siblings verified correct and untouched: `Mixer.cpp:2392,2402` tap subtractions,
  `AutomationLatency.cpp:86,111`.
- Collateral: no save-format/undo change; empty post chain reports 0 so old projects and
  the byte-exact `chain_latency_frames: 0` baselines are unchanged; no new limit or check;
  nothing new on the audio thread (cached atomic loads only, `EffectChain.h:97`).
- ALREADY-FIXED / FALSE-POSITIVE: n/a - verdict is FIXED (REAL).
- GUI harness: `ZENE_POSTFADER_SHOT=<logs>/shots-after ctest -R '^MixerInsertLatencyTest$'`
  EXIT=0 (`test-4b-green2.log`); `shots-after/postfader-latency.png` opened this session -
  strip with the post-fader probe tile, tooltip "Effects latency: 882 frames (20.0 ms)";
  before-state `shots-before/postfader-latency.png` shows 441. Main window captured via the
  product's `window.screenshot` in both runs.
- No skipped tests added; no gate weakened; no control command added.
