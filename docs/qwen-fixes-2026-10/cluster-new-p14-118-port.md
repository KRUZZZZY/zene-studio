FIXED

# cluster new-p14-118-port — Instrument parameter indices can change as child models change

## Verdict: REAL, fixed (hand-ported to the target HEAD)

The finding is real on this branch. `include/Instrument.h:285-286` states the contract:

> Only models with a non-empty display name are counted; the order is the QObject child
> order and is stable for the instrument's lifetime.

The implementation did not hold it: `Instrument::parameterCount()` / `parameterModel()` /
`parameterName()` rebuilt the recursive list of named descendant models on every call
(`src/core/Instrument.cpp:42-60` before this change). A named model added under an earlier
child took an index already handed out, and destroying a named model pulled every later
model one slot down. Both paths feed index-addressed callers: Lua
(`LuaInstrument::parameterModel`) and the control surface (`plugin.param_get`,
`plugin.param_set`, `dsp.get_state`, `plugin.param_search`, automation `inst/<index>` ids).

This branch is the port onto the target HEAD (`6eb5ab5b31`). The product changes were
hand-applied rather than replaying `7c32eddd27` verbatim, so cluster 2891's
`parameterSetResult()` and same-value no-op path remain in `plugin.param_set`, and
`DeviceAbUndoTest` remains registered.

## The fix

### Instrument layer

`src/core/Instrument.cpp`:

- `ParameterSlots` (`:86-91`) is a per-instrument, mutex-guarded, append-only list of
  `QPointer<AutomatableModel>` with a lookup hash (`ParameterSlotRegistry` `:93-97`).
- `parameterSlotsLocked()` (`:108-121`) appends a named model the first time it is seen and
  never reorders or reuses a slot. A destroyed model's `QPointer` nulls in place; a new model
  reusing the address is appended.
- `parameterCount()` (`:357-362`), `parameterModel()` (`:365-374`) and `parameterName()`
  (`:377-387`) read the slot list; a destroyed slot answers `nullptr` / empty name instead of
  another parameter. `~Instrument()` erases the registry entry (`:150-153`).

### Stable control slots

- `include/ControlDeviceSupport.h:196-217` adds `ControlParameter { index, model }`,
  `controlInstrumentParameterSlots()`, `controlEffectParameterSlots()`, the
  `controlParameterList(const QList<ControlParameter>&)` overload and the
  `controlResolveParameterIn(const QList<ControlParameter>&, ...)` overload; `:191-194`
  declares the shared port enumerator `controlAppendLinkedModelGroupParameters()`.
- `src/core/ControlParameterSlots.cpp` (new translation unit, also added to
  `src/core/CMakeLists.txt`) holds the per-device slot registry (`DeviceParameterSlots`
  `:59-66`), `appendFirstSeen()` (`:91-103`) and `deviceParameterSlots()` (`:110-138`). The
  instrument's own slots are fed first, then its `LinkedModelGroup` ports
  (`controlInstrumentParameterSlots` `:177-188`), so a later parameter takes the next free
  index rather than a port's index. `controlParameterList()` drops dead slots but keeps live
  entries' indices (`:164-175`); `parameterByIndex()` refuses a destroyed index with typed
  `NotFound` naming the index (`:212-229`); `controlResolveParameterIn()` (`:276-281`)
  resolves against stable indices.
- The `Instrument::aboutToBeDestroyed` connection that erases a dead device's entry is made
  outside the registry mutex (`ControlParameterSlots.cpp:127-136`), avoiding lock inversion.

### Consumers and hand-ported command surface

- `src/core/ControlCommandsPluginParams.cpp`:
  - `layerParameterSlots()` / `controlDeviceParameterSlots()` (`:46-92`) return
    `QList<ControlParameter>` for the instrument, layers and effects; the old
    `controlDeviceParameters()` (`:95-106`) delegates to it and keeps its compact live-model
    shape.
  - `indexOfModel()` (`:131-138`) consumes `QList<ControlParameter>` and reports the stable
    slot `parameter.index` (not a list position); `parameterResult()` (`:141-152`) and
    `parameterSetResult()` (`:155-166`) both take `QList<ControlParameter>`.
  - `plugin.param_get` (`:195-207`) and `plugin.param_set` (`:282-291`) resolve against the
    slot list.
  - Cluster 2891 is preserved: the same-value no-op path at `:310-319` still calls
    `parameterSetResult()` with slots and returns no transaction/step. The changed path at
    `:323-333` computes `stableIndex = indexOfModel(parameters, model)` and writes that stable
    index into the transaction inverse args (`:332`) instead of `models.indexOf(model)`.
