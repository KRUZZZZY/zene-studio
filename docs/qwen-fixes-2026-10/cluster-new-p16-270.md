FIXED

# Cluster new-p16-270: a zero-byte successful sync write can loop forever

## Verdict in one paragraph

REAL, and now fixed. In the vendored asio 1.38.2 under `src/3rdparty/ableton-link`, the composed
synchronous write loops retried forever when the peer reported zero bytes with no error: they
consumed the reported count and re-entered the loop, and `transfer_all()` keeps requesting data.
The asynchronous twins of both loops already stop on that case. The two synchronous loops now stop
the same way and report the bytes written, which is what the asynchronous `write_op` /
`write_at_op` handler receives. A new deterministic regression test fails without the patch
(2 calls instead of 1, EXIT 8) and passes with it (EXIT 0). Both changed files are declared in
`tests/upstream-modifications.txt`; `MANIFEST.tsv` keeps the upstream blob shas (it records
upstream, as for the earlier vendored-asio patches).

## Evidence: the defect (before the fix)

- `src/3rdparty/ableton-link/asio/include/asio/impl/write.hpp:48-57` (pre-fix `detail::write`):
  `while (!tmp.empty())` -> `tmp.consume(s.write_some(tmp.prepare(max_size), ec));`. A `write_some`
  that returns `0` with `ec` clear consumes nothing, and `transfer_all()` answers the next
  `completion_condition(ec, total_consumed())` with a non-zero maximum, so the loop runs again.
- `src/3rdparty/ableton-link/asio/include/asio/impl/write_at.hpp:49-58` (pre-fix
  `detail::write_at_buffer_sequence`): the same shape with `d.write_some_at(...)`.
- The intended contract, same header: `asio/write.hpp:56-61` - "The call will block until one of the
  following conditions is true: All of the data in the supplied buffers has been written ... An
  error occurred." A peer that writes nothing and reports no error satisfies neither condition, so
  the call can never return.
- The reference handling, same library: the asynchronous twins break on it -
  `impl/write.hpp:376` and `impl/write_at.hpp:240`, both
  `if ((!ec && bytes_transferred == 0) || buffers_.empty())`. The finding's claim that only the
  synchronous loops lack the check is correct.

The finding's paths are historical: the files are `.hpp`, not `.h`, and the loops have moved to the
lines above. The finding also lists both write files; both are real.

## Evidence: the fix

Both loops now read (here `write.hpp:48-63`; `write_at.hpp:49-65` is identical with
`write_some_at`):

```
    while (!tmp.empty())
    {
      if (std::size_t max_size = detail::adapt_completion_condition_result(
            completion_condition(ec, tmp.total_consumed())))
      {
        std::size_t bytes_transferred = s.write_some(tmp.prepare(max_size), ec);
        // Zene patch (new-p16-270): ...
        if (!ec && bytes_transferred == 0)
          break;
        tmp.consume(bytes_transferred);
      }
      else
        break;
    }
```

The choice of "stop and report the bytes written" rather than inventing an error code is the
asynchronous contract in this same library: a zero-byte completion ends the composed operation and
the handler sees the bytes transferred so far. No error code exists for "the peer wrote nothing",
and `would_block` would invite callers to retry the same spin. A caller that made progress is
unaffected (proved by the partial-write slots). Diff: `logs/fix.patch` (42 lines, 2 files,
17 insertions, 3 deletions).

Declared in `tests/upstream-modifications.txt` (rows 1916 and 1917, one per file): the files now
differ from their `MANIFEST.tsv` pin by this guard only. `MANIFEST.tsv` itself is unchanged, as for
new-p15-163 (it records the upstream blobs).

## Evidence: the regression test

`tests/src/core/AbletonLinkZeroProgressWriteTest.cpp` (new, 336 lines, seven small QTest slots, no
test above CCN 10). Registered in `tests/CMakeLists.txt` inside `IF(LMMS_HAVE_ABLETON_LINK)` with
`target_link_libraries(... PRIVATE ableton_link)` (same include directories and `ASIO_STANDALONE`
definitions as `AbletonLinkWorkDispatcherTest`), and in `tests/fork-sources.txt` and
`tests/all-sources.txt`.

