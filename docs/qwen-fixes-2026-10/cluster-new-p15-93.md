FIXED

# Cluster new-p15-93 - `AudioRing::fill()` could report more frames than the ring holds

Worktree `kads-new-p15-93`, branch `bugs/qwen-new-p15-93`, base `8e48d6bd3` (the branch's merge base with the
train). The finding's `src/core/LinkAudioCodec.cpp:149` has moved: `AudioRing::fill()` was at
`src/core/LinkAudioCodec.cpp:195-201` at the base. Realtime, undo and the control-command surface are not touched:
the finding is in a lock-free ring, not in a command, and no control command was added.

## The finding is REAL

At the base (`git show 8e48d6bd3:src/core/LinkAudioCodec.cpp:195-201`):

```cpp
std::size_t AudioRing::fill() const
{
	// Load the tail first: head only grows, so head - tail can never read negative.
	const std::size_t tail = m_tail.load(std::memory_order_acquire);
	const std::size_t head = m_head.load(std::memory_order_acquire);   // :199
	return head - tail;                                                // :200
}
```

The two loads are not a transaction. `m_tail` is advanced only by the consumer (`read`, `skip`) and `m_head`
only by the producer (`write`, `writeSilence`), and the producer may not pass `tail + m_capacity`. Take a ring of
8 that is full: `tail = 0`, `head = 8`. The consumer reads its 8 frames (`tail -> 8`) and the producer writes 8
more (`head -> 16`) between the two loads; `fill()` then returns `16 - 0 = 16` for a ring that can hold 8. The
contract it breaks is the header's own: `include/LinkAudioStream.h:124` - *"Frames readable now (either side may
ask)"* - for a ring whose occupancy is bounded by `capacity()` (`:123`).

The consequence is not only a bad report. The audio thread's jitter-buffer control reads it at
`src/core/LinkAudioStream.cpp:247` (inside `receivePeriod`, reached from `process()` at `:169-170`) and trims when
`fill > target * 2 + period` (`:249-251`), then drops
`fill - target` frames through `skip()`; an inflated snapshot can therefore drop more queued audio than the trim
intended. The latency report takes it again at `src/core/LinkAudioStream.cpp:266`.

## The fix (one line at the cause)

`src/core/LinkAudioCodec.cpp:216-220` - the tail is still loaded first (so the subtraction cannot be negative),
and the snapshot is bounded by what the ring can hold at any one instant:

```cpp
	const std::size_t head = m_head.load(std::memory_order_acquire);
	// The two loads are not a transaction: the consumer may advance the tail and the producer the head
	// between them, so their difference can be larger than the ring can hold at any one instant. Report at
	// most the capacity - the tail is loaded first, so the difference cannot be negative.
	return std::min(head - tail, m_capacity);
```

`include/LinkAudioStream.h:124-126` documents the bound on the declaration. `.h` and `.cpp` changed together,
`std::min`/`<algorithm>` were already included, and the seam added by the previous commit is `#ifdef LMMS_TESTING`
only, so the shipping build of `fill()` is exactly the two loads and the clamp.

Siblings stay as they were, because each of them loads its own index first and the other side's second, so its
difference is never an over-reported occupancy and never negative: `write`/`writeSilence`
(`src/core/LinkAudioCodec.cpp:223-251`) compute `m_capacity - (head - tail)` from the producer's own `head` and a
later `tail` (free space at the store is at least what was computed), `read`/`skip`
(`src/core/LinkAudioCodec.cpp:253-275`) take the later `head` with their own `tail` and clamp through
`std::min(frames, head - tail)`. Every caller of `fill()` is a size handed to `read()`/`skip()`, which clamp to the
true occupancy, so the flush idioms (`src/core/LinkAudioStream.cpp:217`, `:229`, `:240`, `:291`, `:310`,
`:458`) and the TX loop (`src/core/LinkAudioSocket.cpp:213-215`) behave exactly as before wherever the old value
was valid.

## Regression test

`tests/src/core/LinkAudioCodecTest.cpp:114-140`, slot
`fillIsBoundedWhenBothSidesAdvanceBetweenTheCounterLoads`, plus the static probe `advanceBothCounters` (`:143-150`)
and the RAII installer `FillProbeScope` (`:47-54`). The ring's own test file already existed and is registered, so
no new file and no `tests/fork-sources.txt` edit (`src/core/LinkAudioCodec.cpp:2163`,
`include/LinkAudioStream.h:1258`, `tests/src/core/LinkAudioCodecTest.cpp:2954` are already listed).

The test seam (`include/LinkAudioStream.h:136-142`, `src/core/LinkAudioCodec.cpp:106-110`, `:201-206`) is the
window itself: a probe pointer that `fill()` calls between its two loads. The probe threads no needle - there is no
thread, no sleep and no clock. `advanceBothCounters` runs on the calling thread inside `fill()`: it reads the 8
frames the ring holds (`tail 0 -> 8`) and writes 8 more (`head 8 -> 16`), so the call under test sees exactly the
interleaving the finding describes. The seam is compiled only with `LMMS_TESTING` (the same shape as
`AutomatableModel::setValueBufferRampReadProbeForTest`, `include/AutomatableModel.h:192`), is null in the product,
and costs the render path one pointer test in a test build and nothing in a shipping one.

