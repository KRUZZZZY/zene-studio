FIXED

# cluster new-p23-135: LADSPA effect channel classification depended on port names

## Verdict: REAL
- `src/core/LadspaManager.cpp:212-249`: `getPluginInputs/Outputs` count every audio port by direction (`LADSPA_IS_PORT_INPUT/OUTPUT` + `LADSPA_IS_PORT_AUDIO`); `addPlugins` (:172-173, :183-184) stores that as `inputChannels`/`outputChannels`.
- `plugins/LadspaEffect/LadspaEffect.cpp` (before the fix, :62-77): `isChannelInputPort/OutputPort` additionally required the upper-cased port name to contain "IN" / "OUT". `pluginInstantiation` uses them for the layout check (~:401) and for the `ChannelIn`/`ChannelOut` classification (~:454, :461). `m_processors = DEFAULT_CHANNELS / inputChannels` (:384) is derived from the manager's count.
- Effect: an audio port named e.g. "Left"/"Right" was counted by the manager but fell through to the `AudioRateInput`/`AudioRateOutput` branch. `processImpl` never copied the host audio into or out of it, so the effect output stayed dry (audio not processed).

## Fix
`plugins/LadspaEffect/LadspaEffect.cpp:59-76`: both predicates now classify by `isPortAudio && isPortInput` / `isPortOutput` only, the same rule as the manager. They remain the single source for both the layout guard and the port loop, so the two cannot drift.
Collateral check: plugins whose audio ports contain IN/OUT in their names classify exactly as before. Port-count guards (`mappedInputs/Outputs * processors <= DEFAULT_CHANNELS`, :397-433) are unchanged and now count the same ports as the manager. The `AudioRateInput/Output` branches in the port loop become unreachable for audio ports and are left untouched (no behaviour change outside the bug). No audio-thread code was changed (`processImpl` untouched), no control commands added.

## Regression test
`tests/src/plugins/PluginPortsMigrationTest.cpp`: `ladspaEffectProcessesAudioPortsWithoutDirectionInTheirNames` with the test-only descriptor wrapper `LadspaNeutralAudioPortNames` (renames amp_1181's audio ports to "Left"/"Right", otherwise the real plugin). It loads the effect, sets +6 dB, processes a constant buffer (0.25, -0.25) and requires the output to be 0.25*10^(6/20). Deterministic: no timing, no threads.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-135.r1/logs)
| step | command | EXIT |
|---|---|---|
| RED build (after a compile fix in the test) | `cmake --build build --target zene PluginPortsMigrationTest -j4 > build-red2.log` | 0 |
| RED | `cd build/tests && ./PluginPortsMigrationTest ladspaEffectProcessesAudioPortsWithoutDirectionInTheirNames > test-red2-direct.log` | 1 (`FAIL! ... audio ports without IN/OUT in their names were not processed`) |
| GREEN build | `cmake --build build --target zene PluginPortsMigrationTest -j4 > build-green.log` | 0 |
| GREEN | same direct test run > test-green-direct.log | 0 |
| GREEN family | `cd build/tests && ctest -R PluginPortsMigrationTest --output-on-failure > test-green.log` | 8 (see below) |
| 4b revert | `git diff -- plugins/LadspaEffect/LadspaEffect.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b revert build | `cmake --build build --target zene PluginPortsMigrationTest -j4 > build-4b-revert.log` | 0 |
| 4b revert test | direct test run > test-4b-revert-direct.log | 1 (FAIL) |
| 4b reapply | `git apply fix.patch` | 0 |
| 4b reapply build | `cmake --build ... > build-4b-reapply.log` | 0 |
| 4b reapply test | direct test run > test-4b-reapply-direct.log | 0 (PASS) |

Family run (`test-green.log`): 97 passed, 4 failed, 2 skipped. The four failures are unrelated to this change and are environmental: `malletsVoiceLimitIsEnforcedPerInstrument`, `malletsVoiceLimitSurvivesDeviceChange`, `slice8PluginsAreLiveAndExact` (STK rawwaves files not found at `.../thirdparty/stk-rawwaves/`), and `nonRealtimeLadspaEffectsAreInvalid` (`SWH Decimator test fixture was not loaded`). The same four fail in the reverted run (`test-4b-revert-full.log`, EXIT=5, with my test as the fifth failure), so they pre-exist without the fix. I did not fix them.

## Gates
`python3 .../feature_check.py <worktree>` (logs/gates.log) did not run: EXIT=1. The script runs `git checkout -q --detach` in its baseline tree and the lane guard refuses it: `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568...' is not allowed in a Bunny lane`. I did not work around the refusal. Gates (complexity, file length, registration) are therefore UNVERIFIED by the script. Manually: no new function was added to product code (two predicates simplified); the test file gained about 110 lines (it is an existing, already large file); `plugins/LadspaEffect/LadspaEffect.cpp` has a new line in `tests/upstream-modifications.txt`.

## Delegation:
Haiku ran the first RED build/test (found the `processAudioBuffer` protected-access compile error) and extracted the failing test names from the long green log. I did the design, test, fix, 4b run and report myself.

## Other findings
- `LadspaEffect.cpp` `AudioRateInput`/`AudioRateOutput` audio-port branches are now dead code for audio ports.
- Pre-existing environment failures above (STK rawwaves missing, SWH Decimator fixture not loaded).