The peers are scripted, not timed: the stalling peer reports zero bytes with no error for one call
and an error on the next, so a loop that ignores the zero progress ends one call later than it
should and the assertion is on the call count. No clock, sleep, thread or wall-clock timeout.

| Path | Slot | What it pins |
| --- | --- | --- |
| normal write | `aPartialWriteStillCompletes` | a peer that takes one byte per call still receives all 4 bytes in 4 calls, `ec` clear |
| zero progress, no error | `aStalledWriteStopsAfterOneCall` | exactly 1 call, 0 bytes returned, `ec` clear (RED: 2 calls) |
| peer error | `aFailedWriteIsReportedOnce` | 1 call, the peer's error is returned |
| completion condition | `aCompletionConditionStillEndsTheWrite` | `transfer_exactly(2)` stops the write at 2 bytes, 2 calls |
| normal `write_at` | `aPartialWriteAtStillCompletes` | 4 bytes at offsets 100, 101, 102, 103; 4 calls |
| zero progress `write_at` | `aStalledWriteAtStopsAfterOneCall` | exactly 1 call, offset stays 100, 0 bytes, `ec` clear (RED: 2 calls) |
| peer error `write_at` | `aFailedWriteAtIsReportedOnce` | 1 call, the peer's error is returned |

Test matrix covered: normal path, partial progress, zero progress (the defect), failure, exhaustion
(completion condition), and the random-access twin of each. Reconfiguration, audio-thread and
undo paths do not exist for this code: it is a library loop with no state, no allocation, no lock
and no logging, and no render path calls it (see "Callers and impact"). Supported platforms: the
change is header-only C++20 templates with no platform API; the test uses only asio buffer/error
types and QtTest, so it builds on the Qt 5 / MSVC / macOS jobs unchanged.

## Evidence: RED and GREEN (exact commands and EXIT codes)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-270.r1/logs`. Builds ran with
`-j4` and `CCACHE_DISABLE=1` so the header change cannot come from a cache entry.

| Step | Command (from the worktree unless stated) | EXIT | Log |
| --- | --- | --- | --- |
| build, fix absent | `CCACHE_DISABLE=1 cmake --build build --target AbletonLinkZeroProgressWriteTest -j4` | 0 | `build-4-red.log` |
| **RED run** | `cd build/tests && ctest -R '^AbletonLinkZeroProgressWriteTest$' --output-on-failure` | **8** | `test-1-red.log` |
| patch saved | `git diff -- src/3rdparty/ableton-link/asio/include/asio/impl/write.hpp src/3rdparty/ableton-link/asio/include/asio/impl/write_at.hpp > logs/fix.patch` | 0 | `fix.patch` |
| build, fix applied | `CCACHE_DISABLE=1 cmake --build build --target AbletonLinkZeroProgressWriteTest -j4` | 0 | `build-5-green.log` |
| **GREEN run** | same ctest command | **0** | `test-2-green.log` |
| includers rebuilt | `cmake --build build --target zene_ableton_link zene AbletonLinkSessionTest AbletonLinkInteropTest AbletonLinkWorkDispatcherTest AbletonLinkContextStopTest AbletonLinkEsp32RunnerTest AbletonLinkWindowsInterfaceScanTest -j4` | 0 | `build-6-includers.log` |
| family peer built | `cmake --build build --target AbletonLinkAllocatorTest -j4` | 0 | `build-7-allocator.log` |
| 4b reverse | `git apply -R logs/fix.patch` | 0 | - |
| 4b rebuild reverted | `CCACHE_DISABLE=1 cmake --build build --target AbletonLinkZeroProgressWriteTest -j4` | 0 | `build-8-reverted.log` |
| **4b RED run** | `cd build/tests && ctest -R AbletonLink --output-on-failure` | **8** | `test-4-family-reverted.log` |
| 4b restore | `git apply logs/fix.patch` | 0 | - |
| 4b rebuild restored | `CCACHE_DISABLE=1 cmake --build build --target AbletonLinkZeroProgressWriteTest zene_ableton_link zene -j4` | 0 | `build-9-restored.log` |
| family, fixed tree | `cd build/tests && ctest -R AbletonLink --output-on-failure` | **8** | `test-5-family-green.log` |
| regression, fixed tree | `cd build/tests && ctest -R '^AbletonLinkZeroProgressWriteTest$' --output-on-failure` | **0** | `test-6-green-restored.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1.log` |

