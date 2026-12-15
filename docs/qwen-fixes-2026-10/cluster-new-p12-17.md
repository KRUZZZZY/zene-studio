FIXED

# Cluster new-p12-17: `dsp.get_state` reported an empty instrument track as a device chain

## Finding

The project-wide `dsp.get_state` (no `target`) filtered tracks with

```cpp
if (withDevicesOnly && target.chain->effects().empty() &&
    target.instrumentTrack == nullptr)
```

at `src/core/ControlCommandsDsp.cpp:91` before the change. Any `InstrumentTrack` satisfied it, whether or not an
instrument was loaded, so a track with no instrument and an empty effect chain was listed as a chain that carries
nothing.

## Verdict: REAL, with the code and the contract

- The command's own description is the contract: "with 'target' it reads exactly that target, an empty chain
  included; without it, every track and mixer channel that carries at least one device"
  (`src/core/ControlCommandsDsp.cpp:171-172`, published verbatim in `docs/CAPABILITIES-0.3.0.md:905` and in
  `tools/mcp-zene-control/zene_control/commands_snapshot.json`).
- `chainJson()` fills a chain entry from exactly two things: the chain's effects and, only when
  `track->instrument() != nullptr`, the `'inst'` entry (`src/core/ControlCommandsDsp.cpp:66-67`). A track with
  neither therefore produced `count: 0`, `devices: []` and no `instrument` key - a chain that carries no device.
- The resolver is what hands the filter that track: `resolveTrackTarget` sets `target->instrumentTrack` for every
  `InstrumentTrack` unconditionally (`src/core/ControlDeviceSupport.cpp:98-101`), and `InstrumentTrack` starts with
  `m_instrument(nullptr)` (`src/tracks/InstrumentTrack.cpp:73`), so a track created without an instrument (or whose
  instrument was removed) reaches the loop in that state.
- Reproduced before the fix: `test-1.log`, with the regression in place and the product code untouched:

```text
FAIL!  : DeviceToolsChainTest::anEmptyInstrumentTrackIsNotADeviceChain() 'chainOf(chains, id).isEmpty()' returned FALSE. (trk-9 carries no device (no effect, no instrument) and must not be a chain)
   Loc: [../../tests/src/core/DeviceToolsChainTest.cpp(261)]
Totals: 13 passed, 1 failed, 0 skipped, 0 blacklisted, 829ms
```

## Change

`src/core/ControlCommandsDsp.cpp` only:

- `carriesDevice(const ControlTarget&)` at `:86-90` - an effect in the chain, or a loaded instrument, i.e. the same
  two things `chainJson()` builds an entry from.
- The filter at `:100` is now `if (withDevicesOnly && !carriesDevice(target)) { continue; }`.

The explicit-target path (`oneChain`, `:149-159`) is untouched: a `target` still reads that target's empty chain,
which is what its half of the description promises. The unchanged description means the committed command snapshot
and the generated capability table stay valid - `ControlCommandsSnapshot` passes (`test-8.log`, exit 0).

## Regression test

`tests/src/core/DeviceToolsChainTest.cpp:250` `anEmptyInstrumentTrackIsNotADeviceChain`, beside the existing
project-wide read-back case (`:204`), with two helpers: `projectWideChains()` at `:121` and `chainOf()` at `:129`.
It drives three states in order:

1. an instrument track created without an instrument and with an empty chain is NOT in the all-chains result;
2. it is still addressable by `dsp.get_state {target}` (exit path unchanged: `count: 0`, no `instrument` key);
3. after `loadInstrument("tripleoscillator")` the same track IS listed and carries its `'inst'` entry - so a fix
   that dropped every instrument track would not pass.

`tests/CMakeLists.txt:3428-3433` adds `tripleoscillator` to the test's dependencies (the module the instrument rows
of the suite already load); it is built when the test target is built.

## Test matrix

