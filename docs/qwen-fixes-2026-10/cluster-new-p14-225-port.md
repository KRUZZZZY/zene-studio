FIXED

# Cluster new-p14-225-port - Port: Realtime counters are not guaranteed lock-free

## Verdict

**REAL on this branch, and FIXED by porting the accepted fix.** This is a port of
commit `0e0787cf31` (`fix(plugin-hosts): Require lock-free audio-thread counters
(cluster new-p14-225)`, on branch `bugs/qwen-new-p14-225`), which is **not** an
ancestor of this branch's HEAD (`git merge-base --is-ancestor 0e0787cf31 HEAD`
returned false this session). The plugin hosts write both counter families from
the audio thread through `std::atomic<std::uint64_t>`, and nothing in either
header on this branch required those atomics to be lock-free. On a target that
implements a 64-bit atomic with an internal lock (32-bit ARMv6/armhf, i386
without `cmpxchg8b`), every request and every chunk would take that lock on the
audio thread, and a control-thread `read()` would block behind it. The fix is
the finding's own second option - **reject unsupported targets** - enforced
where the language guarantee is visible: a `static_assert` build guard in both
counter headers, the same shape the tree already uses for exactly this class of
defect (`src/core/RecorderTaps.cpp:50-53`, `src/core/AutomatableModel.cpp:51-54`).

Port note: on this branch `include/PluginHostChunking.h` also carries the
cluster new-p10-304-port nonpositive-frames contract comment (now at
`:107-110`, after the guard), which the original parent did not have; the
ported hunks do not touch it. The only wording change from the original is the
cluster suffix (`new-p14-225-port`).

## Evidence (pre-fix code on this branch)

| Claim | Where |
| --- | --- |
| The counters live on the audio path: `HostedPlugin::process()` increments them | `plugins/Vst3Effect/Vst3Host.cpp:619` (`recordRequest`), `:667` (`recordChunk`) |
| The same on the CLAP path | `plugins/ClapEffect/ClapHost.cpp:387` (`recordRequest`), `:440` (`recordChunk`) |
| The note route does the same | `plugins/ClapEffect/ClapHostNotes.cpp:165` (`recordPush`), `:98/:161` (`recordDrop`), `:362` (`recordDelivered`) |
| The members are 64-bit atomics, relaxed | `include/PluginHostChunking.h:119-125` (`m_requests`, `m_frames`, `m_chunks`, `m_multiChunkRequests`, `m_framesBeyondPreparedBlock`, `m_maxRequestedFrames`, `m_preparedBlock`); `include/PluginHostNotes.h:127-131` (`m_loads`, `m_pushed`, `m_dropped`, `m_delivered`, `m_played`) |
| The counters are updated with fetch_add / CAS on the audio thread | `src/core/PluginHostChunking.cpp:57-87`; `src/core/PluginHostNotes.cpp:64-78` |
| Nothing required lock-freedom pre-fix: no `is_always_lock_free` / `static_assert` in either header | pre-fix `include/PluginHostChunking.h`, `include/PluginHostNotes.h` (the RED run below is the proof: the guard test failed on the Chunking header) |
| The code *claimed* it was lock-free in prose only | `plugins/Vst3Effect/Vst3Host.cpp:615-617`, `plugins/ClapEffect/ClapHost.cpp:383-385` - "Relaxed atomics, no allocation, no lock" |

The claim is not reproducible as a *behaviour* on this machine: on x86-64
`std::atomic<std::uint64_t>::is_always_lock_free` is true, so the old counters
never lock here. That is asserted, not assumed, by the first test below. What
was missing, and what this branch now adds, is the guarantee that makes the
prose true on every target the product is built for. Supported targets are
64-bit only - `.github/workflows/build.yml:45` (ubuntu-22.04 x86-64), `:309`
(ubuntu-24.04-arm, aarch64), `:570-575` (x86_64 / arm64 matrix) - so refusing a
target whose atomics would lock rejects no build the CI matrix or the release
path makes.

## Fix

- `include/PluginHostChunking.h:40-59` - a documented `static_assert` pair: the
  chunking counters' `std::atomic<std::uint64_t>` (`:52`) and
  `std::atomic<std::int64_t>` (`:57`) must be `is_always_lock_free`; the message
  names the file and says what to do. `:96-102` the class comment now says the
  lock-freedom is a build requirement, not a target's habit.
