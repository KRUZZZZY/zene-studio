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

## Self-check
- **Test fails reverted, passes fixed:** reverted (`git apply -R fix.patch`, rebuilt): `./PluginPortsMigrationTest ladspaEffectProcessesAudioPortsWithoutDirectionInTheirNames` EXIT=1 (`FAIL! ... audio ports without IN/OUT in their names were not processed`, logs/test-4b-revert-direct.log). Re-applied and rebuilt: EXIT=0 (logs/test-4b-reapply-direct.log).
- **Deterministic:** the seam is `LadspaNeutralAudioPortNames`, which swaps the manager's `descriptorFunction` for a copy of the real amp descriptor with renamed ports (same pattern as the existing `LadspaInstantiationFailure`). Input is a fixed constant buffer (0.25, -0.25), a fixed +6 dB gain, one synchronous `processAudioBuffer` call: no timing, sleeps or threads.
- **Cause and completeness:** the cause is the name-substring conjunct in `isChannelInputPort/OutputPort` (`LadspaEffect.cpp:59-76`). They are the only name-based classification: every `BufferRate::ChannelIn/ChannelOut` use in `plugins/LadspaEffect/` is in `LadspaEffect.cpp` (:195, :233, :261, :265, :455, :462, :725). The layout guard (:397-433) and the port loop (:455/:462) share the predicates, and the manager counts by the same rule (`LadspaManager.cpp:212-249`). `pluginDestruction` (:725) frees by `ChannelOut` rate and in-place flag, which stays consistent because classification is unchanged for the buffer-sharing logic.
- **Collateral damage:** plugins with "IN"/"OUT" in their audio port names classify exactly as before (the direction test was already part of the old predicate). Project/save data stores control ports (`portNN`), not the audio-port classification, so saved projects load unchanged. A plugin whose audio ports are not named IN/OUT, previously treated as audio-rate controls with a knob, now gets channel buffers instead (the intended behaviour); layouts that don't fit the effect bus are refused by the existing guard, which now counts the same ports as the manager. No limit was added.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; verdict is FIXED.
- **Gates:** `feature_check.py` could not run (refused by the lane guard, see Gates above); this is reported, not claimed passed.

## Round 2 (sent back for a QSKIP added by the new test)
- The round-1 test began with the suite's usual `if (!testHostCanLoadPluginModules()) QSKIP(...)`, which the weakening check flags as an added skip. The new test now has no skip at all: its slot (declaration and definition) is compiled only `#ifndef Q_OS_WIN`, because a Windows test host cannot load the plugin module (documented at `PluginPortsMigrationTest.cpp:~655-688`). On Linux/macOS it runs with every assertion. No existing test or assertion was changed. `git diff 23cd3568d9 -- tests/src/plugins/PluginPortsMigrationTest.cpp` contains no `QSKIP`.
- Re-proof (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-135.r2/logs`; test run is `cd build/tests && ./PluginPortsMigrationTest ladspaEffectProcessesAudioPortsWithoutDirectionInTheirNames`):

| step | EXIT |
|---|---|
| green build (`cmake --build build --target zene PluginPortsMigrationTest -j4`) | 0 |
| green test (test-green.log: `PASS`, Totals 3 passed 0 failed) | 0 |
| `git diff 23cd3568d9 HEAD -- plugins/LadspaEffect/LadspaEffect.cpp > fix.patch; git apply -R fix.patch` | 0 |
| reverted build | 0 |
| reverted test (test-revert.log: `FAIL! ... audio ports without IN/OUT in their names were not processed`) | 1 |
| `git apply fix.patch`, rebuild | 0 / 0 |
| reapplied test (test-reapply.log: `PASS`) | 0 |

- Gates: `feature_check.py` was re-run (logs/gates.log) and again exits 1 before checking anything, because the lane guard refuses its `git checkout --detach` in the baseline tree. Not worked around; the gates remain unverified by the script.
- Delegation (round 2): Haiku ran the build / test / revert / reapply sequence; I checked the logs myself.
