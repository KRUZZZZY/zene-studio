FIXED

# Cluster new-p10-557: unsigned CLAP channel counts narrowed to a signed `int`

## Verdict and evidence

REAL, in a narrower form than the finding words it. The finding's "corrupted layout / mis-sized buffers" does not
happen (see "What the bug was"), but the unchecked narrowing was real and left a negative count in the host's
public port descriptors.

- `plugins/ClapEffect/ClapHost.cpp:131` (before the fix) was
  `port.channelCount = static_cast<int>(portInfo.channel_count);` where `channel_count` is a `uint32_t`
  (`plugins/CarlaBase/carla/source/includes/clap/audio-buffer.h:30`). It is the only reader of
  `clap_audio_port_info_t` in the host (`ClapHost.cpp:119`).
- What the bug was: a plug-in reporting `UINT32_MAX` left `HostedPlugin::ports()[i].channelCount == -1` (and
  `0x80000000` left `INT_MIN`). `mapPorts()` (`plugins/ClapEffect/ClapBusMap.cpp:49-51, 104`) tests `channelCount > 0` /
  `<= 0`, so the layout silently dropped such a port, while a count like 65536 is clamped to 128. So no
  out-of-range allocation happened, but the descriptor handed out a negative width and the behaviour for
  "too big" depended on an implementation accident of the wrap.
- The earlier cluster `new-p10-1` (FALSE-POSITIVE) only examined counts that fit an `int` (65,536). Counts above
  `INT_MAX` were not covered, which this cluster tests.

## Fix