| Path | Case | Result |
|---|---|---|
| normal | a track with a loaded instrument is listed with its `inst` entry | pass (`test-3.log`, `test-7.log`) |
| normal | a track/channel with an effect is listed (pre-existing case, `:204`) | pass (`test-4.log`) |
| failure (the finding) | an instrument track with no instrument and no effect is not a chain | fails without the fix (`test-1.log`, `test-5.log`), passes with it (`test-2.log`) |
| failure | the explicit-target read of that empty chain still succeeds | pass (`test-3.log`) |
| exhaustion | not applicable: no buffer, limit or pool in this path; `chains` is an unbounded array | - |
| reconfiguration | instrument loaded into the track afterwards (empty -> listed) is driven by the test itself | pass (`test-3.log`) |
| audio thread | `dsp.get_state` is a control-thread registry handler; the change adds no process/render code, no allocation on the audio path, no lock, no signal - `git diff` touches only JSON assembly and one bool test | see Self-check |
| platform | plain `QJsonObject`/`QJsonArray`, `dynamic_cast`, `QCOMPARE`; no Qt-6-only API, no `windows.h` names, no `std::filesystem` | - |

## Commands and EXIT codes

All logs are under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-17.r1/logs`.

| Step | Command | Exit | Log |
|---|---|---|---|
| RED build | `cmake --build build --target zene DeviceToolsChainTest -j4` | 0 | `build-1.log` |
| RED run | `cd build/tests && ctest -R DeviceToolsChainTest --output-on-failure` | 8 | `test-1.log` |
| GREEN build | `cmake --build build --target zene DeviceToolsChainTest -j4` | 0 | `build-2.log` |
| GREEN run | `cd build/tests && ctest -R DeviceToolsChainTest --output-on-failure` | 0 | `test-2.log` |
| GREEN, one slot | `./DeviceToolsChainTest anEmptyInstrumentTrackIsNotADeviceChain` | 0 | `test-3.log` |
| family | `cmake --build build --target DeviceToolsTest ClipEffectsTest ControlChainPresetTest -j4` | 0 | `build-3.log` |
| siblings | `ctest -R "DeviceToolsChainTest\|DeviceToolsTest\|ClipEffectsTest\|ControlChainPresetTest"` | 8 (ControlChainPresetTest, pre-existing - below) | `test-4.log` |
| 4b diff | `git diff -- src/core/ControlCommandsDsp.cpp > logs/fix.patch` | 0 | `fix.patch` |
| 4b revert | `git apply -R logs/fix.patch` | 0 | `step4b-revert.log` |
| 4b build (reverted) | `cmake --build build --target zene DeviceToolsChainTest -j4` | 0 | `build-4.log` |
| 4b RED | `ctest -R DeviceToolsChainTest --output-on-failure` | 8 | `test-5.log` |
| 4b collateral (reverted) | `ctest -R ControlChainPresetTest --output-on-failure` | 8 (same failure as with the fix) | `test-6.log` |
| 4b reapply | `git apply logs/fix.patch` | 0 | `step4b-reapply.log` |
| 4b build (restored) | `cmake --build build --target zene DeviceToolsChainTest -j4` | 0 | `build-5.log` |
| 4b GREEN | `ctest -R DeviceToolsChainTest --output-on-failure` | 0 | `test-7.log` |
| command canary | `ctest -R ControlCommandsSnapshot --output-on-failure` | 0 | `test-8.log` |
| project load | `cmake --build build --target MissingDevicesPreserveTest -j4` | 0 | `build-6.log` |
| project load | `ctest -R MissingDevicesPreserveTest --output-on-failure` | 0 | `test-9.log` |

The 4b pair in full:

```text
git diff -- src/core/ControlCommandsDsp.cpp > .../logs/fix.patch      EXIT=0
git apply -R .../logs/fix.patch                                        EXIT=0
cmake --build build --target zene DeviceToolsChainTest -j4             EXIT=0   (build-4.log)
cd build/tests && ctest -R DeviceToolsChainTest --output-on-failure    EXIT=8   (test-5.log)
git apply .../logs/fix.patch                                           EXIT=0
cmake --build build --target zene DeviceToolsChainTest -j4             EXIT=0   (build-5.log)
cd build/tests && ctest -R DeviceToolsChainTest --output-on-failure    EXIT=0   (test-7.log)
```

`test-5.log` (product change reverted) contains
`FAIL!  : DeviceToolsChainTest::anEmptyInstrumentTrackIsNotADeviceChain() 'chainOf(chains, id).isEmpty()' returned FALSE.`
and `Totals: 13 passed, 1 failed`; `test-7.log` (fix restored) contains
`1/1 Test #416: DeviceToolsChainTest .............   Passed` and `100% tests passed out of 1`.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gate-1.log`, unpiped `EXIT=0`):

