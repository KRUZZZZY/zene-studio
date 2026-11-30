ALREADY-FIXED

# Cluster new-p14-131: LADSPA processing appears to use a mutex on the audio path

new-p14-131: ALREADY-FIXED

## Finding

Luna's patrol (low confidence, by inference) pointed at `plugins/LadspaEffect/LadspaEffect.h:69`.
It noted `processLock()`/`processUnlock()` hooks next to an `m_pluginMutex` and asked whether
the hooks lock that mutex around `DefaultEffect` processing.

## Decision and evidence

ALREADY-FIXED on this branch by commit `32335cfa8b` ("Fix LADSPA audio-path mutex and
zero-input effect (clusters 4179, new-p15-94)"). `git merge-base --is-ancestor 32335cfa8b HEAD`
gave EXIT 0. `git log -S m_pluginMutex -- plugins/LadspaEffect/` shows that commit as the
latest change to touch the name. `m_pluginMutex` no longer occurs anywhere in
`plugins/LadspaEffect/`; an fff search for it returned no match.

Current code on `bugs/qwen-new-p14-131` (HEAD 3436a808b):

- `plugins/LadspaEffect/LadspaEffect.h:82-88`: the mutex is gone. In its place are
  `std::atomic<bool> m_reconfiguring` and `std::atomic<int> m_processorsInFlight`, and the
  comment documents the realtime handoff.
- `plugins/LadspaEffect/LadspaEffect.cpp:288-304` `processLock()`: an atomic load, a
  `fetch_add`, a re-check, and a `fetch_sub` on refusal. There is no mutex, no wait, no
  allocation and no log.
- `plugins/LadspaEffect/LadspaEffect.cpp:309-312` `processUnlock()`: a single `fetch_sub`.
- `plugins/LadspaEffect/LadspaEffect.cpp:135-177` `changeSampleRate()` (GUI thread, a Qt
  slot on `AudioEngine::sampleRateChanged`): sets `m_reconfiguring`, yields until
  `m_processorsInFlight` drains, re-instantiates, then clears the flag. Only the
  reconfiguring thread waits.
- `include/AudioPlugin.h:164-168` and `:266`: the audio-path caller skips the block when
  `processLock()` returns false. It never blocks.

This is the nonblocking handoff the finding asks for. Race reasoning (local TSan does not run on
this machine): every operation uses seq_cst. An audio block either sees
`m_reconfiguring == true` on the second load and backs out, or its `fetch_add` is ordered
before the reconfigurer's store, so the reconfigurer's drain loop sees the claim and waits
for `processUnlock()`.

## Regression test (already on the branch)

`tests/src/plugins/PluginPortsMigrationTest.cpp:2095`
`ladspaEffectProcessLockTakesNoExclusiveMutex` claims `processLock()` twice from one
thread. With the old non-recursive QMutex, the second claim was refused. The 4179 report
recorded this test's RED (EXIT 1) and GREEN (EXIT 0) runs against that fix.

## Commands run this session

| Step | Command | EXIT |
|---|---|---|
| build | `cmake --build build --target zene ladspaeffect PluginPortsMigrationTest -j4 > .../logs/build-1.log 2>&1` | 0 |
| test | `cd build/tests && ./PluginPortsMigrationTest ladspaEffectProcessLockTakesNoExclusiveMutex ladspaEffectSurvivesFailedInstantiationsDuringSampleRateChange > .../logs/test-1.log 2>&1` | 0 (`Totals: 4 passed, 0 failed, 0 skipped`) |
| family | `cd build/tests && ctest -R PluginPortsMigration --output-on-failure > .../logs/test-2.log 2>&1` | 8 (`Totals: 95 passed, 4 failed, 2 skipped`; the 4 failures are unrelated, see Other findings) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1` | 0 (`RESULT: PASS`, all 8 gates PASS) |

`.../logs` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-131.r1/logs`.

There is no product change, so there is no fix.patch and no red/green revert cycle for this
cluster.

## Other findings

`ctest -R PluginPortsMigration` fails on 4 subtests unrelated to the LADSPA process gate
(test-2.log). I did not investigate them and did not fix them here:
- `malletsVoiceLimitIsEnforcedPerInstrument` (PluginPortsMigrationTest.cpp:2801): Mallets
  note silenced.
- `malletsVoiceLimitSurvivesDeviceChange` (:2959): Mallets note silenced before the device
  change.
- `nonRealtimeLadspaEffectsAreInvalid` (:1633): the SWH Decimator test fixture was not loaded.
- `slice8PluginsAreLiveAndExact` (:6101): malletsstk rendered silence.

My build covered only `zene ladspaeffect PluginPortsMigrationTest`, so a stale `malletsstk`
or fixture module may cause these. That is unverified.

Delegation: DeepSeek ran the build and test commands. Its report claimed the log folder was
read-only and that it had written its logs to /tmp. When I checked, the log folder was writable
(`touch` EXIT 0) and the /tmp logs did not exist, so I could not use its results and reran
every command myself. Sonnet and Haiku were unavailable this session (plan limit).

## Self-check

- **Test fails with the product change reverted and passes with it.** This cluster makes no
  product change, so there is nothing of its own to revert. The fix and its regression test,
  `ladspaEffectProcessLockTakesNoExclusiveMutex`, came in with `32335cfa8b`. That commit's
  report, `docs/qwen-fixes-2026-10/cluster-4179.md` lines 63-80, records RED EXIT 1 and
  GREEN EXIT 0, plus a second RED EXIT 1 / GREEN EXIT 0 revert cycle. I did not rerun that
  revert cycle this session. This session I saw GREEN only: test-1.log, EXIT 0,
  `PASS : ...ladspaEffectProcessLockTakesNoExclusiveMutex()`.
- **Deterministic.** The test claims `processLock()` twice from a single thread. A QMutex is
  non-recursive, so a mutex-based gate would refuse the second claim. The test uses no
  threads, sleeps or clocks (PluginPortsMigrationTest.cpp:2095).
- **At the cause and complete.** I changed nothing. I checked the existing fix's callers and
  siblings. `include/AudioPlugin.h:121-123` declares the default hooks, and both call sites
  (`AudioPlugin.h:166` and `:266`) treat `false` as "skip this block", with no wait. The only
  writer of the handoff state is `changeSampleRate()` at `LadspaEffect.cpp:135-177`, which
  runs on the GUI thread as the slot for `AudioEngine::sampleRateChanged`. No other code in
  `plugins/LadspaEffect/` refers to a mutex (fff search for `m_pluginMutex`: 0 matches).
- **No collateral damage.** This commit changes documentation only. `git show --stat HEAD`
  lists one file under docs/. It changes no saved data, limits or checks.
- **ALREADY-FIXED evidence.** `plugins/LadspaEffect/LadspaEffect.h:82-88` holds atomics in
  place of the mutex. `plugins/LadspaEffect/LadspaEffect.cpp:288-304` is a lock-free
  `processLock()`. `plugins/LadspaEffect/LadspaEffect.cpp:309-312` is `processUnlock()`.
  `git merge-base --is-ancestor 32335cfa8b HEAD` returned EXIT 0.