`plugins/ClapEffect/ClapHost.cpp:131-134`: a count above `INT32_MAX` is refused like an unreadable port: the
descriptor keeps its slot (the plug-in's port index is what its buffers are handed by) with `channelCount 0`, which
`mapPorts()` already treats as unusable. Counts that fit an `int` are unchanged (and still clamped to
`MaxChannelsPerAudioBuffer` by `mapPorts`), so no saved project or plug-in that works today changes behaviour.
Nothing runs on the audio thread: `scanAudioPorts()` runs on the main thread at load/prepare. No control command was
added.

## Regression test

- `tests/src/plugins/ClapHostPortCountTest.cpp` (new target `ClapHostPortCountTest`, `tests/CMakeLists.txt`), slot
  `testAChannelCountAboveIntMaxIsNeverNegative` (the other slot, `testTheOverflowingPortKeepsItsSlotAndTheMainInputItsIndex`,
  guards the layout and passes before and after; it protects the slot/index contract).
- Fixture: `tests/data/clap-test-plugin/clap-test-gain.c` gains the layout `huge-sidechain` (stereo main input plus a
  side-chain whose `channel_count` is `UINT32_MAX`), selected with `CLAP_TEST_GAIN_LAYOUT` like its siblings.
- Deterministic: no clock, thread or sleep; the test loads the fixture and reads `ports()` / `busLayout()`.
- It goes through code that exists on the base (`HostedPlugin::load`, `ports()`, `busLayout()`), so with the fix
  reversed it builds and fails on its assertion.
- Test matrix: normal path = existing `ClapHostTest` family (unchanged, passes); failure = `UINT32_MAX` count;
  exhaustion = the count is refused rather than allocated; reconfiguration = same code path is used by the
  rescan in `prepare` (`scanAudioPorts` is the single writer); audio thread = untouched; platform = plain C++20,
  `INT32_MAX` from `<cstdint>` (already used at `ClapHost.cpp:147`).
- No skips (`QSKIP`/`QEXPECT_FAIL`) anywhere.

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-557.r1/logs`)

| Step | Command | Result |
|---|---|---|
| RED build | `cmake --build build --target ClapHostTest -j4 > red-build-a.log` then `cmake --build build --target ClapHostPortCountTest -j4 > red-build-b.log` | EXIT=0, EXIT=0 |
| RED test | `cd build/tests && ctest -R ClapHostPortCountTest --output-on-failure > red-test-2.log` | EXIT=8: `FAIL! ... testAChannelCountAboveIntMaxIsNeverNegative() 'port.channelCount >= 0' returned FALSE. (port 'Side-chain' reports channelCount -1)`; Totals: 3 passed, 1 failed |
| GREEN build | `cmake --build build --target ClapHostPortCountTest ClapHostTest ClapBusMapTest ClapEffectIntegrationTest -j4 > green-build.log` | EXIT=0 |
| GREEN test | `ctest -R 'ClapHostPortCountTest\|ClapHostTest\|ClapBusMapTest\|ClapEffectIntegrationTest\|ClapLoaderErrorTest'` > green-test.log | ClapBusMapTest, ClapHostTest, ClapHostPortCountTest, ClapEffectIntegrationTest Passed; ClapLoaderErrorTest "Not Run" (not built, not part of this change); ctest EXIT=8 only for that |
| 4b revert | `git diff -- plugins/ClapEffect/ClapHost.cpp > fix.patch` EXIT=0; `git apply -R fix.patch` EXIT=0 | patch 17 lines |
| 4b red | `cmake --build build --target ClapHostPortCountTest -j4 > inv-build.log` EXIT=0; `ctest -R ClapHostPortCountTest --output-on-failure > inv-test.log` | EXIT=8, same FAIL! line, Totals: 3 passed, 1 failed |
| 4b reapply | `git apply fix.patch` EXIT=0; rebuild (`reapply-build.log`) EXIT=0; `ctest -R ClapHostPortCountTest > reapply-test.log` | EXIT=0 |
| Final (after a whitespace-only indentation fix of the new comment) | `cmake --build build --target ClapHostPortCountTest ClapHostTest -j4 > final-build.log`; `ctest -R 'ClapHostPortCountTest\|ClapHostTest\|ClapBusMapTest' > final-test.log` | EXIT=0, EXIT=0, 3/3 passed |
| Gates | `python3 .../feature_check.py <worktree> > gate-1.log` | EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS) |

The first RED attempt (`red-build.log`, `red-test.log`) did not run: the build tree had no `ClapHostPortCountTest`
target yet and a configure is blocked in this lane, so an existing target was built first to make make regenerate.

## Other findings

- None beyond the above. The new-p10-1 report's "unreachable" reasoning missed counts above `INT_MAX`; not edited here.

## Delegation

Haiku (4 starts): the RED build and test runs, the GREEN build and test run, the inverse-patch (4b) sequence
including the patch/apply/reapply runs, and the final rebuild and test. I wrote the fix, the fixture mode, the test,
the report and checked each log myself (RED and final logs read directly; the 4b and GREEN results taken from the
Haiku report plus `fix.patch` and the log tails).

## Self-check

- **Red/green:** with `ClapHost.cpp` reverted (`git apply -R fix.patch`) the test FAILS, ctest EXIT=8
  (`inv-test.log`: port 'Side-chain' reports channelCount -1); with the fix re-applied it PASSES, EXIT=0
  (`reapply-test.log`, `final-test.log`).
- **Deterministic:** no clock, thread, sleep or race. The seam is the fixture's `CLAP_TEST_GAIN_LAYOUT=huge-sidechain`
  environment switch, set before `plugin.load` and unset right after; the assertion reads `ports()` and `busLayout()`
  on the main thread.
- **Complete:** `scanAudioPorts()` (`ClapHost.cpp:107-138`) is the only reader of `clap_audio_port_info_t` in
  `plugins/ClapEffect`, `plugins/ClapInstrument`, `src` and `include`; the other `channel_count` uses in the host
  (`ClapHost.cpp:456,476`) widen a non-negative `int` into the `uint32_t` buffer field and cannot overflow.
  Consumers of the descriptor (`mapPorts` `ClapBusMap.cpp:49-51,104`, `outputBusesOf` `ClapBusMap.cpp:127`) already
  skip `channelCount <= 0`, so they are consistent with the new 0.
- **No collateral damage:** counts up to `INT32_MAX` convert exactly as before and are still clamped to
  `MaxChannelsPerAudioBuffer` (128) by `mapPorts`; the effective layout for a count above `INT_MAX` is unchanged
  (the port was already dropped), only the descriptor no longer reports a negative width. Saved projects do not store
  port channel counts. `ClapHostTest`, `ClapBusMapTest`, `ClapEffectIntegrationTest` pass.
- **Verdict is FIXED**, so no ALREADY-FIXED/FALSE-POSITIVE citation is needed.
- **Gate note:** `all-sources-reproduce` / `fork-sources` first passed while the new test file was untracked and
  failed once it was committed; the one-line `tests/all-sources.txt` entry (what the header recipe derives) fixed it.
