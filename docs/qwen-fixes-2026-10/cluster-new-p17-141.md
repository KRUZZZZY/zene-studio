FIXED

# Cluster new-p17-141: tap-table atomics may lock on supported 32-bit targets

## Verdict: REAL (a missing build guard), fixed

The recorder tap table is `std::array<std::atomic<std::uint64_t>, MaxRoutes>` (`src/core/RecorderTaps.cpp:45`,
`:60-70`), with a `std::atomic<int>` tapped-route count (`:93-97`). The audio path reads both every period:
`channelAt()` (mixer workers, `:150-163`), `master()` (render thread, `:165-174`) and `audioTapped()`
(`:145-148`) call `activeTapOf()` (`:87-90`) and `tappedCount().load()`. On a target where
`std::atomic<std::uint64_t>` is not lock-free, those loads go to a libatomic helper that takes a lock,
which breaks the realtime rule.

`RecorderTaps.cpp` had no guard of its own. Today the hazard cannot reach a shipped binary only by accident:
`src/core/AutomatableModel.cpp:50` static-asserts `std::atomic<std::uint64_t>::is_always_lock_free` for its
own handoff, and that file is in the same core library. Nothing ties the tap table to that assert, so if
AutomatableModel's representation changed, the tap table would quietly lose the guarantee. The project's
existing fix for this class of bug is a local `static_assert` in the file that owns the atomics, plus a test
that proves the guard is there: Bug 16, `tests/src/plugins/VestigeMidiHandoffTest.cpp:125-149` with
`include/MidiHandoffQueue.h`. This fix follows that pattern.

The other option in the finding, a representation that is always lock-free, is not possible without a
behaviour change. The word packs a channel id (any `int`, because mixer channels are an unbounded vector)
with three bytes of point, side and source. A 32-bit word would have to cap the channel id. So the
requirement goes into the build instead. It costs nothing on the supported targets: x86-64, aarch64, i686
with cx8, ARMv7 with LDREXD and MSVC x86 all report 64-bit atomics as always lock-free, and the hosted
builds already pass the same assert at `AutomatableModel.cpp:50`.

## The fix

`src/core/RecorderTaps.cpp:47-53`: two `static_assert`s, one for `std::atomic<std::uint64_t>` (the table
`Entry`) and one for `std::atomic<int>` (`tappedCount()`), placed next to the `Entry` alias, with a comment
explaining why the word cannot be narrowed. There is no runtime change: no code on the audio thread changes,
nothing allocates, locks or logs, the saved data is unchanged, and no control command is added.

Siblings checked: these are the only atomics in `RecorderTaps.cpp` (`:45` Entry, `:95` count). Callers
`channelAt` / `master` / `audioTapped` / `beginPeriod` / `set` / `get` / `tapped` all go through the same
two types, so the guard covers them all.

## Regression test

`RecordToolsTest::theTapTableAtomicsAreAlwaysLockFree` (`tests/src/core/RecordToolsTestParts2.h`, declared in
`tests/src/core/RecordToolsTest.cpp`). It moves route 0 through four states (Input -> Master right ->
Channel 7 / point 2 / left -> Input) through `recordertaps::set/get/tapped`, checking that the one-word
table keeps every field. Then it checks that this build's atomics are lock-free and that `RecorderTaps.cpp`
contains both `static_assert`s. A runtime test cannot observe locking on x86-64, so the source check is the
part that fails without the fix, as in Bug 16's test. Everything in it is deterministic, with no timing.

## Commands and EXIT codes (logs in `~/.config/kads/zene/state/runs/new-p17-141.r1/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (fix reversed) | `cmake --build build --target zene RecordToolsTest -j4 > logs/03-build-red.log 2>&1` | 0 |
| RED ctest | `cd build/tests && ctest -R RecordToolsTest --output-on-failure > logs/04-test-red.log 2>&1` | 8 (new test FAIL: `static_assert(std::atomic<std::uint64_t>::is_always_lock_free` not found; plus the unrelated `theRemainingRecordTime`, see below) |
| GREEN build | `cmake --build build --target zene RecordToolsTest -j4 > logs/05-build-green.log 2>&1` | 0 |
| GREEN ctest | `cd build/tests && ctest -R RecordToolsTest --output-on-failure > logs/06-test-green.log 2>&1` | 8 (27 passed, 1 failed: only `theRemainingRecordTime`, environmental) |
| GREEN single | `./RecordToolsTest theTapTableAtomicsAreAlwaysLockFree > logs/07-test-green-single.log 2>&1` | 0 |
| 4b reverse | `git diff -- src/core/RecorderTaps.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene RecordToolsTest -j4 > logs/09-build-4b-red.log 2>&1` | 0 |
| 4b RED | `cd build/tests && ./RecordToolsTest theTapTableAtomicsAreAlwaysLockFree > logs/10-test-4b-red.log 2>&1` | 1 |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene RecordToolsTest -j4 > logs/11-build-4b-green.log 2>&1` | 0 |
| 4b GREEN | `cd build/tests && ./RecordToolsTest theTapTableAtomicsAreAlwaysLockFree > logs/12-test-4b-green.log 2>&1` | 0 |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/13-feature-check.log 2>&1` | 0 |

