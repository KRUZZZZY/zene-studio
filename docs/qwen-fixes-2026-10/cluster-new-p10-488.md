FIXED

# Cluster new-p10-488: a corrupt stored bus overflows the range test and names an impossible destination

## Finding

`setupFor()` (`src/core/AudioIoSetup.cpp:235`) reads a device's stored setup and `fill()` (`:104`) drops the stored buses
that do not fit the side's channels with `bus.start + bus.width > side.channels`. `start` and `width` come straight from
the config JSON (`sideFromStorage`, `src/core/AudioIoSetup.cpp:128-140`), so a hand-edited or older store can carry
`start = INT_MAX` and `width = 2`: the sum is signed overflow, the test cannot drop the bus, and the bus stays in the
setup. Its name then resolves through `parseDestination` (`:344-351`, `*out = Destination{bus.start, bus.width}` at
`:348`) to a destination no output can carry, and the same wrapped sum in `validBus` (`:148`) makes the write path accept
it again.

## Verdict: REAL, with the evidence seen this session

- **Read path.** Before the fix, the new case loaded a four-channel store with five buses (`Main` 0/2, `Overflow`
  `INT_MAX`/2, `Behind` -4/2, `Nothing` 2/0, `Past` 3/2) and got **4** buses back instead of 1: `test-1-red.log` says
  `FAIL! : HardwareIoTest::aCorruptStoredBusNeverBecomesADestination() Compared values are not the same`,
  `Actual (static_cast<int>(setup.outputs.buses.size())): 4`, `Expected (1): 1`, `Loc: [../../tests/src/core/HardwareIoTestParts2.h(184)]`.
  The `INT_MAX` bus survived the range test, and so did the negative start, the zero width and the bus past the count.
- **It is not cosmetic.** The same run then died: `Received signal 11 (SIGSEGV), code SEGV_MAPERR, at instruction
  address 0x000056436461462b`, and the faulting frame is
  `0x56436461462b <_ZN4lmms7audioio12_GLOBAL__N_1L9validSideERKNS0_4SideEP7QString+1323>` — `validSide`, which inlines
  `validBus`. The failing case left the corrupt store in memory (QCOMPARE returns from the case), the next case
  `aStillMismatchedOutputCountAsksForARestart` drove `audio.io_setup` -> `writeSetup` -> `validSide` -> `validBus`, and
  `validBus`'s unchecked `for (int c = bus.start; ...) { taken[c] ... }` (`:156-159`) indexed `taken[INT_MAX]`.
- **Reach.** `fill` is reached from `setupFor` (`:241-242`); its product callers are `currentSetup()`
  (`src/core/ControlHardwareIoSupport.cpp:76-79`, which every hardware I/O command uses: `io_list` through `ioReport()`
  and `io_setup` through `readSides`/`writeSetup`, `src/core/ControlCommandsHardwareIo.cpp:120-121` and `:148`), and the
  mixer strip's hardware menu (`src/gui/MixerStripInfo.cpp:152`).

## Fix

One checked predicate for the one rule, in `src/core/AudioIoSetup.cpp`:

- `insideChannels(bus, channels)` (`:97-100`) tests
  `width >= 1 && width <= channels && start >= 0 && start <= channels - width`. It is a **difference**, so no sum can
  overflow, whatever `channels` is (even a corrupt negative or `INT_MAX` count: `width <= channels` is tested before the
  subtraction).
- `fill` (`:108`) drops a bus that is not inside the side's channels — the same place and the same fallback as before
  ("with none left, the default pairs come back", `:109-114`), now with checked arithmetic.
- `validBus` (`:152`) applies the same rule, so `writeSetup` -> `validSide` refuses the bus before it can reach the
  `taken[]` loop. The error message is unchanged: "bus '%1' leaves the %2 channels".
- `parseSide` (`:302`) applies the same rule where it keeps the buses that still fit a new count.

The header and its declared contracts are untouched; only the definition changed.