- `src/core/ControlCommandsDsp.cpp:75-77`: `dsp.get_state` lists
  `controlInstrumentParameterSlots()` through `controlParameterList()`.
- `src/core/ControlCommandsDeviceParams.cpp:203-224,231,243`: `plugin.param_search` searches
  stable slots and reports each hit's stable index; destroyed slots are not hits (aliases are
  computed on the live models so alias positions still line up).
- `src/core/ControlAutomationSupport.cpp:161-170`: automation parameter entries
  (`inst/<index>`) use the stable instrument slot index and omit destroyed slots.
- `controlInstrumentParameters()` (`src/core/ControlDeviceSupport.cpp:355-362`) remains the
  compact live-model list for GUI/remote/randomise callers; `controlEffectParameters()` keeps
  its per-call rule for effects.

No control commands were added or renamed, so the command snapshot is unchanged.

## Test matrix

Both regressions are new files registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`
and `tests/all-sources.txt`. `tests/upstream-modifications.txt` records the
`src/core/Instrument.cpp` change. `DeviceAbUndoTest` remains in `tests/CMakeLists.txt` and ran
green, covering cluster 2891's no-op write path.

`tests/src/core/InstrumentParameterStabilityTest.cpp`:

| Path | Case | Result |
| --- | --- | --- |
| reconfiguration (insert) | `aModelAddedUnderAnEarlierChildDoesNotRepointAnIndex` — a named model added under an earlier container keeps indices 0..2 and takes 3 | fails pre-fix, passes post-fix |
| failure (removal) | `aDestroyedParameterLeavesItsOwnSlotEmpty` — destroyed index is `nullptr`/empty, neighbours stay put | fails pre-fix, passes post-fix |
| normal / exhaustion | `indicesOutsideTheListAnswerNothing`, `eachInstrumentKeepsItsOwnParameters` | pass both ways |
| audio thread | accessors documented control/scripting thread only; no render code touched | n/a |
| platforms | `QMutex`/`QMutexLocker`, `QPointer`, `QHash`, `QList`, `std::unordered_map`; no Qt-6-only API | builds here (GCC, Qt 6.12) |

`tests/src/core/ControlInstrumentParameterStabilityTest.cpp` drives the real command surface
via `ControlRegistry` (`setReady(true)`) and `Engine::init(true)` with a probe instrument that
publishes Volume/Pan plus a `LinkedModelGroup` port:

| Path | Case | Result |
| --- | --- | --- |
| failure (removal) | `aDestroyedParameterIndexIsRefusedNotRepointed` — `plugin.param_get index:1` is typed `NotFound`, not Pan; index 2 still Port A | fails pre-fix, passes post-fix |
| reconfiguration (addition) | `anAddedParameterDoesNotTakeThePortIndex` — Gain appears after ports at index 3, Port A stays 2 | fails pre-fix, passes post-fix |
| normal write | `theSetterWritesTheModelTheIndexNamed` — `plugin.param_set index:2` writes Port A, not Gain | fails pre-fix, passes post-fix |
| normal read | `theListingCarriesTheSameIndices` — `dsp.get_state` lists `0:Volume`, `2:Port A`, `3:Gain` | fails pre-fix, passes post-fix |
| exhaustion / invalid | out-of-range index, empty name/index, ambiguity unchanged; `DeviceToolsTest`/`DeviceDspTest`/`DevicePanelTest` pass | family green |
| audio thread | control-thread only; no audio-path code changed | n/a |
| platforms | same Qt 5/6/MSVC/GCC-compatible primitives; `QTEST_GUILESS_MAIN` | builds here |

## Commands and exit codes (copied from logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-118-port.r3/logs`)