RED text (`test-1-red.log`): `aStalledWriteStopsAfterOneCall` and `aStalledWriteAtStopsAfterOneCall`
fail with `Actual (stream.calls()): 2 / Expected (1): 1` and `Actual (device.calls()): 2`; the other
five checks pass. `Totals: 7 passed, 2 failed`. The 4b RED run (`test-4-family-reverted.log`) fails
the same two slots with the product patch reversed.

Family, fixed tree (`test-5-family-green.log`): `88% tests passed, 1 tests failed out of 8` -
`AbletonLinkZeroProgressWriteTest` Passed; `AbletonLinkSessionTest` **SEGFAULT, pre-existing and
unrelated**: the same segfault (`numPeers()` on a null object after its multicast case skipped
`this host did not deliver a multicast datagram`) occurs with the product patch reversed in
`test-4-family-reverted.log`, and it is the failure recorded for that test by cluster new-p9-512.
The other six AbletonLink tests pass. `AbletonLinkAllocatorTest` was `Not Run` in the first family
run only because its binary had not been built; it was built (`build-7-allocator.log`) and passes.

Gate table (`gates-1.log`, EXIT 0):

```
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

Note on registering the new target in this lane: `cmake -S . -B build` is refused here
(`configure-1.log`, EXIT 97, "configuring is the parent's job"), so the test was added to
`tests/CMakeLists.txt` and the tree regenerated it when an existing target's make run checked the
build system (`build-2-trigger.log`, EXIT 0); `build/tests/CMakeFiles/AbletonLinkZeroProgressWriteTest.dir`
and CTest test #742 exist after that.

## Callers, siblings and impact

- **Both synchronous composed writes in this asio copy are fixed:** `impl/write.hpp` and
  `impl/write_at.hpp`. They are the only two loops that call `write_some` / `write_some_at` in a
  `while (!tmp.empty())` in the vendored asio.
- **Asynchronous twins unchanged**, they already guarded: `impl/write.hpp:376`,
  `impl/write_at.hpp:240`. My condition is the same condition, so the two paths now agree.
- **Callers of `detail::write` / `detail::write_at_buffer_sequence`:** only the `asio::write` /
  `asio::write_at` overloads in the same two headers (the `ec` and throwing forms). Their code is
  unchanged; they now return a short count instead of spinning.
- **Includers rebuilt:** `zene_ableton_link` (the one TU that includes Link, via
  `ableton/platforms/asio/AsioWrapper.hpp` -> `<asio.hpp>` -> `asio/write.hpp`), `zene`, and the
  six AbletonLink tests plus the new one (`build-6-includers.log`, EXIT 0).
- **Impact:** within Zene's product paths Link's asio platform uses `send_to` and
  `async_receive_from` (`ableton/platforms/asio/Socket.hpp`), so no current caller reaches the
  composed synchronous write; the defect is in the library contract this tree ships, and the fix
  removes the hang for any caller that meets a zero-progress peer. Said plainly: real defect,
  latent in the current call graph.
- **No collateral behaviour change:** a peer that makes progress still completes (test), a
  completion condition still ends the write (test), an error is still returned (test), no data
  format, command, model, undo or GUI code changed.

## Realtime, undo and commands

Nothing runs on the audio thread: no render, process or play path calls `asio::write`, and the
change adds one comparison and a `break` to a header loop, with no allocation, free, lock, wait,
log or Qt call. No GUI file changed, so no screenshot is required. No control command was added or
changed, so the `ControlCommandsSnapshot` canary is untouched.

## Registration

- `tests/src/core/AbletonLinkZeroProgressWriteTest.cpp` - new test file, in
  `tests/fork-sources.txt` and `tests/all-sources.txt`.
- `tests/upstream-modifications.txt` - the two changed vendored asio headers, each with the reason
  and the patch id.
- `src/3rdparty/ableton-link/MANIFEST.tsv` - unchanged on purpose: it records each file's upstream
  blob, which is still what the two files came from.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git apply -R logs/fix.patch` (EXIT 0), rebuild (`build-8-reverted.log`, EXIT 0), `ctest -R
   AbletonLink` EXIT **8** with `AbletonLinkZeroProgressWriteTest` FAILED at `stream.calls(): 2` and
   `device.calls(): 2` (`test-4-family-reverted.log`). Restored: `git apply logs/fix.patch` (EXIT
   0), rebuild (`build-9-restored.log`, EXIT 0), `ctest -R '^AbletonLinkZeroProgressWriteTest$'`
   EXIT **0** (`test-6-green-restored.log`). The first RED, before the fix existed, is
   `test-1-red.log` EXIT 8.