- `include/PluginHostNotes.h:40-54` - the same guard for the sibling note
  counters (`:50`, identical design, identical audio-thread writes), and
  `:97-104` the matching class comment.

No other behaviour changes: a `static_assert` emits no code, the counters'
representation, memory orders, fields and replies are untouched, and no command
was added (the control surface is unchanged, so `ControlCommandsSnapshot` does
not move). Undo, save/load and project data are not involved.

## Test matrix

`tests/src/core/PluginHostChunkingLockFreeTest.cpp` (new, registered in
`tests/CMakeLists.txt:2646-2653` and `tests/all-sources.txt:3301`):

| Path | Test | Holds |
| --- | --- | --- |
| Supported platform | `theAudioCountersAreLockFreeOnThisBuild` (`:134`) | `std::atomic<std::uint64_t>`/`<int64_t>` are lock-free here, so an accepted target can never be one that locks |
| The gate (RED case) | `bothCounterHeadersCarryTheBuildGuard` (`:142`) | both headers carry the `static_assert(std::atomic<std::uint64_t>::is_always_lock_free` guard - fails without the fix |
| Normal | `requestAndChunkCountsAreExact` (`:152`) | one request / one chunk per period: requests, chunks, frames, max, prepared block |
| Chunked request | `aRequestBeyondThePreparedBlockIsCountedAsChunked` (`:170`) | 1000 frames against a 256-frame block: 4 chunks, 1 multi-chunk request, 744 frames beyond |
| Exhaustion | `maxRequestedFramesKeepsTheLargestRequest` (`:186`) | the max compare-exchange keeps the largest of 5 out-of-order requests; the two 4096-frame requests are the two multi-chunk ones |
| Reconfiguration | `preparedBlockFollowsReconfiguration` (`:201`) | 512 frames fits a 512 block, the same request exceeds the re-loaded 256 block - counted against the new block |
| Edge (never prepared) | `anUnpreparedRequestCountsNoMultiChunk` (`:219`) | `preparedBlock == 0` counts no chunked request and no frames beyond |
| Audio-thread constraint | `theAudioPathDoesNotTouchTheAllocator` (`:231`) | `recordRequest`/`recordChunk`/`read` allocate and free nothing (`AllocationProbe`) |
| Concurrency | `aConcurrentReaderSeesNoImpossibleCount` (`:243`) | one writer thread, reader snapshots: no snapshot exceeds what was written, and after `join()` the totals are exact - no sleep, no timer, no wall clock |

## Commands and exit codes