## Sibling check (every path that evaluates the same sum or consumes the bus)

| Place | Decision |
| --- | --- |
| `fill` `:108` (stored buses) | fixed: checked rule, keeps the default-pair fallback |
| `validBus` `:152` (the write path, `audio.io_setup` -> `writeSetup`) | fixed: same rule, same message |
| `parseSide` `:302` (a new channel count on an existing side) | fixed: same rule |
| `sideJson` `:290` (`bus.start + bus.width <= granted`, `audio.io_list`) | unchanged: it only ever sees buses `fill` kept, which are now inside their channels |
| `parseDestination` `:338` (`out->start + out->width`) | unchanged: `out` comes from `parseChannels`, bounded by `MaxChannels` (`:195`) |
| `ControlHardwareIoSupport.cpp:43` (`outputStatus`, `destination.start + destination.width`) | unchanged: destinations are bounded by `parseChannels`/`parseDestination` |
| `HardwareOutputBus::add` (`src/core/HardwareOutputBus.cpp:63`) | already overflow-safe (`start > MaxChannels - sides`), untouched |
| `pairLabel` `:89` (`start + 1`, `start + 2`) | unchanged: now only ever called with a bus inside its side |

## Regression test

`tests/src/core/HardwareIoTestParts2.h` (`aCorruptStoredBusNeverBecomesADestination`, declared in
`tests/src/core/HardwareIoTest.cpp`). It is the existing file for this area; no new file was added.

Test matrix it covers:

- **normal path:** the honest bus `Main` (0/2) is kept and `parseDestination("Main")` still yields `{0, 2}`;
- **failure path:** `Overflow` (`INT_MAX`/2), `Behind` (-4/2), `Nothing` (2/0) and `Past` (3/2) are dropped and none of
  their names parses as a destination, and every kept bus satisfies `start >= 0 && width >= 1 && start <= channels - width`;
- **exhaustion path:** with every stored bus corrupt, `setupFor` falls back to the default pairs `Out 1/2` and `Out 3/4`
  (the documented behaviour of `fill`), not to an empty or corrupt set;
- **reconfiguration / write path:** a hand-built `Setup` with the same `INT_MAX` bus is refused by `writeSetup` with a
  non-empty error and the stored entry is left exactly as it was;
- **audio thread:** no new code on a per-period path (the change is in the config reader and writer, main thread only);
  `theRoutedRenderAllocatesNothing` and the rest of the family still pass;
- **platforms:** plain C++20 with `<limits>`, no Qt 6-only API and no compiler-specific arithmetic.

Determinism: no clock, no sleeps, no threads, no ordering between cases. The case injects the stored JSON through
`ConfigManager::setValue` (in memory) with constant values and reads it back with `audioio::setupFor`; the outcome is a
pure arithmetic/bounds decision. It restores the config text it found (`config->setValue(section, attribute, stored)`)
and re-stores the entry it captured (`audioio::restoreEntry`), so it leaves no shared state changed.

## Commands and results

All commands were run in the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-488` (except `ctest`, run from
`build/tests`) and logged in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-488.r1/logs`.

