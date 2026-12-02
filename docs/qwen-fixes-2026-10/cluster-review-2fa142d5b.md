ALREADY-FIXED

# Cluster review-2fa142d5b: "Mixer loading discards valid master channel zero"

## Verdict
The finding describes a defect that is not on this branch. The main `Mixer::loadSettings` pass does not reject `num <= 0`. It loads master `num="0"`, and it rejects negatives. The only `<= 0` test is in the bus pre-pass, which is where the finding says it belongs. I changed no product code and added no test.

## Evidence (file:line)
- `src/core/Mixer.cpp:132-150` `parseProjectChannelIndex` returns `OutOfRange` only for `value < 0 || value > describedChannels`. Zero is `Ok`.
- `src/core/Mixer.cpp:123-126` `isSupportedProjectMixerIndex` is `index >= 0 && index <= describedChannels`.
- `src/core/Mixer.cpp:2952-2963` is the main pass. It uses that parser, skips only non-`Ok` kinds, and the comment says "Zero is the master ... its saved state must still load."
- `src/core/Mixer.cpp:2966-3025` then loads id, volume, pan, mute, solo, strip, name, colour, fx chain, rack, post-inserts, hardware IO, surround and bus-freeze into `m_mixerChannels[num]` with no `num <= 0` guard.
- `src/core/Mixer.cpp:2924` `if( busNum <= 0 ) { continue; }` is the only `<= 0` in `loadSettings`. It is in the bus pre-pass, because the master cannot be a bus.
- History: `git log -S'Zero is the master, a real channel that clear() creates' -- src/core/Mixer.cpp` gives `2d3c4f1b1a` and `9c1e5276a7`. `git merge-base --is-ancestor 2d3c4f1b1a HEAD` gave ANCESTOR_EXIT=0.
- Existing regression tests, both in `tests/src/core/MixerRoutingBackwardCompatTest.cpp`:
  - `aNonDefaultMasterSurvivesReload` (line 1004) loads master `num="0"` with volume 0.5, pan -0.5, muted and name "Mix", plus a `num="-1"` element. It asserts one channel and that all four values come back.
  - `aNegativeChannelNumberIsRejectedNotIndexed` (line 742) loads `num="-1"` and `send channel="-1"` and asserts they are refused. They create no channel, send or bus, and no sidechain route has a negative receiver.
  - `aMalformedChannelNumberDoesNotOverwriteTheMaster` (line 1038) covers non-numeric and empty `num`.

## Commands (run this session)
1. `cmake --build build --target MixerRoutingBackwardCompatTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` gave EXIT=0.
2. `cd build/tests && ctest -R MixerRoutingBackwardCompat --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` gave EXIT=0 ("100% tests passed out of 1").
3. `cd build/tests && ./MixerRoutingBackwardCompatTest -v2 > logs/test-2.log 2>&1; echo EXIT=$?` gave EXIT=0. The log has `PASS` lines for `aNonDefaultMasterSurvivesReload` and `aNegativeChannelNumberIsRejectedNotIndexed`, and `Totals: 20 passed, 0 failed`.

## Limits of the evidence
- The runtime test checks the master's name, volume, pan and mute. It does not check the master's effect chain, strip, rack, hardware IO or stable id. For those I rely on the code reading above, which shows the same loading path runs for `num` 0.
- No red/green proof was run, because there is no product change.

## Delegation
Haiku ran the build, ctest and verbose test run and reported exit codes. I checked its figures against `build-1.log`, `test-1.log` and `test-2.log`.

## Gates
`python3 .../feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` gave EXIT=1. It produced no PASS/FAIL table. The script crashed in its baseline step, where it runs `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...`, and the bunny-guard refused that command: "is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)". I did not look for a way around the refusal. This step is BLOCKED by the environment. This commit changes only this report (docs/), with no product, test or registration file.

## Self-check
- Regression test fails with the fix reverted and passes with it: not applicable, because there is no product change. The existing tests `aNonDefaultMasterSurvivesReload` and `aNegativeChannelNumberIsRejectedNotIndexed` pass on the current code (EXIT=0 for ctest and for the `-v2` run).
- Deterministic test: those tests load fixed XML strings through `Mixer::loadSettings`. They use no timing, sleeps or threads.
- Fix at the cause and complete: nothing was changed. I read every `<= 0` and `< 0` check on the channel-index path. `Mixer.cpp:2924` (bus pre-pass, the master cannot be a bus) is the only `<= 0` check, and it is correct. The main pass (`:2952`), the send targets (`:3036`, `:3082`) and the VCA member channel (`:3189`) all use `parseProjectChannelIndex`, which refuses only negative or too-large values.
- No collateral damage: no product code changed, so old projects load exactly as before.
- ALREADY-FIXED evidence: the code citations in "Evidence" above, plus commit `2d3c4f1b1a`, which is an ancestor of HEAD.
