FIXED

# cluster new-p10-328: Rack chain index attributes are ignored while loading

## Verdict: REAL
- `src/core/Rack.cpp` `Rack::saveSettings` writes `index` = position+1 on every `<chain>` (was line 380).
  `Rack::loadSettings` then appended chains in document order and never read it (old loop, was line ~414-421).
  Macro targets, zones and `selected` name chains by that position (`Rack::chain(int)`, Rack.cpp:80-84), so a reordered
  document moved every chain those refer to.

## Fix (src/core/Rack.cpp)
- New helpers `savedChainPosition` and `chainsInPositionOrder` (anonymous namespace). `loadSettings` loads chains in saved-index order.
- No `index` on any chain (older project): document order, exactly as before.
- Index missing on some chains, repeated, non-int or outside 1..N: no consistent layout, so the element is kept opaque
  through the existing `m_unsupportedSettings` path (the one an unknown rack version uses). Nothing is lost on the next save, and no chain is guessed.
- No control command, no audio-thread code touched (load path only, inside the existing model-change guard flow).

## Regression tests (tests/src/core/RackZonesTest.cpp)
- `chainsLoadAtTheirSavedIndex` (fails without fix), `inconsistentChainIndexesAreRefusedAndKept` (fails without fix),
  `chainsWithoutIndexKeepDocumentOrder` (compatibility guard, passes both ways).
- Deterministic: XML fixtures only, no timing.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-328.r1/logs)
- RED (product change reverted with `git apply -R fix.patch`):
  `cmake --build build --target zene RackZonesTest -j4` > build-1-red.log EXIT=0;
  `cd build/tests && ctest -R RackZones --output-on-failure` > test-1-red.log EXIT=8 :
  `chainsLoadAtTheirSavedIndex` FAIL at RackZonesTest.cpp:619 (`rack.chain(1)->isEnabled()` FALSE);
  `inconsistentChainIndexesAreRefusedAndKept` FAIL at :658 (chainCount 3, expected 1).
- GREEN (fix re-applied with `git apply fix.patch`, EXIT=0):
  `cmake --build build --target zene RackZonesTest RackMacrosTest -j4` > build-2-green.log EXIT=0;
  `ctest -R RackZones` > test-3-green-zones.log EXIT=0 (all 15 slots pass);
  `ctest -R Rack` > test-2-green.log EXIT=8: RackMacrosTest and RackZonesTest passed; 9 others Not Run (executables not built in that pass);
  ControlDrumRackPads/ControlDrumRackChains failed there with "build lists no loadable audiofileprocessor module" (environment; not Rack code).
- Siblings: built RackTest RackZoneRoutingTest RackZoneFeedRunTest RackDeferredLifetimeTest DrumRackPadsTest EffectRackAddTest (build-3-siblings.log EXIT=0);
  `ctest -R "RackTest|RackZoneRouting|RackZoneFeedRun|RackDeferredLifetime|DrumRackPads|EffectRackAdd"` > test-4-siblings.log EXIT=8,
  solely because ZeneRackTest matched the regex and its executable was never built (Not Run); the other 7 tests, including ControlDrumRackPads, passed.
- Gates: `python3 .../feature_check.py <worktree>` > gates-1.log EXIT=1: BLOCKED. The script runs
  `git -C .../gate-baselines/tree checkout -q --detach <sha>`, which the bunny-guard refuses ("not allowed in a Bunny lane"), then raises CalledProcessError.
  I did not work around it, so the PASS/FAIL table was not produced. Complexity: the two new helpers are small (loop + 3 branches each); not measured by the gate.

## Not verified
- feature_check gate table (blocked, above); ZeneRackTest (not built); ControlDrumRackChains in a re-run.

## Delegation
Haiku ran the red build/test, green build/test, and the sibling build/test, and reported exit codes and failing lines, which I cross-checked against the logs' names.

## Other findings
- ControlDrumRackPads/Chains failed once with "no loadable audiofileprocessor module" before the later build, and ControlDrumRackPads passed afterwards: environment-dependent on plugin build state.

## Self-check
- Fails reverted, passes fixed: test-1-red.log (fix reverted via `git apply -R fix.patch`) EXIT=8 with the two FAIL lines above;
  test-3-green-zones.log (fix re-applied) EXIT=0. The compatibility test `chainsWithoutIndexKeepDocumentOrder` passes in both runs, as intended.
- Deterministic: fixtures are fixed XML strings loaded through `Rack::loadSettings`; no timers, sleeps, threads or clocks.
- Complete: `<chain>` elements are read only in `Rack::loadSettings` (fff search of src/: only Rack.cpp:83-84 and the writer at :421). The zone and macro loaders
  only get `chainCount()` / positions and are unchanged; save is unchanged and already writes index = position+1, so save->load round-trips are identical.
- No collateral damage: a rack with no `index` attributes (older projects) loads in document order as before; a correctly ordered rack (index 1..N in order,
  the only form the writer produces) loads identically. Only reordered, duplicate, partial or out-of-range indexes change: reordered ones now load at their index, inconsistent
  ones stay opaque (as an unknown rack version already does) and re-save unchanged. No limit was added that other callers could exceed.
- Not ALREADY-FIXED/FALSE-POSITIVE: verdict is FIXED.
- Gates item (feature_check.py) FAILS here only because the script's own `git checkout --detach` is refused by the bunny-guard (gates-1.log); not worked around.
