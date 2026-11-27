FIXED

# Cluster new-p14-236: rebuilding rack routing clears active zone inputs

new-p14-236: FIXED

## Decision: REAL

- `Rack::rebuildRoutingGraph()` ran `m_zoneInputs.clear()` at its top (`src/core/Rack.cpp:106` before the fix).
  `RackZoneInputs::prepare()` ran `clear()` again (`src/core/RackZoneInputs.cpp:73` before the fix).
- `RackZoneInputs::clear()` freed every voice: `voice.owner.store(nullptr)` (`src/core/RackZoneInputs.cpp:91` before the fix).
- Every re-wire passes through `rebuildRoutingGraph`: `addChain`, `removeChain`, `setSelectedChain`, `setSplit`,
  `clear`, and the zones' changed hook (`src/core/Rack.cpp:70`).
- After a re-wire, the next `playVoice` call for a sounding note found no voice it owned. `voiceFor` then took
  a free voice and `restart()`ed it (`src/core/RackZoneInputs.cpp`, `voiceFor`), so the sample started again
  from frame 0.
- This happened even when the note's chain was still routed: for example, adding a parallel chain re-triggered
  a sustained zoned note.
- The new test reproduces it. Without the fix, the voice is free right after `addChain()`:
  `Actual (busyAfterRewire): 0, Expected 1` (test-1.log, test-4.log).

## Fix (at the cause)

- `RackZoneInputs::releaseBlocks()` is new (`include/RackZoneInputs.h:114`, `src/core/RackZoneInputs.cpp:87`).
  It drops only the per-chain blocks and `m_frames`. `prepare()` now calls it instead of `clear()`.
- `clear()` still drops both blocks and voices; it calls `releaseBlocks()` and then frees the voices.
- `Rack::wireRoutingGraph()` (`include/Rack.h:210`, `src/core/Rack.cpp:107`) holds the old rebuild body, with
  `m_zoneInputs.releaseBlocks()` in place of `clear()`.
- `Rack::rebuildRoutingGraph()` (`src/core/Rack.cpp:99`) calls it, then frees the voices only when the rack ends
  up off the path (`!m_graphActive`). An inactive rack runs no `endPeriod()` that could free them.
- Voices are keyed by note, not by chain:
  - A note whose chain is still routed resumes its voice.
  - A note that is no longer routed is not played. The next `endPeriod()` frees its voice through the existing
    untouched-voice rule.
  - A reused play handle is still told apart by its generation, the same check as between periods.

Realtime and concurrency:
- Every changed function runs on the control thread inside the model-change guard, as before. Nothing on the
  audio path changed.
- The control thread now writes voice state less often, never more. TSan does not run on this box; this is
  reasoned from the design, not tested.

Saved data: nothing persisted changed. No control commands were added and undo is untouched.

## Regression test

`tests/src/core/RackZoneFeedRunTest.cpp:146` `RackZoneFeedRunTest::aRewireKeepsASoundingZoneVoice`:
1. It plays one period of a ramp sample through a zone voice.
2. It re-wires the rack with `addChain()`.
3. It asserts that the voice is still held and that the next period starts at source frame `fpp`, not 0.

The test is deterministic: no timing, no threads.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-236.r1/logs/`.

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED build | `cmake --build build --target zene RackZoneFeedRunTest -j4` | build-1.log | 0 |
| RED | `cd build/tests && ctest -R RackZoneFeedRunTest --output-on-failure` | test-1.log | 8 (FAIL, busyAfterRewire 0 != 1) |
| GREEN build | `cmake --build build --target zene RackTest RackMacrosTest RackZonesTest RackZoneRoutingTest RackZoneFeedRunTest DeviceCopyTest DeviceToolsChainTest DeviceToolsTest UndoHonestyStateTest UndoHonestyTest EffectDeviceMenuTest -j4` | build-2.log | 0 |
| GREEN build | `cmake --build build --target DrumRackPadsTest EffectRackAddTest RackDeferredLifetimeTest DrumRackPanelTest RackMenuTest ZeneRackTest -j4` | build-3.log | 0 |
| GREEN family | `cd build/tests && ctest -R Rack --output-on-failure` | test-3.log | 0 (13/13) |
| 4b unfix | `git diff -- include/Rack.h src/core/Rack.cpp include/RackZoneInputs.h src/core/RackZoneInputs.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | — | 0 |
| 4b unfixed build | `cmake --build build --target zene RackZoneFeedRunTest -j4` | build-4.log | 0 |
| 4b unfixed run | `cd build/tests && ctest -R RackZoneFeedRunTest --output-on-failure` | test-4.log | 8 (FAIL, same assertion) |
| 4b refix | `git apply .../logs/fix.patch` | — | 0 |
| 4b refixed build | `cmake --build build --target zene RackZoneFeedRunTest -j4` | build-5.log | 0 |
| 4b refixed run | `cd build/tests && ctest -R RackZoneFeedRunTest --output-on-failure` | test-5.log | 0 |
| GREEN rerun | `cd build/tests && ctest -R RackZoneFeedRunTest --output-on-failure` | test-6.log | 0 |
| Rack.h dependents | `cd build/tests && ctest -R 'Device\|UndoHonesty\|EffectDeviceMenu' --output-on-failure` | test-7.log | 8, see below |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | 0 (RESULT: PASS) |

Notes on the runs:
- test-2.log (`ctest -R Rack`, EXIT 8) was taken before six Rack-named GUI test targets had been built, so those
  showed `Not Run`. After build-3, test-3.log passed 13/13.
- In test-7.log, every Rack.h dependent that was rebuilt passed: DeviceCopyTest, DeviceToolsTest,
  DeviceToolsChainTest, UndoHonestyTest, UndoHonestyStateTest and EffectDeviceMenuTest. Four Control* tests also
  passed.
- The other 16 tests matched by that regex are `Not Run` ("Unable to find executable"). Their binaries are not
  built in this tree. They are unrelated device tests, and none of them was run.

Gate table (gates-1.log):
```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Registration: all changed files are fork files that are already in `tests/fork-sources.txt`, so no list
changed.

Delegation:
- Sonnet wrote the test I designed, applied my fix design, and ran the RED, GREEN and 4b builds and tests (logs 1-5).
- Haiku ran the green rerun, the Rack.h dependent tests and the gates (test-6, test-7, gates-1).
- DeepSeek was not used.
- I did the diagnosis and the design, reviewed the diff and the logs, and wrote this report and the commit.

## Other findings

- `ControlDrumRackPads` and `ControlDrumRackChains` failed in test-2.log with "build lists no loadable
  audiofileprocessor module". They passed in test-3.log after more targets were built. This looks like a build
  scope issue, and I did not investigate it.