What it asserts: the control snapshot with nothing moving (`fill() == 8`), that the probe ran and moved both
counters (`s_readInWindow == 8`, `s_writtenInWindow == 8`), that the reported snapshot is `<= capacity()` and is
`8`, and that the stream's flush idiom still drops exactly the frames the ring holds
(`skip(fill()) == 8`, then `fill() == 0`).

### Test matrix (step 3, before editing)

| Path | Covered by |
| --- | --- |
| normal | `fillIsBoundedWhenBothSidesAdvanceBetweenTheCounterLoads` control `fill() == 8`; `ringKeepsOrderAcrossWrapAndRefusesOverflow` (`tests/src/core/LinkAudioStreamTestParts1.h:108-127`) |
| failure (the finding) | the probe window: pre-fix `16` from a ring of 8, post-fix `8` |
| exhaustion | the ring is full (8 of 8) when the window opens, and `write` refuses the 9th frame in the existing test |
| reconfiguration | `AudioRing` capacity is constructor-only, so there is no reconfiguration path; the stream's rate-change flush that uses `fill()` is `LinkAudioStreamTest` (family run below) |
| audio thread | `fill()` is called from `LinkAudioStream::receivePeriod` and `LinkAudioSocket::sendPending`; the fix adds a load and `std::min`, the seam adds one pointer test under `LMMS_TESTING` - no allocation, lock, wait, I/O or log |
| supported platforms | no platform API, no POSIX, no Qt in the changed code; `<algorithm>`/`<atomic>` already included; also compiled by the hosted Clang lane's `LinkAudioCodecClangParseCheck` (below) |

## Commands and exit codes

All commands run in `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-93`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-93.r1/logs`. `L` below is that log folder.

RED - with the seam in place and `fill()` unchanged (commit `fc14158594`):

```
cmake --build build --target zene LinkAudioCodecTest -j4 > $L/build-1.log 2>&1; echo EXIT=$?
  build-1.log: [100%] Built target LinkAudioCodecTest / EXIT=0                       EXIT=0
cd build/tests && ctest -R '^LinkAudioCodecTest$' --output-on-failure > $L/test-1.log 2>&1; echo EXIT=$?
  FAIL!  : LinkAudioCodecTest::fillIsBoundedWhenBothSidesAdvanceBetweenTheCounterLoads()
           'reported <= ring.capacity()' returned FALSE. (16 frames reported by a ring that holds 8)
           Loc: [../../tests/src/core/LinkAudioCodecTest.cpp(134)]                  EXIT=8
```

GREEN - with the clamp (`src/core/LinkAudioCodec.cpp:220`):

```
cmake --build build --target zene LinkAudioCodecTest -j4 > $L/build-2.log 2>&1; echo EXIT=$?   EXIT=0
cd build/tests && ctest -R '^LinkAudioCodecTest$' --output-on-failure > $L/test-2.log 2>&1; echo EXIT=$?
  test-2.log: 100% tests passed out of 1                                            EXIT=0
```

4b - the test catches the fix (product hunks only, `include/LinkAudioStream.h` + `src/core/LinkAudioCodec.cpp`):

```
git diff -- include/LinkAudioStream.h src/core/LinkAudioCodec.cpp > $L/fix.patch; echo DIFF_EXIT=$?   DIFF_EXIT=0
git apply -R $L/fix.patch; echo REVERSE_EXIT=$?                                                        REVERSE_EXIT=0
cmake --build build --target zene LinkAudioCodecTest -j4 > $L/build-3-reverted.log 2>&1; echo BUILD_EXIT=$?
  build-3-reverted.log: [100%] Built target LinkAudioCodecTest / BUILD_EXIT=0                          BUILD_EXIT=0
cd build/tests && ctest -R '^LinkAudioCodecTest$' --output-on-failure > $L/test-3-reverted.log 2>&1; echo TEST_EXIT=$?
  FAIL!  : ... 'reported <= ring.capacity()' returned FALSE. (16 frames reported by a ring that holds 8)
  test-3-reverted.log: 0% tests passed, 1 tests failed out of 1 / TEST_EXIT=8                          TEST_EXIT=8
git apply $L/fix.patch; echo APPLY_EXIT=$?                                                             APPLY_EXIT=0
cmake --build build --target zene LinkAudioCodecTest -j4 > $L/build-4-restored.log 2>&1; echo BUILD_EXIT=$?
  build-4-restored.log: [100%] Built target LinkAudioCodecTest / BUILD_EXIT=0                          BUILD_EXIT=0
cd build/tests && ctest -R '^LinkAudioCodecTest$' --output-on-failure > $L/test-4-restored.log 2>&1; echo TEST_EXIT=$?
  test-4-restored.log: 100% tests passed out of 1 / TEST_EXIT=0                                        TEST_EXIT=0