| step | command | EXIT | log |
| --- | --- | --- | --- |
| RED build (test added, fix absent) | `cmake --build build --target HardwareIoTest -j4 > logs/build-1-red.log 2>&1; echo EXIT=$?` | 0 | `build-1-red.log` |
| RED run | `cd build/tests && ctest -R '^HardwareIoTest$' --output-on-failure > logs/test-1-red.log 2>&1; echo EXIT=$?` | 8 | `test-1-red.log` (the new case fails 4 vs 1; then SIGSEGV in `validSide`/`validBus`) |
| GREEN build | `cmake --build build --target zene HardwareIoTest -j4 > logs/build-2-green.log 2>&1; echo EXIT=$?` | 0 | `build-2-green.log` (`AudioIoSetup.cpp` recompiled, `zene` and the test relinked) |
| GREEN family | `cd build/tests && ctest -R 'HardwareIo' --output-on-failure > logs/test-2-green.log 2>&1; echo EXIT=$?` | 0 | `test-2-green.log` (2/2: `HardwareIoTest`, `ControlHardwareIo`) |
| GREEN case, direct | `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_CONTROL_CHECK_RESULTS=1 ./HardwareIoTest aCorruptStoredBusNeverBecomesADestination > logs/test-3-green-single.log 2>&1; echo EXIT=$?` | 0 | `test-3-green-single.log` (`PASS : HardwareIoTest::aCorruptStoredBusNeverBecomesADestination()`) |
| 4b: save product patch | `git diff -- src/core/AudioIoSetup.cpp > logs/fix.patch; echo DIFF_EXIT=$?` | 0 | `fix.patch` (45 lines) |
| 4b: revert | `git apply -R logs/fix.patch; echo REVERT_EXIT=$?` | 0 | |
| 4b: build unfixed | `cmake --build build --target zene HardwareIoTest -j4 > logs/build-3-reverted.log 2>&1; echo EXIT=$?` | 0 | `build-3-reverted.log` (`AudioIoSetup.cpp` recompiled) |
| 4b: RED on unfixed | `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_CONTROL_CHECK_RESULTS=1 ./HardwareIoTest aCorruptStoredBusNeverBecomesADestination > logs/test-4-red-proof.log 2>&1; echo EXIT=$?` | 1 | `test-4-red-proof.log` (`Actual ...: 4`, `Expected (1): 1`, `Totals: 2 passed, 1 failed`) |
| 4b: re-apply | `git apply logs/fix.patch; echo REAPPLY_EXIT=$?` | 0 | |
| 4b: build fixed | `cmake --build build --target zene HardwareIoTest -j4 > logs/build-4-restored.log 2>&1; echo EXIT=$?` | 0 | `build-4-restored.log` |
| 4b: GREEN again | `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_CONTROL_CHECK_RESULTS=1 ./HardwareIoTest aCorruptStoredBusNeverBecomesADestination > logs/test-5-green-proof.log 2>&1; echo EXIT=$?` | 0 | `test-5-green-proof.log` (`PASS ...`, `Totals: 3 passed`) |
| neighbour build | `cmake --build build --target ImportTrackIoTest -j4 > logs/build-5-importtrackio.log 2>&1; echo EXIT=$?` | 0 | `build-5-importtrackio.log` (its binary was not in this build tree, so the first family run reported it "Not Run") |
| neighbour family, before its binary existed | `cd build/tests && ctest -R 'HardwareIo\|ImportTrackIo' --output-on-failure > logs/test-6-green-family.log 2>&1; echo EXIT=$?` | 8 | `test-6-green-family.log` (`387 - ImportTrackIoTest (Not Run)` — missing executable, not a failure; `HardwareIoTest` and `ControlHardwareIo` passed) |
| neighbour family, after the build | `cd build/tests && ctest -R 'HardwareIo\|ImportTrackIo' --output-on-failure > logs/test-7-green-family.log 2>&1; echo EXIT=$?` | 0 | `test-7-green-family.log` (3/3 passed: `HardwareIoTest`, `ImportTrackIoTest`, `ControlHardwareIo`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1-feature-check.log 2>&1; echo EXIT=$?` | 0 | `gate-1-feature-check.log` (`RESULT: PASS`, 8/8: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

Without the fix the case reports `4` where the side has room for `1`; with the fix it passes. The probe is not a
tautology: the assertion compares the loaded bus count and each bus's position against the stored channel count, both
read back from the store the case injected.

## Registration

No new product file and no new test file. `src/core/AudioIoSetup.cpp` is already listed in `tests/fork-sources.txt:1653`
and its header at `:1030`; the test files are already listed (`tests/src/core/HardwareIoTest.cpp:2839`,
`tests/src/core/HardwareIoTestParts1.h:788`, `tests/src/core/HardwareIoTestParts2.h:789`). Nothing inherited from
upstream changed, so `tests/upstream-modifications.txt` is untouched. The registration gate passes
(`gate-1-feature-check.log`).

## Realtime, undo and commands

- Nothing new on the audio thread: the change is in `audioio::setupFor`/`fill`/`validBus`/`parseSide`, which read and
  write the config file on the main thread. No allocation, lock, wait or log was added to a per-period function, and
  `HardwareOutputBus` is untouched. `theRoutedRenderAllocatesNothing` still passes (`test-2-green.log`).
- Undo is one honest step as before: `audio.io_setup` still captures the entry before the write and registers one
  `addUndoStep` (`src/core/ControlCommandsHardwareIo.cpp:146-150`), untouched; `anEmptyIoSetupAddsNoUndoStep` and
  `theInterfaceIsNamedPerDeviceAndUndone` still pass.
- No control command was added for this bug fix, so the `ControlCommandsSnapshot` canary is unchanged.

## Files in this commit

- `src/core/AudioIoSetup.cpp`
- `tests/src/core/HardwareIoTest.cpp`
- `tests/src/core/HardwareIoTestParts2.h`
- `docs/qwen-fixes-2026-10/cluster-new-p10-488.md`

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `test-4-red-proof.log` EXIT=1
  (`Actual ...: 4`, `Expected (1): 1`) after `git apply -R logs/fix.patch` (EXIT=0) and a rebuild (EXIT=0);
  `test-5-green-proof.log` EXIT=0 (`PASS`) after `git apply logs/fix.patch` (EXIT=0) and a rebuild (EXIT=0). The first
  RED run of the same case, `test-1-red.log` EXIT=8, failed the same assertion and then crashed in `validSide`/`validBus`
  because the unfixed `validBus` indexed `taken[INT_MAX]`.
- **The test is deterministic.** No wall-clock timing, sleeps or races: it injects constant JSON (`INT_MAX`, -4, 0, 3, 4
  channels) through `ConfigManager::setValue` and reads it back through `audioio::setupFor`/`parseDestination`/
  `writeSetup`; the only seam is the in-memory config value, as the existing `aMalformedSetupStoreIsNeverReplaced` case
  also uses. It restores the stored text and the entry it captured.
- **The fix is at the cause and complete.** `insideChannels` is the one checked rule, applied at all three places that
  evaluated `bus.start + bus.width` for a stored or supplied bus (`fill` `:108`, `validBus` `:152`, `parseSide` `:302`);
  the two remaining sums are bounded by construction (`sideJson` `:290` and `parseDestination` `:338`, listed in the
  sibling table above), as is `HardwareOutputBus::add` (`:63`). The header contract is unchanged.
- **No collateral damage.** For any bus `writeSetup` could ever have stored (width 1 or 2, `start >= 0`) the predicate is
  exactly the old keep condition `start + width <= channels`, so a valid store loads exactly as before (including the
  128-channel edge: `start` 126/127 still fit) and old projects and saved data are unaffected; only fields no valid write
  can produce (negative start, width below 1, a sum past the channels) are dropped now. The default-pair fallback and
  every error message are unchanged, and no existing test, gate or limit was touched. `tests/fork-sources.txt` needed no
  entry because no file was added.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed: the verdict is FIXED, and the pre-fix runs (`test-1-red.log`,
  `test-4-red-proof.log`) show the defect present on this branch.

## Other findings

- `ConfigManager::setValue` in the tests is in-memory only; `aCorruptStoredBusNeverBecomesADestination` calls
  `audioio::restoreEntry` after the `writeSetup` probe so that a pre-fix run cannot leave a corrupt entry on disk.
- `sideFromStorage` (`src/core/AudioIoSetup.cpp:128-140`) also reads an unbounded `names` array from the store; its size
  is not limited to the side's channels. `sideJson` prints at most `min(names.size(), channels)` (`:280`), so this is not
  a defect today, but a store with a very large `names` array is accepted as-is. Not changed here: outside this bug.
