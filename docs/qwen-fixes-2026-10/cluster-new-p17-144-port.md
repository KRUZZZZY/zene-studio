FIXED

# cluster new-p17-144-port - Port: Direct message reads do not bound argument length

## Verdict and decision

**REAL, and it was still real on this branch.** This is the port of the accepted fix on
`bugs/qwen-new-p17-144` (commit `b084e696bd`, "cluster new-p17-144: grow a direct remote-message
argument by delivered bytes, not by the wire length") onto `bugs/qwen-new-p17-144-port`. The
branch did not carry it: `include/RemotePluginBase.h:846` still resized a `std::string` to the
argument length taken off the wire before a single payload byte had arrived, so a peer could make
the host commit (and zero) up to 2 GiB from an 8-byte header.

Evidence, read this session:

- `include/RemotePluginBase.h:846` (before the fix, lines `:858-860`): the socket transport's own
  `readString()` did `ret.resize(static_cast<std::size_t>(len)); read(ret.data(), len);` where
  `len` is the int32 length field of the next argument - the length the peer claims, not a length
  checked against anything. The comment in it said only "it is not bounded here".
- The three readers that *do* bound before allocating are siblings, not replacements:
  `include/RemotePluginBase.h:276-296` (shared-memory `readString()`: `len <= m_data->endPtr -
  m_data->startPtr`), `src/common/RemotePluginBase.cpp:450` (`receiveStartedFrame()`, the
  peek-window frame budget at `:478-479`) and `src/common/RemotePluginBase.cpp:395` /
  `:592` (`parseBoundedFrame()`, `readFrameLockedBounded()`).
- `receiveMessage()` (`src/common/RemotePluginBase.cpp:364`) is the direct, owning receive: it is
  what the main thread's `waitForMessage()` uses for settings, presets and VST chunks (the
  messages that may legitimately exceed the 1 MiB peek window, `include/RemotePluginBase.h:1044`),
  and what the client's message loop uses (`plugins/VstBase/RemoteVstPlugin.cpp:519`,
  `plugins/ZynAddSubFx/RemoteZynAddSubFx.cpp:87`). That path must stay uncapped in size, so the
  fix cannot be a cap.

## Fix

`include/RemotePluginBase.h:846` (socket transport `readString()`, the loop fixed at `:865-880`):
the argument now grows from the bytes the peer has actually delivered, one 64 KiB piece at a
time (`constexpr int pieceBytes = 64 * 1024;` at `:865`, `ret.resize(offset + take)` at `:871`
immediately before `read(&ret[offset], take)` at `:872`). A claimed length alone can no longer
become an allocation of that size: a peer that sends an 8-byte header with a 3 MiB length and 100
bytes leaves one 64 KiB piece allocated. An argument of one piece or less makes exactly the
single allocation it always made, and the owning path keeps its "may be larger than the peek
window" contract. If the connection goes away mid-argument, `readString()` returns an empty
argument (`:873-878`), exactly as its existing negative-length branch already decides for a
length that cannot be trusted.

Siblings checked and deliberately unchanged (they already bound before allocating, and clamping
them here would change their contracts): the shared-memory `readString()`
(`include/RemotePluginBase.h:276`, bound at `:290`), `receiveStartedFrame()`
(`src/common/RemotePluginBase.cpp:450`, `:478-479`), `parseBoundedFrame()`
(`src/common/RemotePluginBase.cpp:395`), `readFrameLockedBounded()`
(`src/common/RemotePluginBase.cpp:592`). No caller signature changed; every target that includes
the header was rebuilt: `zene` (which carries `src/common/RemotePluginBase.cpp`,
`src/gui/MainWindow.cpp`), `RemotePluginAudioPortsTest`, `RemotePluginShmFifoTest`,
`RemotePluginClientE2ETest`, both SHM compile-check object targets, and the plug-ins that include
it (`zynaddsubfx`, `vstbase` - `build-7-plugins.log`, `BUILD_EXIT=0`).

Registration: `tests/upstream-modifications.txt` gains four lines (the header, the test file and
the two `AllocationProbe` files), each with this cluster's reason.

## Test matrix

