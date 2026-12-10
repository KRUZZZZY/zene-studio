FIXED

## Finding

A one-chain routing selection is omitted from the project file
(`src/core/Rack.cpp`, historical line 364): the "empty rack" check ignored
`m_selectedChain`, so selecting chain 0 on a one-chain rack and saving lost the
selection.

## Decision: REAL

`Rack::saveSettings()` decided whether to write the `<rack>` element from the
chain list, the macro count and the zone count only
(src/core/Rack.cpp:376-378 before the fix). The chain selector offers chain 0
even when it is the only chain (`src/gui/RackMenu.cpp:90-105` loops
`chain = -1 .. chains-1`), and `rack.set_selected` accepts it
(src/core/ControlCommandsRack.cpp:359-364 refuses only indexes that are not a
chain). With no parallel chain, macro or zone, the element was never written,
so the `selected` attribute was lost. A reload restored Parallel, and a chain
added afterwards was routed too - the state the user had switched away from
was gone.

## Fix

src/core/Rack.cpp:376-380: the emptiness check now also requires
`m_selectedChain == Parallel`. A non-default selection is written as
`<rack version="2" selected="0">` with no `<chain>` children, and loads back as
chain 0 selected.

## Regression test

`tests/src/core/RackTest.cpp`, slot `aOneChainSelectionSurvivesSaveAndReload`:
it clears the rack, selects chain 0 on the one-chain rack, saves the mixer,
asserts the `<rack selected="0">` element exists with no chain children,
reloads, asserts the selection survived, then adds a second chain and asserts
only chain 0 is routed.

* RED without the product change:
  `FAIL! : RackTest::aOneChainSelectionSurvivesSaveAndReload() '!savedRack.isNull()' returned FALSE. (the selection of chain 0 on a one-chain rack was not saved)`
  at tests/src/core/RackTest.cpp:643, ctest exit 8.
* GREEN with it: ctest 1/1 passed, exit 0; the direct run prints
  `RACK_EVIDENCE one-chain-selection-saved selected=0 chains=0`.

## Test matrix

| path | covered by |
| --- | --- |
| normal path (select chain 0, save, reload) | the new test: element present, `selected="0"`, reload keeps 0 |
| failure path (no element written) | RED run above: the test fails at `!savedRack.isNull()` without the fix |
| exhaustion | not applicable: the selection is one int attribute, no buffer or limit is involved |
| reconfiguration (chain added after reload) | the new test: `addChain()` then `routedChains() == {0}` |
| audio-thread constraints | no realtime code touched: the change is in `saveSettings()`, control-thread persistence only |
| supported platforms | `QDomDocument`/`QString` only; no platform-specific code |

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-234.r1/logs`.

```
cmake --build build --target RackTest -j4                 BUILD_EXIT=0   (build-2-racktest-red.log)
cd build/tests && ctest -R '^RackTest$' --output-on-failure TEST_EXIT=8  (test-2-racktest-red.log, RED)
cmake --build build --target RackTest zene -j4            BUILD_EXIT=0   (build-3-racktest-green.log)
cd build/tests && ctest -R '^RackTest$' --output-on-failure TEST_EXIT=0  (test-3-racktest-green.log)
build/tests/RackTest aOneChainSelectionSurvivesSaveAndReload EXIT=0      (test-4-racktest-onechain-direct.log)
git diff -- src/core/Rack.cpp > .../logs/fix.patch        DIFF_EXIT=0
git apply -R .../logs/fix.patch                           REVERT_EXIT=0
cmake --build build --target RackTest -j4                 BUILD_EXIT=0   (build-4-racktest-reverted.log)
cd build/tests && ctest -R '^RackTest$' --output-on-failure TEST_EXIT=8  (test-5-racktest-reverted-red.log, RED)
git apply .../logs/fix.patch                              APPLY_EXIT=0
cmake --build build --target RackTest -j4                 BUILD_EXIT=0   (build-5-racktest-reapplied.log)
cd build/tests && ctest -R '^RackTest$' --output-on-failure TEST_EXIT=0  (test-6-racktest-reapplied-green.log)
cmake --build build --target ZeneRackTest -j4             BUILD_EXIT=0   (build-6-zeneracktest.log)
cd build/tests && ctest -R RackTest --output-on-failure   TEST_EXIT=0   (test-7-racktest-family.log, 2/2)
python3 .../feature_check.py <worktree>                   EXIT=0        (feature-check.log, RESULT: PASS)
```

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.**
  With `git apply -R` of the fix: ctest `TEST_EXIT=8`
  (`FAIL! ... '!savedRack.isNull()' returned FALSE`, test-5-racktest-reverted-red.log).
  With the fix re-applied: ctest `TEST_EXIT=0` (test-6-racktest-reapplied-green.log).
* **The test is deterministic.** It uses no wall-clock timing, sleep, thread or
  race: one thread drives `Rack::setSelectedChain`, `Mixer::saveSettings`,
  `Mixer::loadSettings` and `addChain` in order, and every assertion is on an
  exact value (`selected="0"`, chain count, `routedChains() == {0}`). The only
  seam is the existing `saveMixer()`/`mixerChannelElement()` helpers, which read
  the serialized XML instead of private members.
* **The fix is at the cause and complete.** `saveSettings()` is the only writer
  of the rack element (called from src/core/Mixer.cpp:2769); `loadSettings()`
  already reads `selected` (src/core/Rack.cpp:440), so write and read now agree.
  The two places that can set a one-chain selection were checked:
  `rack.set_selected` accepts chain 0 (src/core/ControlCommandsRack.cpp:359-364)
  and the UI offers it (src/gui/RackMenu.cpp:90-105). Siblings in the same
  emptiness check: macros and zones were already included; the split is noted
  under Other findings and was deliberately not changed.
* **No collateral damage.** The change only makes the element be written in a
  case where it was previously dropped, so every project that had no rack
  (all fields at their defaults) still writes no element -
  `anOldProjectWithNoRackStillLoads` passes - and a project with a malformed
  selector still round-trips un-wired (`aMalformedSelectorDoesNotBecomeChainZero`,
  `anOverflowingSelectorDoesNotBecomeChainZero`,
  `aSelectorThatNamesNoChainLoadsAsBefore` all pass in the green run). No new
  limit or check was added that another caller could exceed.
* **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is FIXED.

## Other findings

* `Rack::saveSettings()` has the same shape for `m_split`: `m_split.save(rack)`
  writes an active split (src/core/Rack.cpp:386), but the split is not part of
  the emptiness check, so a rack whose only state is a split re-saves without
  it. Reachable only by loading such XML, or by setting a split on a two-chain
  rack and removing both chains - `rack.split` refuses a split with fewer than
  two chains (src/core/ControlCommandsDeviceTools.cpp:158-162). Not fixed here:
  it is not the reported bug and would change persistence behaviour beyond it.
