ALREADY-FIXED

# Cluster 5335: Mixer and effect wrappers can dereference deleted objects

5335: ALREADY-FIXED

## Finding

`include/ScriptDawBindings.h:105` (historical line): `LuaMixerChannel` / `LuaEffectChain` / `LuaEffect`
were said to hold raw `MixerChannel*` / `EffectChain*` pointers. In the finding's scenario, a script keeps a channel
wrapper, removes the channel through `zene.command("mixer.remove_channel", ...)`, and then calls
`channel:gain()` or uses the chain wrapper.

## Why it is already fixed on this branch (HEAD 8e48d6bd35)

None of these wrappers holds a raw pointer any more. Each one stores stable ids and resolves them on every access:

- `include/ScriptDawBindings.h:119`: `LuaMixerChannel` has only `QString m_id;`, the "ch-<n>" id.
  `src/core/ScriptDawBindings.cpp:467-477`: the constructor stores `control::channelIdOf(channel)`, and
  `resolve()` calls `control::resolveMixerChannel(m_id, &error)` on each access. Every accessor
  (`gain()` at `:518-523`, `muted()`, `soloed()`, `sendCount()` …) null-checks the result.
- `include/ScriptDawBindings.h:204`: `LuaEffectChain` stores only `m_mixerChannelId`. Its `resolve()`
  (`src/core/ScriptDawEffects.cpp:87-92`) calls `ScriptDawBindings::mixerChannelEffectChain(id)` each time.
- `include/ScriptDawBindings.h:180-181`: `LuaEffect` stores `m_mixerChannelId` and `m_effectId`. The chain is looked up through
  `liveChain()` (`src/core/ScriptDawEffects.cpp:52-57`) and the device by id through `liveEffect()` (`:63-72`).
- The model sub-wrappers are covered too. `gainModel()` is id-based (`newMixerGainModel(m_id)`,
  `src/core/ScriptDawBindings.cpp:539-542`). `muteModel()` / `soloModel()` / `LuaEffect::parameter()` hand out
  `LuaBoolModel` / `LuaFloatModel`, which hold `QPointer<…>` (`include/ScriptBindings.h:150,167`), and that pointer clears when
  the model (a QObject member of the destroyed channel or effect) is destroyed.

These are the commits that fixed it. Both are ancestors of HEAD (`git merge-base --is-ancestor <sha> HEAD`, exit 0 for both):
- `e228edf8b3 fix(lua): resolve mixer channel views by stable id (cluster 1663)`. `git log -S"MixerChannel* m_channel" -- include/ScriptDawBindings.h`
  shows this commit removed the raw pointer that `6634d714f6` had introduced.
- `2b8af3d413 fix(lua): the device view resolves by stable id (cluster 1663)`.

The regression tests for this exact recipe already exist and pass:
- `tests/src/core/ScriptDawBindingTest.cpp:581` `aRemovedChannelsViewIsInert`: adds a channel, removes it via
  `zene.command("mixer.remove_channel")`, then reads `isValid/gain/muted/soloed/chain():isValid()/gainModel():isValid()`
  and writes `setGain`. All reads are inert.
- `tests/src/core/ScriptDawEffectsTest.cpp:203` `aDeviceViewOfARemovedChannelReadsNothing`: keeps a device view,
  removes its channel, and reads `isValid/index/id/parameterCount` → `after valid=false index=-1 id=[] params=0`.

I changed no product code, so there is no new regression test and no red/green run. The existing tests above are the
regression coverage that commits e228edf8b3/2b8af3d413 added for this defect.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5335.r1/logs)

- `cmake --build build --target zene ScriptDawBindingTest ScriptDawEffectsTest -j4 > logs/build-1.log 2>&1` → EXIT=0
- `cd build/tests && ctest -R "ScriptDawBindingTest|ScriptDawEffectsTest" --output-on-failure > logs/test-1.log 2>&1` → EXIT=0
  ("100% tests passed out of 2")
- `./ScriptDawBindingTest -o logs/test-4.txt,txt aRemovedChannelsViewIsInert` → EXIT=0
  (`PASS   : ScriptDawBindingTest::aRemovedChannelsViewIsInert()`, lua output `valid=false gain=0.0 muted=false soloed=false`,
  `chain=false gain-model=false`, `after-write valid=false`)
- `./ScriptDawEffectsTest -o logs/test-5.txt,txt aDeviceViewOfARemovedChannelReadsNothing` → EXIT=0
  (`PASS   : ScriptDawEffectsTest::aDeviceViewOfARemovedChannelReadsNothing()`)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` → EXIT=0,
  `RESULT: PASS` (all 8 gates PASS)

## Self-check

- Verdict evidence: file:line references above. Both fixing commits are ancestors of HEAD, and the existing regression tests pass (logs test-1, test-4, test-5).
- No product code changed, so registration, realtime, undo and control-command constraints are untouched. No test was added or
  modified, so no skip was introduced.
- Gates: feature_check EXIT=0, RESULT: PASS.
- Red/green with the product change reverted: does not apply. This session changed no product file (the commit touches only
  this report), so there was nothing to revert. The covering tests came in with the fixing commits
  (`git show --stat 2b8af3d413` lists `tests/src/core/ScriptDawBindingTest.cpp` +37 and `tests/src/core/ScriptDawEffectsTest.cpp` +34).
  I did not re-run them against the pre-fix code. They pass on HEAD (test-4.txt and test-5.txt, EXIT=0).
- Determinism: both tests run their Lua synchronously through `ScriptEngine::runString` and compare the printed log lines. They
  have no timers, sleeps or threads (`tests/src/core/ScriptDawBindingTest.cpp:581-612`, `tests/src/core/ScriptDawEffectsTest.cpp:203-229`).
- Fix at the cause and complete: every sibling was checked. Channel, chain and device views are id-based. Gain-model views are id-based
  (`ScriptDawBindings.cpp:539-542`). Mute/solo/effect-parameter views are `QPointer`-based (`include/ScriptBindings.h:150,167`).
  No raw target pointer remains in the mixer and effect wrappers (`include/ScriptDawBindings.h:119,180-181,204`).
- Collateral damage: none. No product code, saved data format, limit or check changed.
- ALREADY-FIXED evidence: `include/ScriptDawBindings.h:119`, `src/core/ScriptDawBindings.cpp:472-477`,
  `src/core/ScriptDawEffects.cpp:52-72,87-92`, and fixing commits e228edf8b3 and 2b8af3d413, both ancestors of HEAD.

Delegation: DeepSeek built `zene`, `ScriptDawBindingTest` and `ScriptDawEffectsTest` and ran the ctest family (build-1/test-1). It could not write to the log
folder in its sandbox, so I copied its logs in from `runs/5335.r1/delegate/01-deepseek/logs`. I ran the single-function test runs and
the gates myself because each was one short command. I did not use Sonnet: no code needed writing. Haiku was unavailable.

## Other findings

- `LuaMixerChannel` resolves by "ch-<n>" id. If channel ids are ever reused after a removal, a stale wrapper would address the
  new channel rather than dangle. That is not a memory-safety issue, and I did not investigate it here.