All from the worktree root unless marked `build/tests`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-225-port.r2/logs`.
`CCACHE_TEMPDIR=build/ccache-tmp` is set on every `cmake --build` because the
sandbox's fixed ccache temp dir is not writable (the same workaround the
original lane recorded). Every build/test command below was run unpiped with
its exit code echoed; `EXIT` is that code.

| # | Command | EXIT | Log | Result |
| --- | --- | --- | --- | --- |
| 1 | `CCACHE_TEMPDIR=build/ccache-tmp cmake --build build --target PluginHostChunkingLockFreeTest -j4` | 2 | `build-1-red.log` | `No rule to make target`: a new test target does not exist in an already-configured tree |
| 2 | `CCACHE_TEMPDIR=build/ccache-tmp cmake --build build --target cmake_check_build_system -j4` | 0 | `build-2-check.log` | build files regenerated; the new test target appears |
| 3 | `CCACHE_TEMPDIR=build/ccache-tmp cmake --build build --target PluginHostChunkingLockFreeTest -j4` | 0 | `build-3-red.log` | test built with the **unfixed** headers |
| 4 | `cd build/tests && ctest -R PluginHostChunkingLockFreeTest --output-on-failure` | **8** | `test-1-red.log` | **RED**: `FAIL! bothCounterHeadersCarryTheBuildGuard ... returned FALSE. (include/PluginHostChunking.h)`; 10 passed, 1 failed |
| 5 | fix: the two `static_assert` guards in `include/PluginHostChunking.h` and `include/PluginHostNotes.h` | - | `git diff -- include/` = `fix.patch` (83 lines) | |
| 6 | `CCACHE_TEMPDIR=build/ccache-tmp cmake --build build --target PluginHostChunkingLockFreeTest -j4` | 0 | `build-4-green.log` | rebuilt against the guarded headers |
| 7 | `cd build/tests && ctest -R PluginHostChunkingLockFreeTest --output-on-failure` | **0** | `test-2-green.log` | **GREEN**: 1/1 passed |
| 8 | `CCACHE_TEMPDIR=build/ccache-tmp cmake --build build --target PluginHostMetadataTest PluginHostChunkingTest -j4` | 0 | `build-5-family.log` | the other consumers of the two headers |
| 9 | `cd build/tests && ctest -R '^PluginHost' --output-on-failure` | 0 | `test-3-family.log` | family: `PluginHostMetadataTest`, `PluginHostChunkingTest`, `PluginHostChunkingLockFreeTest`, 3/3 passed |
| 10 | `CCACHE_TEMPDIR=build/ccache-tmp cmake --build build --target zene clapeffect vst3effect clapinstrument vst3instrument -j4` | 0 | `build-6-affected-targets.log` | every target that compiles the host sources with the guarded headers: `zene` relinked, `libclapeffect.so`, `libvst3effect.so`, `libclapinstrument.so`, `libvst3instrument.so` linked |

## 4b - the test fails without the product change

| # | Command | EXIT | Log | Result |
| --- | --- | --- | --- | --- |
| 1 | `git diff -- include/PluginHostChunking.h include/PluginHostNotes.h > logs/fix.patch` | 0 | `fix.patch` | product hunks only (83 lines; the test, `tests/CMakeLists.txt` and `tests/all-sources.txt` are not in it) |
| 2 | `git apply -R logs/fix.patch` | 0 | - | headers back to pre-fix; `git status` = only the test file, `tests/CMakeLists.txt`, `tests/all-sources.txt` |
| 3 | `CCACHE_TEMPDIR=build/ccache-tmp cmake --build build --target PluginHostChunkingLockFreeTest -j4` | 0 | `build-7-4b-reverted.log` | rebuilt against the reverted headers (no stale binary) |
| 4 | `cd build/tests && ctest -R PluginHostChunkingLockFreeTest --output-on-failure` | **8** | `test-4-4b-reverted.log` | **FAILS**: `bothCounterHeadersCarryTheBuildGuard`, 10 passed / 1 failed |
| 5 | `git apply logs/fix.patch` | 0 | - | restored |
| 6 | `CCACHE_TEMPDIR=build/ccache-tmp cmake --build build --target PluginHostChunkingLockFreeTest PluginHostMetadataTest PluginHostChunkingTest -j4` | 0 | `build-8-4b-restored.log` | rebuilt |
| 7 | `cd build/tests && ctest -R '^PluginHost' --output-on-failure` | **0** | `test-5-4b-restored.log` | **PASSES**: 3/3 |

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`:

| # | EXIT | Log | Result |
| --- | --- | --- | --- |
| 1 | 1 | `gates-1.log` | FAIL `fork-sources` / `all-sources-reproduce`: the manifest recipe derives its list from `git ls-files`, so the still-untracked new test file was listed but not derived. Fixed by staging the five changed paths explicitly (`git add include/PluginHostChunking.h include/PluginHostNotes.h tests/CMakeLists.txt tests/all-sources.txt tests/src/core/PluginHostChunkingLockFreeTest.cpp`, EXIT 0) - no manifest entry was removed or hand-edited beyond adding the test's own line |
| 2 | 0 | `gates-2.log` | full PASS table (quoted below) |
| 3 | 0 | `gates-3.log` | re-run after committing the fix + test + this report (`6 changed files`): same full PASS table, RESULT: PASS |

Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-225-port`
returned EXIT 0 (`submit-1.log`): PASS on commits, clean tree, report, tests
added/changed, test registration and gates; RESULT: PASS - submit, with the
five ASK items answered in the Self-check section below.

```
feature-check kads-new-p14-225-port (base 98c29e1e2, 5 changed files)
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

## Registration

- `tests/CMakeLists.txt:2646-2653`: `list(APPEND LMMS_TESTS src/core/PluginHostChunkingLockFreeTest.cpp)`,
  placed after `PluginHostChunkingTest` (the sibling counter test on this branch)
  and marked as a LAST-registered test for the mechanical negative control.
- `tests/all-sources.txt:3301`: the new test source, in sorted position (the
  whole-tree manifest is derived from `git ls-files`, so it is staged/committed
  in the same change as the file - see the Gates section).