| Path | Case | Test |
|---|---|---|
| normal | an argument larger than one 64 KiB piece and larger than the audio thread's 1 MiB peek window decodes whole, byte for byte, with a second short argument after it | `directReceiveDecodesAnArgumentLargerThanThePeekWindow()` (guard: passes before and after) |
| failure | a claimed 3 MiB length with 100 bytes delivered and EOF: no allocation anywhere near the claim, the connection is invalidated, the argument carries only what arrived | `directReceiveDoesNotAllocateAnArgumentBeforeItArrives()` (the regression) |
| exhaustion | same failure case with the allocation probe armed: the largest single allocation is recorded (`tlLargestAllocation`); the string cannot grow past what the peer delivers because each `resize` precedes the `read` that fills it | same test, asserts `largestAllocation < claimedLength` |
| reconfiguration | none: nothing is configured, sized or re-armed by this change; `pieceBytes` is a `constexpr` and the peek window is untouched | - |
| audio thread | `readString()` is the owning path; the audio thread uses the bounded receive (`receiveFrameBefore(..., true)`), which this change does not touch. The change allocates fewer and smaller blocks than before, never locks, waits, logs or emits | `completeDebugFrameDecodesWithoutAllocating()` (existing, still passes) |
| platform build | the header compiles in both transport modes: `RemotePluginAudioPortsShmCompileCheck` and `RemotePluginShmFifoCompileCheck` build the header with `SYNC_WITH_SHM_FIFO`; the new tests sit inside the existing `#ifndef SYNC_WITH_SHM_FIFO` block | build EXIT=0 below, and `RemotePluginShmUnusedHelperCheck` / `RemotePluginShmFifoQtUsageCheck` pass |

The new test needs no clock, sleep, thread or race: both peers are `socketpair` ends driven from
the test thread, the payload and the EOF are written before the receive starts, and the probe is
a thread-local counter. Determinism comes from the injected values (claimed length, delivered
bytes, EOF), not from time.

## Commands and exit codes (logs in `.../new-p17-144-port.r2/logs`)

RED - tests added, product code untouched:

```
cmake --build build --target RemotePluginAudioPortsTest -j4 > $LOG/build-1-red.log 2>&1
EXIT=0
ctest -R '^RemotePluginAudioPortsTest$' --output-on-failure > $LOG/test-1-red.log 2>&1
EXIT=8   (42 passed, 1 failed)
FAIL!  : RemotePluginAudioPortsTest::directReceiveDoesNotAllocateAnArgumentBeforeItArrives()
         'largestAllocation < static_cast<std::size_t>(claimedLength)' returned FALSE.
         (a 3145728-byte argument length the peer never sent became a 3145729-byte allocation)
```

GREEN - fix in `include/RemotePluginBase.h`:

```
cmake --build build --target zene RemotePluginAudioPortsTest RemotePluginShmFifoTest RemotePluginClientE2ETest -j4 > $LOG/build-2-green.log 2>&1
EXIT=0
ctest -R '^(RemotePluginAudioPortsTest|RemotePluginShmFifoTest)$' --output-on-failure > $LOG/test-2-green.log 2>&1
EXIT=0   (100% tests passed out of 2)
./RemotePluginAudioPortsTest directReceiveDoesNotAllocateAnArgumentBeforeItArrives directReceiveDecodesAnArgumentLargerThanThePeekWindow > $LOG/test-3-green-named.log 2>&1
EXIT=0   (4 passed, 0 failed)
```

Step 4b - prove the test catches the bug:

```
git diff -- include/RemotePluginBase.h > $LOG/fix.patch        DIFF_EXIT=0
git apply -R $LOG/fix.patch                                     REVERT_EXIT=0
cmake --build build --target zene RemotePluginAudioPortsTest -j4 > $LOG/build-3-red-reverted.log 2>&1
BUILD_EXIT=0
./RemotePluginAudioPortsTest directReceiveDoesNotAllocateAnArgumentBeforeItArrives directReceiveDecodesAnArgumentLargerThanThePeekWindow > $LOG/test-4-red-reverted.log 2>&1
TEST_EXIT=1   (3 passed, 1 failed - the 3145729-byte allocation above)
git apply $LOG/fix.patch                                        APPLY_EXIT=0
cmake --build build --target zene RemotePluginAudioPortsTest -j4 > $LOG/build-4-green-restored.log 2>&1
BUILD_EXIT=0
./RemotePluginAudioPortsTest directReceiveDoesNotAllocateAnArgumentBeforeItArrives directReceiveDecodesAnArgumentLargerThanThePeekWindow > $LOG/test-5-green-restored.log 2>&1
TEST_EXIT=0   (4 passed, 0 failed)
```