Gate table (`logs/13-feature-check.log`): fork-sources, all-sources-reproduce, no-upstream-regression,
check-namespace, no-tautology, doc-figures: PASS (exit 0). Complexity and file-length: PASS (no new item in
your files). RESULT: PASS.

Registration: `src/core/RecorderTaps.cpp` is already a fork file (`tests/fork-sources.txt:2201`), and no new
product file was added, so no list changes.

## Delegation

- DeepSeek (1 call): built `zene RecordToolsTest` and ran the first RED ctest. It reported EXIT 0 / EXIT 8 with
  the new test failing on the missing guard. Its sandbox could not write the log folder, so I re-ran every
  build and test myself for the logs above.
- Sonnet and Haiku: unavailable this session (plan limit). I did the diagnosis, test, fix and report myself.
  The change is two `static_assert`s and one test function.

## Other findings

- `RecordToolsTest::theRemainingRecordTime` fails on this machine with or without the fix, and also when run
  alone (`./RecordToolsTest theRemainingRecordTime > logs/08-remaining-isolated.log`, EXIT 1): "cannot
  measure the volume holding '/home/kruzzzzy/Documents/Zene Studio'". That directory does not exist here
  (`ls` EXIT 2). It is environmental and was not touched.
- `include/RecordRingBuffer.h:179-181` keeps three `std::atomic<std::uint64_t>` indices on the same audio path
  (tap `push()` -> `TrackRecorder::processInputInterleaved` -> ring write) with no local
  `is_always_lock_free` guard (also noted in `docs/MIDI-RETRO-CAPTURE.md:53`). The new assert in
  `RecorderTaps.cpp` and the one at `AutomatableModel.cpp:50` cover the same type transitively, but the header
  has no guard of its own. Out of scope here.

## Self-check

- **The test fails without the fix and passes with it.** Step 4b with `logs/fix.patch` (the
  `src/core/RecorderTaps.cpp` diff only): reverted, rebuilt (EXIT 0), then
  `./RecordToolsTest theTapTableAtomicsAreAlwaysLockFree` gave EXIT 1 (`logs/10-test-4b-red.log`: FAIL,
  `static_assert(std::atomic<std::uint64_t>::is_always_lock_free` not found). Re-applied, rebuilt (EXIT 0),
  same command, EXIT 0 (`logs/12-test-4b-green.log`: 3 passed, 0 failed).
- **The test is deterministic.** It uses no clock, sleep or thread. It calls the UI-thread API
  `recordertaps::set/get/tapped` on the pending table with fixed values (route 0; Master side 1; Channel id 7,
  point 2, side 0). It deliberately does not call `beginPeriod()`, so it cannot race the engine's render
  thread. It checks the compile-time constant `is_always_lock_free` and reads the source file at a path built
  from `__FILE__`. It restores route 0 to the input with a `qScopeGuard`.
- **The fix is at the cause and complete.** The cause is the atomic types the table and count are declared
  with. The asserts sit next to them (`src/core/RecorderTaps.cpp:45-53`) and cover both atomic types in the
  file (`Entry` `:45`, `tappedCount` `:95`). Every reader and writer (`set`, `get`, `tapped`, `beginPeriod`,
  `audioTapped` `:145`, `channelAt` `:150`, `master` `:165`) uses those two types. They are consistent with the
  project-wide assert at `src/core/AutomatableModel.cpp:50` and with the Bug 16 pattern
  (`include/MidiHandoffQueue.h`, checked by `VestigeMidiHandoffTest`). The ring buffer on the same path is
  listed under Other findings.
- **No collateral damage.** This is a compile-time check only: no runtime code, saved format, packing,
  command or undo path changed. The tap word and `pack()`/`unpack()` are unchanged, so routes and projects
  load exactly as before. The asserts cannot reject a build that currently compiles, because the same 64-bit
  assert already holds program-wide (`AutomatableModel.cpp:50`) and `std::atomic<int>` is lock-free on every
  target that has a lock-free 64-bit atomic. Gates pass (`logs/13-feature-check.log`, EXIT 0). In
  `RecordToolsTest`, 27 of 28 functions pass. The one failure, `theRemainingRecordTime`, also fails with the
  fix reverted and when run alone (missing `~/Documents/Zene Studio`; see Other findings).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The report explains above
  why the assert at `AutomatableModel.cpp:50` is a guard by accident, not one that belongs to this file.