```

The reverted tree rebuilt cleanly (`BUILD_EXIT=0`), so the red is the assertion, not a stale binary or a compile
error. `$L/fix.patch` is the two product hunks quoted above and nothing else.

Family - the header is included by the stream and socket code, so `lmmsobjs` was rebuilt with every build above and
`LinkAudioStreamTest` was built for this run; then the whole `-R` family was run:

```
cmake --build build --target LinkAudioStreamTest -j4 > $L/build-5-stream-test.log 2>&1; echo BUILD_EXIT=$?
  build-5-stream-test.log: [100%] Built target LinkAudioStreamTest / BUILD_EXIT=0                     BUILD_EXIT=0
cd build/tests && ctest -R 'LinkAudio' --output-on-failure > $L/test-5-family.log 2>&1; echo FAMILY_EXIT=$?
  1/3 LinkAudioStreamTest Passed 7.74 sec
  2/3 LinkAudioCodecTest Passed 0.31 sec
  3/3 LinkAudioCodecClangParseCheck Passed 9.21 sec
  test-5-family.log: 100% tests passed out of 3 / FAMILY_EXIT=0                                      FAMILY_EXIT=0
```

Gates (step 5):

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-93 > $L/gates-1.log 2>&1; echo EXIT=$?
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology /
        doc-figures / complexity ("no new item in your files") / file-length ("no new item in your files")
  RESULT: PASS                                                                                        EXIT=0
```

Registration: no new file was added, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` are unchanged;
the three changed paths are already registered (line numbers above).

The same gates ran again on the committed tree, and the pre-submit check was run without a pipe:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-93 > $L/gates-2.log 2>&1; echo EXIT=$?
  gates-2.log: RESULT: PASS (the same eight rows)                                                 EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-93 new-p15-93 > $L/submit-1.log 2>&1; echo EXIT=$?
  submit-1.log: PASS commits on the branch / working tree clean / report / tests added or changed /
                gates (feature_check.py) - RESULT: PASS - submit                                     EXIT=0
```

## Self-check

Mechanical rows of `submit_check.py` after the commit: commits on the branch, clean tree, report verdict, tests
changed, gates - all covered by the commands above (`gates-1.log` after the commit is `gates-2.log`).

- **The regression test FAILS with the product change reverted and PASSES with it.** Proven twice: RED before the
  clamp existed (`test-1.log`, `EXIT=8`, "16 frames reported by a ring that holds 8") and the 4b reverse-apply cycle
  (`build-3-reverted.log BUILD_EXIT=0`, `test-3-reverted.log TEST_EXIT=8`; then `build-4-restored.log
  BUILD_EXIT=0`, `test-4-restored.log TEST_EXIT=0`).
- **The test is deterministic.** It starts no thread, sleeps nowhere and reads no clock. The seam is a function
  pointer called between `fill()`'s two loads (`src/core/LinkAudioCodec.cpp:212-215`); the probe
  (`advanceBothCounters`, `tests/src/core/LinkAudioCodecTest.cpp:145-151`) is called on the test's own thread and
  moves `tail 0 -> 8` and `head 8 -> 16` inside that one call, so the interleaving is scheduled by the call itself,
  not by a race. `s_readInWindow == 8` and `s_writtenInWindow == 8` assert that the window really was used.
- **The fix is at the cause and complete.** The cause is the un-bounded two-instant difference in `fill()`; it is
  bounded at `src/core/LinkAudioCodec.cpp:220` and the header now states the bound. Every caller was checked:
  `src/core/LinkAudioStream.cpp:217,229,240,247,262,266,291,310,458` and `src/core/LinkAudioSocket.cpp:213`; all of
  them hand the value to `read()`/`skip()`, which clamp to the true occupancy. Every sibling (`write`, `writeSilence`,
  `read`, `skip`) loads its own index before the other side's, so it needs no clamp; see the analysis above.
- **No collateral damage.** The ring is runtime-only: `AudioRing` is named only in `src/core/LinkAudioCodec.cpp`,
  `src/core/LinkAudioStream.cpp` (its two members, `:106-107`), `src/core/LinkAudioSocket.cpp:213`, the header and
  the tests, so no project file, save data or undo stack carries it and nothing that loads needs migrating. No new
  limit was added that another caller could legitimately exceed: the clamp only removes values above `capacity()`,
  which no caller could act on (`read()`/`skip()` already clamp), and exact values below the bound are returned
  unchanged (the control assertion `fill() == 8` and `LinkAudioStreamTest`'s exact ring checks pass).
- **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the verdict is FIXED.

## Other findings

- `src/core/LinkAudioStream.cpp:247-251`: an inflated `fill()` could have made the trim drop more frames than
  intended. The clamp removes the inflation; the trim's own arithmetic was left untouched (it is correct for any
  snapshot within `capacity()`), and no separate unit is filed because the sequence cannot arise without the
  over-report this unit fixes.
- The finding's line number (149) is stale; at the branch base the function was at
  `src/core/LinkAudioCodec.cpp:195-201`.
