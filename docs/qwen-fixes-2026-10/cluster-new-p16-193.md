FIXED

# cluster new-p16-193: RingBuffer cursor and span arithmetic could wrap

## Verdict: REAL (and partly fixed by earlier rounds; this round finishes it)

Evidence on this branch before the change (`src/core/RingBuffer.cpp`, `include/RingBuffer.h`):

- `include/RingBuffer.h:239` `volatile unsigned int m_position;` while `m_size` is `size_t` and `f_cnt_t` is
  `std::uint64_t` (`include/LmmsTypes.h:43`). A ring above UINT_MAX frames cannot keep its cursor in 32 bits.
- `RingBuffer.cpp` (before) `write`/`writeAdding`/`writeAddingMultiplied`/`writeSwappedAddingMultiplied` computed
  `( m_position + offset ) % m_size` in `f_cnt_t`: an offset near `f_cnt_t` max wraps modulo 2^64 before the
  modulo by the size, so the write lands at the wrong frame.
- `pop()` and `advance()` used `( m_position + m_fpp ) % m_size`, and every read/write bound check was the
  summing form `pos + length <= m_size` / `m_position + m_fpp <= m_size`.
- The size-limit part (period addition, `SIZE_MAX / sizeof(SampleFrame)`) and the signed `positionAfterOffset`
  were already on the branch from earlier rounds (new-p9-389, new-p10-334-port).

## Fix

- New `include/RingBufferCursor.h`: pure functions `advanceCursor`, `rewindCursor`, `offsetCursor` (reduce the
  offset modulo size first, then add/subtract against the distance to the wrap point; full int64 range),
  `splitSpan` (subtraction-form wrap split) and `checkedBufferSize` (throws `std::length_error` if
  size + period overflows the frame-count type, if bytes exceed `SIZE_MAX`, or if the result is empty / smaller
  than one period).
- `RingBuffer.h`: `m_position` is `std::size_t` (invariant `m_position < m_size`).
- `RingBuffer.cpp`: `pop`, `advance`, `movePosition`, both `read` and every `write*` variant use those helpers;
  bound checks are `length <= m_size - pos`; the constructors, both `changeSize` overloads and
  `updateSamplerate` all go through `checkedBufferSize`, which runs before the old buffer is freed (a rejected
  resize keeps the old data). No allocation, lock or logging was added on any per-period path.
- Registered: `tests/fork-sources.txt`, `tests/all-sources.txt` (new header + test), `tests/upstream-modifications.txt`
  (RingBuffer.h/.cpp reasons), `tests/CMakeLists.txt` (test registration).

## Regression test