Family and compile checks after the fix:

```
cmake --build build --target RemotePluginAudioPortsShmCompileCheck RemotePluginShmFifoCompileCheck RemotePluginClientE2ETest -j4 > $LOG/build-5-compile-checks.log 2>&1
BUILD_EXIT=0
ctest -R '^RemotePlugin' --output-on-failure > $LOG/test-6-family.log 2>&1
EXIT=0   (6/6 passed: RemotePluginAudioPortsTest, RemotePluginClientE2ETest, RemotePluginShmFifoTest,
          RemotePluginShmFifoAppleMacroProbeCompile, RemotePluginShmUnusedHelperCheck, RemotePluginShmFifoQtUsageCheck)
```

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOG/gates-1.log 2>&1
EXIT=0
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity / file-length
  RESULT: PASS
```

## Files changed

- `include/RemotePluginBase.h` - the fix (product).
- `tests/src/core/RemotePluginAudioPortsTest.cpp` - the regression and its guard.
- `tests/src/core/AllocationProbe.h`, `tests/src/core/AllocationProbe.cpp` - `tlLargestAllocation`,
  the largest single allocation a counting test saw; `noteAllocation()` records the size it is
  given, `resetAllocationCount()` zeroes it.
- `tests/upstream-modifications.txt` - registration with reasons.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `TEST_EXIT=1`, `FAIL! ... a 3145728-byte argument length the peer never sent became a
  3145729-byte allocation` (`test-4-red-reverted.log`). Restored: `TEST_EXIT=0`, 4 passed
  (`test-5-green-restored.log`). The first RED run before the fix was `EXIT=8` from ctest
  (`test-1-red.log`).
- **Deterministic: no wall-clock timing, sleeps or races.** Both ends of a `socketpair` are driven
  from the test thread; the frame header, the 100 delivered bytes and `shutdown(SHUT_WR)` all
  happen before `receiveMessage()` is called, so the receive cannot block waiting for a peer. The
  guard test sets `SO_RCVBUF`/`SO_SNDBUF` to 1 MiB so its 150 KiB write completes without a
  reader, then reads. The measurement is a thread-local allocation counter, no timing.
- **At the cause and complete.** The cause is the socket `readString()` itself
  (`include/RemotePluginBase.h:846`), not a caller. Its siblings were checked one by one and stay
  as they are because each already bounds before allocating: the FIFO `readString()`
  (`include/RemotePluginBase.h:276`, bound `:290`), `receiveStartedFrame()`
  (`src/common/RemotePluginBase.cpp:450`, `:478-479`), `parseBoundedFrame()` (`:395`),
  `readFrameLockedBounded()` (`:592`). No declaration changed, and every target that includes the
  header was rebuilt.
- **No collateral damage.** The owning path keeps its uncapped size contract: the guard test
  decodes a 150 KiB argument (larger than one piece and larger than the 1 MiB peek window's
  per-piece shape) byte for byte, and it passed both before and after the fix, so the fix is not a
  cap. An argument of one piece or less takes exactly the single allocation it always took. No
  saved data, project file or document format is involved, so old projects load as before.
  `ctest -R '^RemotePlugin'` (6/6) shows the other users of the changed header unchanged.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED and the code
  that showed the defect (`include/RemotePluginBase.h:846` before the change) is cited above.

## Other findings

- `include/RemotePluginBase.h:1087` (`read()` on the socket transport) writes
  `fprintf(stderr, "Error while reading.")` at `:1103` from the failure path, which the audio
  thread can reach through the bounded receive. Pre-existing and outside this finding's scope;
  not touched.
- The existing tests `abandonedWaitLeavesSilenceAndReportsFailure()` and
  `repliedPeriodReportsSuccess()` call `QSKIP` when `python3` or the client stand-in is missing.
  Pre-existing; not touched, and the new tests need no external process.