2. **Determinism.** The test's seam is the scripted peer: it counts its own calls and reports an
   error after the configured number of zero-byte calls, so nothing depends on time. There is no
   sleep, thread, timer or wall-clock assertion. The assertions are on the call count, the returned
   byte count, the offsets and the error code. (An earlier compile of the test failed on a type
   error in an assertion, `build-3-red.log` EXIT 2; it was corrected before the RED run above.)
3. **Fix at the cause and complete.** Both synchronous loops, with the same condition the
   asynchronous twins use; the async twins were already correct and are unchanged; the only
   callers of the two detail loops are the overloads in the same headers and they are unchanged.
   The synchronous **read** loops (`impl/read.hpp:48-57`, `impl/read_at.hpp:50-61`) have the same
   retry shape but are a different operation with different semantics (zero bytes and no error
   means end of stream for reads) and are outside this finding: listed under Other findings.
4. **No collateral damage.** Progress-making writes complete unchanged (two slots), the completion
   condition still ends the write (one slot), the error path still returns the peer's error (two
   slots). No saved data, project format, command, limit or check changed, so old projects load and
   render exactly as before; nothing was added that could reject a caller.
5. **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed: the pre-fix loops are quoted above with their
   line numbers and the contract they break is quoted from `asio/write.hpp:56-61`.
6. **Audio thread.** No audio-path function changed; the new test drives `asio::write` /
   `asio::write_at` only, on the test thread, with no allocation inside the loops.
7. **Undo and commands.** One change, one behaviour; no control command, no undo step, no GUI
   entry point, no `ControlCommandsSnapshot` change.
8. **GUI check.** No file under `src/gui` changed, so no GUI harness, screenshot or recording
   applies.

## Other findings

- `src/3rdparty/ableton-link/asio/include/asio/impl/read.hpp:48-57` and `read_at.hpp:50-61`: the
  synchronous read loops keep retrying after a zero-byte, error-free read, the same shape as the
  write defect. Reads are a separate finding (zero bytes there is asio's end-of-stream signal), so
  they are not changed here.
- `plugins/CarlaBase/carla/source/modules/hylia/link/asio/impl/write.hpp` and `write_at.hpp`: a
  second pinned asio copy in the Carla plugin tree carries the same loops, and its
  `asio/ssl/detail/io.hpp:60,72` calls the synchronous `asio::write`. Separate vendored tree, out
  of this finding; a follow-up for the owner.
- `src/3rdparty/ableton-link/README.lmms:82-94` still says "Local modifications: four" and lists
  only the ESP32, asio Context and Windows interface deviations; the three allocator deviations
  from new-p15-163 are missing there too. Documentation drift only (no gate reads it), not touched
  here.