- No `tests/upstream-modifications.txt` entry: both changed product files are
  fork-NEW and already registered in `tests/fork-sources.txt:1396`
  (`include/PluginHostChunking.h`) and `:1397` (`include/PluginHostNotes.h`);
  no inherited file changed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it (exit codes).** Reverted: `test-4-4b-reverted.log`, ctest EXIT **8**
  (`bothCounterHeadersCarryTheBuildGuard` returned FALSE on
  `include/PluginHostChunking.h`, 10 passed / 1 failed). Restored:
  `test-5-4b-restored.log`, ctest EXIT **0** (family 3/3). Before the fix
  existed at all: `test-1-red.log`, EXIT 8, same assertion. Commands for both
  directions are in the 4b table above, with the revert/apply exits (0/0) and
  the rebuild exits (0/0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The
  guard test (`bothCounterHeadersCarryTheBuildGuard`, `:142`) reads the two
  product headers through `QT_TESTCASE_SOURCEDIR` and asserts on their text -
  no clock, no thread. The counting tests inject frame counts directly through
  the counters' public API (`recordRequest(frames, preparedBlock)` values are
  literals in each case). The concurrency test (`:243`) uses one writer thread
  and a `std::atomic<bool>` completion flag with `join()`, and asserts only
  monotonicity during the run and exact totals after it - no sleep, no timer,
  no ordering assumption. The allocator test wraps the calls in the probe's
  own on/off window. Local TSan does not run on this box, so race-freedom is
  by design (single writer, relaxed atomics, exact totals after `join()`), as
  the brief states.
- **The fix is at the cause and complete: every caller and sibling checked.**
  Callers: `plugins/Vst3Effect/Vst3Host.cpp:619,667`,
  `plugins/ClapEffect/ClapHost.cpp:387,440` (both unchanged; they can now only
  be built where the guard passes),
  `src/core/ControlCommandsHostChunking.cpp` (reader, unchanged),
  `tests/src/plugins/{ClapHostTest,Vst3HostTest,Vst3ChunkProbeTest}.cpp` compile
  the same `.cpp`. Sibling: `PluginHostNoteCounters`
  (`include/PluginHostNotes.h:127-131`) has the same audio-thread 64-bit
  atomics, written from `plugins/ClapEffect/ClapHostNotes.cpp:98,161,165,362`,
  and got the same guard; its other consumer `PluginHostMetadataTest` rebuilt
  and passed (family run, `test-3-family.log`). The wider type the values flow
  into - `PluginHostChunkingStats`' plain `std::uint64_t` / `std::int64_t`
  fields (`include/PluginHostChunking.h:78-93`) - is a plain struct snapshot
  read, not an atomic. No command file was changed, so there is no sibling
  command to keep consistent and no reversibility class moves.
- **No collateral damage.** No data, project, save or wire format changes: a
  `static_assert` emits no code and the counters' fields, memory orders and
  JSON replies are unchanged, so old projects and saved data load and render
  exactly as before and nothing needs a save/load round-trip. The guard
  rejects a *target*, not a caller, so no legitimate caller is affected;
  every target the repo's CI matrix builds (64-bit x86-64/aarch64,
  `.github/workflows/build.yml:45,309,570-575`) passes it, and this build
  passes it (`build-6-affected-targets.log`, EXIT 0, including `zene`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence** - not claimed here: the verdict
  is FIXED, and the missing guard was observed directly on this branch by the
  RED run (`test-1-red.log`, EXIT 8: `include/PluginHostChunking.h` carried no
  `is_always_lock_free` assertion, and `include/PluginHostNotes.h` neither -
  the test checks both headers and fails on the first).

## Other findings

- `src/core/PluginHostChunking.cpp:49-51` and `src/core/PluginHostNotes.cpp:46-48`
  say "a function-local static" while the objects are namespace-scope statics
  in an anonymous namespace. The lifetime argument still holds (they are never
  destroyed), but the comment is wrong. Not changed here (carried over from
  the original finding).
- The same 64-bit-atomic assumption, without a lock-freedom gate, is used by
  other audio/capture paths (verified on this branch): `src/core/AudioInputPath.cpp:71-72`,
  `src/core/AudioResampler.cpp:45-46`, `src/core/AudioEngineWorkerThread.cpp:53`,
  `src/core/EnvelopeAndLfoParameters.cpp:50-51`,
  `src/core/ExportRenderSettings.cpp:51`. `src/core/AutomatableModel.cpp:51-54`
  already carries the guard for its own two. Outside this finding's files;
  listed for the next sweep.