Baseline before edits:

0. `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
   /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-118-port`
   → `gates-0-baseline.log`, EXIT=0, all eight rows PASS.

RED (tests added, product code untouched):

1. `cmake --build build --target cmake_check_build_system` → `build-1-reconfigure.log`,
   EXIT=0.
2. `cmake --build build --target InstrumentParameterStabilityTest
   ControlInstrumentParameterStabilityTest -j4` → `build-2-red.log`, EXIT=0.
3. `cd build/tests && ctest -R
   "^(InstrumentParameterStabilityTest|ControlInstrumentParameterStabilityTest)$"
   --output-on-failure` → `test-1-red.log`, **EXIT=8**. Failures:
   `InstrumentParameterStabilityTest::aModelAddedUnderAnEarlierChildDoesNotRepointAnIndex`
   (`parameterModel(1)` returned the added model, `:141`),
   `::aDestroyedParameterLeavesItsOwnSlotEmpty` (`parameterModel(1)` returned FALSE,
   `:165`), and all four command cases in `ControlInstrumentParameterStabilityTest`
   (`aDestroyedParameterIndexIsRefusedNotRepointed` `:199`,
   `anAddedParameterDoesNotTakeThePortIndex` `:216`, `theSetterWritesTheModelTheIndexNamed`
   `:232`, `theListingCarriesTheSameIndices` `:250`).

GREEN:

4. After applying the product changes: `cmake --build build --target zene
   InstrumentParameterStabilityTest ControlInstrumentParameterStabilityTest -j4` →
   `build-3-green.log`, EXIT=0.
5. `cd build/tests && ctest -R
   "^(InstrumentParameterStabilityTest|ControlInstrumentParameterStabilityTest)$"
   --output-on-failure` → `test-2-green.log`, **EXIT=0** (`100% tests passed out of 2`).
6. Family: `cmake --build build --target DeviceAbUndoTest DeviceToolsTest DeviceDspTest
   DevicePanelTest ControlAutomationScriptTest -j4` → `build-7-family-final.log`, EXIT=0;
   `cd build/tests && ctest -R
   "^(InstrumentParameterStabilityTest|ControlInstrumentParameterStabilityTest|DeviceAbUndoTest|DeviceToolsTest|DeviceDspTest|DevicePanelTest|ControlAutomationScriptTest)$"
   --output-on-failure` → `test-6-family-final.log`, **FAMILY_EXIT=0** (7/7 passed,
   including `DeviceAbUndoTest`).

4b — proof the tests catch the bug (product hunks only, tests kept):

7. `git diff --cached -- include/ControlDeviceSupport.h src/core/CMakeLists.txt
   src/core/ControlAutomationSupport.cpp src/core/ControlCommandsDeviceParams.cpp
   src/core/ControlCommandsDsp.cpp src/core/ControlCommandsPluginParams.cpp
   src/core/ControlDeviceSupport.cpp src/core/ControlParameterSlots.cpp
   src/core/Instrument.cpp > .../logs/fix.patch` → EXIT=0 (876 lines).
8. `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-118-port.r3/logs/fix.patch`
   → **REVERT_EXIT=0**.
9. `cmake --build build --target zene InstrumentParameterStabilityTest
   ControlInstrumentParameterStabilityTest -j4` → `build-5-reverted-red.log`, EXIT=0.
10. `cd build/tests && ctest -R
    "^(InstrumentParameterStabilityTest|ControlInstrumentParameterStabilityTest)$"
    --output-on-failure` → `test-4-red-proof.log`, **RED_EXIT=8** (same failures as above).
11. `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-118-port.r3/logs/fix.patch`
    → **APPLY_EXIT=0**.
12. `cmake --build build --target zene InstrumentParameterStabilityTest
    ControlInstrumentParameterStabilityTest -j4` → `build-6-restored-green.log`, EXIT=0.
13. `cd build/tests && ctest -R
    "^(InstrumentParameterStabilityTest|ControlInstrumentParameterStabilityTest)$"
    --output-on-failure` → `test-5-green-proof.log`, **GREEN_EXIT=0** (2/2 passed).

Gates:

14. `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-118-port`
    → `gates-1.log`, **GATES_EXIT=0**, all eight rows PASS (`fork-sources`,
    `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`,
    `doc-figures`, `complexity`, `file-length`).

## Self-check

- **Regression fails reverted, passes restored:** RED_EXIT=8 on `test-4-red-proof.log`
  (4 failures in `ControlInstrumentParameterStabilityTest`, 2 in
  `InstrumentParameterStabilityTest`); GREEN_EXIT=0 on `test-5-green-proof.log` (2/2 passed).
- **Deterministic test:** no wall-clock timing, sleeps, threads or races. The tests inject
  tree changes deterministically (`addParameter` / `delete` a named model on a probe
  instrument) and drive the registered command handlers synchronously through
  `ControlRegistry::instance()->invoke(...)` after `ControlRegistry::setReady(true)`.
- **Cause and completeness:** every consumer of the instrument parameter index was checked
  with fff `multi_grep` for `controlInstrumentParameters`, `controlDeviceParameters`,
  `controlResolveParameter`, `controlResolveParameterIn`, `controlParameterList`:
  `plugin.param_get`/`param_set`, `dsp.get_state`, `plugin.param_search`, and automation
  parameter ids all consume the stable slots (`ControlCommandsPluginParams.cpp:46-106,131-166,
  195-207,282-333`, `ControlCommandsDsp.cpp:75-77`,
  `ControlCommandsDeviceParams.cpp:203-224,231,243`,
  `ControlAutomationSupport.cpp:161-170`). `controlInstrumentParameters()` keeps the compact
  live list for GUI/remote/randomise callers (`ControlDeviceSupport.cpp:355-362`), and
  `controlDeviceParameters()` in `ControlCommandsPluginParams.cpp:95-106` builds the same
  compact live list from slots so `plugin.randomise`/`plugin.blend` are unchanged. Sibling
  commands in the changed command files: `plugin.param_get`, `plugin.param_set`,
  `plugin.param_search` and `dsp.get_state` are the index consumers and were all switched;
  the other `plugin.*` commands either operate on devices/tracks or resolve by name via the
  per-call effect path (`controlResolveParameter`), which is intentionally unchanged and was
  not broken by the instrument slot change. `plugin.param_rename` does not address instrument
  parameters by index; `plugin.randomise`/`plugin.blend` use the live list.
- **No collateral damage:** no project/XML/JSON serialization or schema changed; the wire
  shape of `parameter` entries is unchanged (the `index` field now keeps its stable value).
  First-time ordering is identical to the previous child-order walk for every live model, and
  effect parameters keep their previous per-call indexing. `DeviceAbUndoTest` (including the
  cluster 2891 same-value no-op case) passed in the final family run; old projects load as
  before because no save format changed.
- **Realtime / undo / commands:** all new registry accessors walk the QObject tree and
  allocate, documented as control/GUI-thread only (`include/ControlDeviceSupport.h:205`);
  nothing new is on the audio render path. `plugin.param_set` still adds one journal
  checkpoint per changed write, keeps cluster 2891's no-op path without a step/transaction,
  and its inverse args now use the stable slot index. No control command was added or
  changed in schema.
- **Verdict evidence:** the finding is REAL (not ALREADY-FIXED/FALSE-POSITIVE); the contract
  is `include/Instrument.h:285-286` and the pre-fix tree-walk implementation was
  `src/core/Instrument.cpp:42-60` (see `git show HEAD:src/core/Instrument.cpp` before this
  commit), now replaced by the slot registry.
- **Porting checkpoint:** `ControlCommandsPluginParams.cpp` was hand-ported against this
  HEAD: `parameterSetResult()` and the same-value no-op path are retained from cluster 2891,
  `parameterResult()`/`parameterSetResult()`/`indexOfModel()` consume
  `QList<ControlParameter>` and report the slot index, slots flow through both no-op and
  changed write replies, and the transaction inverse uses `stableIndex` instead of
  `models.indexOf(model)`. Both regressions and all source-list entries are present, and
  `DeviceAbUndoTest` is still registered and passing (7/7 family run).

## Other findings

None observed in this scope.