`tests/src/core/RingBufferCursorTest.cpp` (ctest `RingBufferCursorTest`). Pure-helper slots use synthetic capacities
above UINT_MAX (6'000'000'007) and near SIZE_MAX without allocating them. The two slots that fail without the fix go
through the existing public API only (`RingBuffer::write` / `writeAdding` with offset `f_cnt_t` max on a 1'000'003
frame ring, read back with `read`), so they build and fail on behaviour with the product change reversed.
Also guarded: `pop()` across the wrap point, rejected `changeSize` keeping old data.

## Commands (logs in the run log folder)

| step | command | EXIT |
|---|---|---|
| RED build (before fix) | `cmake --build build --target RingBufferCursorTest -- -j4` (build-red-2.log) | 0 |
| RED run (before fix) | `cd build/tests && ctest -R RingBufferCursorTest --output-on-failure` (test-red-2.log) | 8 (2 FAIL!: writeWithOffsetNearFrameCountMaxLandsModuloSize, writeAddingWithHugeOffsetLandsModuloSize) |
| fix patch | `git diff -- include/RingBuffer.h src/core/RingBuffer.cpp > fix.patch` | 0 |
| 4b revert | `git apply -R fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target RingBufferCursorTest PluginPortsMigrationTest -- -j4` (build-4b-red.log) | 0 |
| 4b run reverted | `ctest -R RingBufferCursorTest --output-on-failure` (test-4b-red.log) | 8 (same two slots FAIL!) |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target RingBufferCursorTest -- -j4` (build-4b-green.log) | 0 |
| 4b run fixed | `ctest -R RingBufferCursorTest --output-on-failure` (test-4b-green.log) | 0 (1/1 passed) |
| family | `ctest -R "RingBufferCursorTest\|RecordRingBufferTest\|MultitapEchoBoundsTest\|PluginPortsMigrationTest"` (test-green-1.log) | 8: three pass, PluginPortsMigrationTest has 4 failures, see below |

Header changed, so RingBuffer.h dependents were rebuilt: RecordRingBufferTest, MultitapEchoBoundsTest,
PluginPortsMigrationTest (build-green-1.log, EXIT=0).

PluginPortsMigrationTest (4 failures: malletsVoiceLimitIsEnforcedPerInstrument, malletsVoiceLimitSurvivesDeviceChange,
nonRealtimeLadspaEffectsAreInvalid, slice8PluginsAreLiveAndExact) fails identically with the fix reverted
(test-4b-red-ppm.log, EXIT=8): it is environmental (STK raw-wave files and an SWH LADSPA fixture missing in this
build tree), not caused by this change.

Gates: see the Self-check section.

## Self-check

- Fails without the fix, passes with it: step 4b above. With `include/RingBuffer.h` and `src/core/RingBuffer.cpp`
  reverted, `ctest -R RingBufferCursorTest` EXIT=8 (writeWithOffsetNearFrameCountMaxLandsModuloSize and
  writeAddingWithHugeOffsetLandsModuloSize FAIL!); with the fix re-applied EXIT=0. The test builds in both states
  (it uses only the public RingBuffer API plus the separate pure header `RingBufferCursor.h`, which is not part of the
  reverted diff). The pure-helper slots check the new header directly and pass in both states by design.
- Deterministic: no clock, sleep, thread or randomness. Inputs are fixed constants (ring of 1'000'003 frames, offsets
  `f_cnt_t` max and max-1, synthetic capacities 6'000'000'007 and `SIZE_MAX - 10`); expected values are portable precomputed
  constants (no 128-bit types, so MSVC builds it). Nothing above UINT_MAX is allocated.
- Cause and completeness: the cause is the 32-bit cursor plus summed offset/length arithmetic. Every sibling in
  RingBuffer.cpp was converted: `advance`, `pop`, `movePosition`, both `read` forms, `write`, `writeAdding`,
  `writeAddingMultiplied`, `writeSwappedAddingMultiplied` (the millisecond/float overloads delegate to the frame
  forms), the two constructors, both `changeSize` overloads and `updateSamplerate` (all via `checkedBufferSize`,
  before any buffer is freed). Other RingBuffer users (MultitapEcho, PluginPortsMigration, RecordRingBuffer tests)
  were rebuilt against the changed header; RecordRingBufferTest and MultitapEchoBoundsTest passed
  (test-green-1.log).
- No collateral damage: the public API and signatures are unchanged; no saved-data format is involved. The only new
  rejection is an empty ring or one smaller than a period, which `size + fpp` cannot produce for a real engine
  (fpp > 0), so no legitimate caller is rejected; the other limits (period overflow, SIZE_MAX / sizeof(SampleFrame))
  already existed. Audio thread: nothing allocates, locks, waits or logs; the new helpers are inline integer
  arithmetic.
- Verdict is FIXED, not ALREADY-FIXED / FALSE-POSITIVE.
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS (gates-2.log; the first run, gates-1.log, failed
  fork-sources/all-sources-reproduce only because the new files were still untracked). Completion check
  `submit_check.py` EXIT=0, RESULT: PASS (submit-1.log).

## Round 2 (MSVC portability)

The test used `__int128` for reference values, which MSVC does not support. All five uses are replaced by constants
precomputed independently (350689, 324665, 675351, 350686, 350685 for a ring of 1'000'003 frames); every assertion is
kept unchanged in meaning. Re-run (logs in `new-p16-193.r2/logs`):

| step | command | EXIT |
|---|---|---|
| build | `cmake --build build --target RingBufferCursorTest RecordRingBufferTest MultitapEchoBoundsTest -- -j4` (build-green-1.log) | 0 |
| family | `ctest -R "RingBufferCursorTest\|RecordRingBufferTest\|MultitapEchoBoundsTest"` (test-green-1.log) | 0, 3/3 passed |
| revert product | `git apply -R fix.patch` (fix.patch = `git diff 8e48d6bd35 HEAD -- include/RingBuffer.h src/core/RingBuffer.cpp`, since the fix is already committed) | 0 |
| rebuild + run reverted | `cmake --build build --target RingBufferCursorTest` / `ctest -R RingBufferCursorTest` (build-red-1.log, test-red-1.log) | 0 / 8 (the same two slots FAIL!) |
| re-apply | `git apply fix.patch` | 0 |
| rebuild + run fixed | build-green-2.log / test-green-2.log | 0 / 0 |

## Other findings

- `RingBuffer::read/write*` still rely on the documented contract `length <= size` (header comments); a larger
  length would overrun. Not changed here (behaviour outside this bug).
- PluginPortsMigrationTest fails in this build tree for the environment reasons above.

Delegation: Haiku ran the RED build/test, the family build/test and the step 4b revert/rebuild/rerun sequence; I
wrote the fix, the test and the registrations and reviewed the diffs.