```text
feature-check kads-new-p12-17 (base 8e48d6bd3, 3 changed files; logs in .../build/feature-check)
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

Re-run after this report was added to the tree - `gate-2.log`, `4 changed files`, `RESULT: PASS`, unpiped `EXIT=0` -
and again through the pre-submit check, whose own `gates (feature_check.py)` row reads PASS (`submit-2.log`, `EXIT=0`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0 (`build-4.log`), `ctest -R DeviceToolsChainTest` EXIT=8
  (`test-5.log`, the assertion at `tests/src/core/DeviceToolsChainTest.cpp:261`). Restored: `git apply logs/fix.patch`
  EXIT=0, rebuild EXIT=0 (`build-5.log`), same ctest EXIT=0 (`test-7.log`). The first RED, before any product edit,
  is `test-1.log` EXIT=8.
- **The test is deterministic.** No sleeps, no timing, no threads: it creates a track, asks the registry
  synchronously (`ControlRegistry::instance()->invoke`), loads a real module by name and asks again. The only
  injected value is the plugin name `tripleoscillator`, which the test target now depends on
  (`tests/CMakeLists.txt:3432`), and the tracker numbers the test reads come from `control::trackIdOf()` on the
  object it just created.
- **The fix is at the cause and complete.** The filter is the only place that decides which chains the project-wide
  read lists; `appendChannelChains` (same file, `:105-124`) already applied "effects only" to channels and is
  unchanged and consistent. The explicit-target path (`oneChain`) is untouched, as its own half of the contract
  requires. No sibling command in this file is affected (next bullet); `ControlCommandsSnapshot` still passes
  (`test-8.log`).
  Other readers of the all-chains result that I checked: `src/gui/ModulatorPanel.cpp:135` filters to `ch-` ids only,
  so it never saw track chains; the scripted tests (`tests/control-*.py`) enumerate `fx-<n>` ids.
- **No collateral damage.** No serialization, save, load or undo code is touched (`src/core/ControlCommandsDsp.cpp`
  builds a read-only JSON reply; the reversibility table already classes `dsp.get_state` as `NotMutating`,
  `src/core/ControlReversibilityTablePassive.cpp:308`), so old projects load as before - proved by
  `MissingDevicesPreserveTest` (a project whose instrument plugin is missing, i.e. a real instrument track with
  `instrument() == nullptr`, loads, is preserved and saves back unchanged): `test-9.log` EXIT=0. No limit or check
  was added. The one behavioural narrowing is exactly the reported one: an instrument-less track no longer appears
  in the project-wide list; it remains addressable by `target`.
- **ALREADY-FIXED / FALSE-POSITIVE question.** Not claimed; the verdict is REAL (evidence above), so this item is
  answered by the verdict evidence.
- **Sibling commands in the command file I changed.** `dsp.get_state` is the only id in the `dsp` group
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json`: `dsp ids ['dsp.get_state']`), so it is its own
  sibling set and it is the one I changed. The two reads inside it stay distinct and consistent with the
  description: without `target` the list is filtered by `carriesDevice()`, with `target` the chain is reported
  regardless (`oneChain`). Its other neighbours in the same file - `appendChannelChains`, `countDevices`,
  `allChains` - are untouched; channels already used the "effects only" rule and `device_count` still sums the
  `count` values of whatever is listed.
- **Family run.** `test-4.log` (with the fix): `DeviceToolsTest` Passed, `ClipEffectsTest` Passed,
  `DeviceToolsChainTest` Passed, `ControlChainPresetTest` failed at
  `ControlChainPresetTest.cpp:592` `loadEffects(source, 2, &ids) == 1`. That is a build-tree fact, not this change:
  the tree builds one effect module (`build/plugins/libamplifier.so`; the only other module is
  `libtripleoscillator.so`), so `plugin.list` offers one loadable effect. Proved pre-existing by running the same
  test with my product change reverted: `test-6.log` EXIT=8, the identical assertion and values.

## Other findings

- `ControlChainPresetTest::aCapturedChainAppliesToASecondTrackWithTheSameDevicesAndValues` cannot pass in this
  build tree until a second effect module is built: it demands two loadable effects and only `amplifier` exists here
  (`test-4.log`, `test-6.log`). Unrelated to this fix; the same assertion fails with the product change reverted.
- `cmake --build` in this worktree queues behind the shared build guard for roughly 3-5 minutes per invocation;
  every build above was started as a background process and waited for, not run under a short shell timeout.
