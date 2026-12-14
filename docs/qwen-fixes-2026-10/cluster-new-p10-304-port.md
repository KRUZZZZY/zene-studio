FIXED

# cluster new-p10-304-port — Negative frame counts corrupt the chunking total

## Finding and decision

`PluginHostChunkingCounters::recordRequest(std::int64_t frames, std::int64_t preparedBlock)`
added a **signed** frame count to a **unsigned** total with a plain cast
(`src/core/PluginHostChunking.cpp:69` before the fix):
`m_frames.fetch_add(static_cast<std::uint64_t>(frames), ...)`. Nothing checked the sign,
so `recordRequest(-1, 512)` added `UINT64_MAX` to `frames` — the figure
`plugin.host_chunking` reports (`src/core/ControlCommandsHostChunking.cpp:53`, field
documented as "frames those calls asked for, in total",
`include/PluginHostChunking.h:58-59`).

**Verdict: REAL (latent), FIXED at the cast site.** This worktree is the port lane, and the
port dropped the guard: `git diff 4877530893 HEAD -- src/core/PluginHostChunking.cpp
include/PluginHostChunking.h` (a read-only history query; `4877530893` is the accepted
`new-p10-304` fix on the pre-port line) shows **only** the removed `if (frames <= 0) {
return; }` and its three-line contract comment — nothing else differs in either file:

```
 include/PluginHostChunking.h    | 5 +----
 src/core/PluginHostChunking.cpp | 9 ---------
 2 files changed, 1 insertion(+), 13 deletions(-)
EXIT=0
```

Evidence seen this session that the defect is present here, not fixed:
- RED run, log `test-1-red.log`: `MEASURED after recordRequest(-1, 512): requests=1
  frames=18446744073709551615 ...`, `FAIL! ... Actual (stats.frames):
  18446744073709551615, Expected: 0`, `ctest` `EXIT=8`.
- Reachability, stated honestly: **no DAW audio path can corrupt the total today.** Both
  host paths refuse a nonpositive frame count before they count it —
  `plugins/ClapEffect/ClapHost.cpp:373-374` (`frames < 0` returns false, `frames == 0`
  returns true; `recordRequest` is at `:383`) and
  `plugins/Vst3Effect/Vst3Host.cpp:613` (`frames <= 0` returns; `recordRequest` is at
  `:619`). The defect is latent in the counter's **exported** API
  (`LMMS_EXPORT class`, `include/PluginHostChunking.h:80`), whose parameter type admits a
  value the unsigned totals cannot represent, and whose declaration stated no
  precondition before this fix.

## Fix (cause, smallest correct change)

- `src/core/PluginHostChunking.cpp:59-66` — `if (frames <= 0) { return; }` before the first
  counter update, with the reasoning (both hosts already answer frames <= 0; the cast
  wraps rather than counts) in the comment above it.
- `include/PluginHostChunking.h:83-86` — the declaration's contract now states that a
  nonpositive `frames` records nothing and must never reach the unsigned totals.

Callers and siblings checked, and left consistent on purpose:
- Both callers keep their own guards and lose no count: `Vst3Host.cpp:613,619` and
  `ClapHost.cpp:373-374,383`. Every positive request is still counted, including
  `INT64_MAX` (proved by `testTheLargestPositiveRequestIsStillCounted`).
- `recordChunk()` takes no value (`include/PluginHostChunking.h:88-89`).
- `m_maxRequestedFrames` already ignored negatives (`frames > previous` is false for any
  negative); `m_multiChunkRequests`/`m_framesBeyondPreparedBlock` are gated by
  `preparedBlock > 0 && frames > preparedBlock` (`src/core/PluginHostChunking.cpp:76`), so
  neither could be corrupted. The test asserts both stay 0 after the rejected call.
- `m_preparedBlock` is only stored and reported (`:70`); a nonpositive value already means
  "no bound" at `:76` and cannot corrupt a total, so rejecting it would be a new rule for a
  value that harms nothing. Unchanged.
- The sibling counter class `PluginHostNotesCounters` takes only unsigned counts
  (`include/PluginHostNotes.h:92-99`), so it cannot be handed a negative value.
- No control command added or changed; `plugin.host_chunking`'s schema and the
  `ControlCommandsSnapshot` canary are untouched
  (`src/core/ControlReversibilityTableHostChunking.cpp` not modified).

## Test matrix

| path | case | what it pins |
|---|---|---|
| normal | `testAPositiveRequestIsCounted` | requests/frames/chunks/max/preparedBlock for one request that fits the block |
| normal (chunked) | `testARequestLargerThanThePreparedBlockIsCounted` | 1061 frames into 512 → 1 multi-chunk request, 549 frames beyond the block |
| failure | `testANegativeFrameCountIsNotARequest` | `recordRequest(-1, 512)` moves nothing, and a following 64-frame request counts exactly 64 |
| failure | `testAZeroFrameCountIsNotARequest` | `recordRequest(0, 512)` is not a request either |
| exhaustion / boundary | `testTheLargestPositiveRequestIsStillCounted` | `INT64_MAX` is still counted in full — the guard rejects the sign, not the size, so no legitimate caller loses a count |
| reconfiguration | `testTheLastPreparedBlockIsReported` | the reported block is the most recent request's (512 then 1024) and frames sum to 400 |
| audio thread | n/a for the test; the fix is one integer comparison before the same relaxed atomics — no allocation, lock, wait, log or I/O added, and the TU has no engine dependency (`src/core/PluginHostChunking.cpp:22-35`) |
| platforms | plain QtTest (`QTEST_GUILESS_MAIN`), `<cstdint>`/`<limits>` only, no Qt-6-only API, registered in the cross-platform `LMMS_TESTS` loop — no plug-in fixture, no engine, no display |

Determinism: every case builds its own `PluginHostChunkingCounters` and injects the frame
counts and block sizes as literals; no thread, clock, sleep, fixture or ordering
dependency. The seam is the counters' public API — the same object the two host paths write
and `plugin.host_chunking` reads.

## Commands and exit codes (logs in `runs/new-p10-304-port.r2/logs/`)

RED (test written, product code untouched):
- `cmake --build build --target PluginHostChunkingTest -j4` → `EXIT=2`, `make: *** No rule
  to make target 'PluginHostChunkingTest'` (`build-1.log`): a new target needs the
  regenerate step first.
- `make -C build cmake_check_build_system` → `REGEN_EXIT=0` (`build-2-regenerate.log`).
- `cmake --build build --target PluginHostChunkingTest -j4` → `BUILD_EXIT=0`
  (`build-3-red-build.log`).
- `cd build/tests && ctest -R "^PluginHostChunkingTest$" --output-on-failure` → `EXIT=8`
  (`test-1-red.log`): 6 passed, 2 failed —
  `Actual (stats.frames): 18446744073709551615` and `Actual (stats.requests): 1`.

GREEN (fix applied):
- `cmake --build build --target PluginHostChunkingTest -j4` → `BUILD_EXIT=0`
  (`build-4-green-build.log`).
- `cd build/tests && ctest -R "^PluginHostChunkingTest$" --output-on-failure` → `EXIT=0`
  (`test-2-green.log`).
- `./PluginHostChunkingTest` → `EXIT=0`, `Totals: 8 passed, 0 failed, 0 skipped`,
  `MEASURED after recordRequest(-1, 512): requests=0 frames=0 ...` (`test-3-measured.log`).

Step 4b — the test catches the bug:
- `git diff -- src/core/PluginHostChunking.cpp include/PluginHostChunking.h > LOGS/fix.patch`
  → `DIFF_EXIT=0` (36 lines).
- `git apply -R LOGS/fix.patch` → `APPLY_R_EXIT=0`.
- `cmake --build build --target PluginHostChunkingTest -j4` → `BUILD_EXIT=0`
  (`build-5-no-fix.log`).
- `cd build/tests && ctest -R "^PluginHostChunkingTest$" --output-on-failure` → `EXIT=8`
  (`test-4-no-fix.log`): `Actual (stats.frames): 18446744073709551615`, `Totals: 6 passed,
  2 failed`.
- `git apply LOGS/fix.patch` → `APPLY_EXIT=0`.
- `cmake --build build --target PluginHostChunkingTest -j4` → `BUILD_EXIT=0`
  (`build-6-fix-restored.log`).
- `cd build/tests && ctest -R "^PluginHostChunkingTest$" --output-on-failure` → `EXIT=0`
  (`test-5-fix-restored.log`).

Every target that includes the changed header rebuilt (`build-7-includers.log`,
`BUILD_EXIT=0`, no `error:` line):
`cmake --build build --target zene PluginHostChunkingTest ClapHostTest ClapLoaderErrorTest
Vst3HostTest Vst3ChunkProbeTest Vst3EditorTest Vst3InstrumentTest vst3effect clapeffect -j4`.

The area's existing tests (`test-6-family.log`, `EXIT=0`, 7/7 passed):
`cd build/tests && ctest -R "^PluginHostChunkingTest$|^ClapHostTest$|^ClapLoaderErrorTest$|^Vst3HostTest$|^Vst3ChunkProbeTest$|^Vst3EditorTest$|^Vst3InstrumentTest$" --output-on-failure`.

The control surface the total is reported on (`plugin.host_chunking` is one of its rows):
`cmake --build build --target ControlSurfaceReferenceTest -j4` → `BUILD_EXIT=0`
(`build-8-surface-sanity.log`) and
`cd build/tests && ctest -R "^ControlSurfaceReferenceTest$" --output-on-failure` → `EXIT=0`,
1/1 passed (`test-8-surface-sanity.log`). (The first attempt was `Not Run` — `Could not
find executable`, i.e. the binary was simply not built in this tree, `test-7-surface-sanity.log`.)

Registration:
- `bash tests/all-sources-reproduce.sh` → `EXIT=0`,
  `REPRODUCES: the entry list in all-sources.txt is the recipe's own output.`
  (`register-1-all-sources.log`).

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` →
`GATES_EXIT=0` (`gates-1-feature-check.log`), one PASS per row:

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

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Yes, both directions after a rebuild each way: `git apply -R fix.patch` →
  `APPLY_R_EXIT=0`, rebuild `BUILD_EXIT=0` (`build-5-no-fix.log`), `ctest` `EXIT=8`
  (`test-4-no-fix.log`, `frames = 18446744073709551615`); restored with `git apply
  fix.patch` → `APPLY_EXIT=0`, rebuild `BUILD_EXIT=0` (`build-6-fix-restored.log`),
  `ctest` `EXIT=0` (`test-5-fix-restored.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
  injected values).** Each case constructs its own `PluginHostChunkingCounters` and injects
  the frame counts and block sizes as literals (300/512, 1061/512, -1/512, 0/512,
  `INT64_MAX`/0, 300/512 then 100/1024). There is no thread, clock, sleep, fixture or
  ordering dependency; the seam is the counters' public API — the same object the hosts
  write and `plugin.host_chunking` reads. Nothing is skipped: `Totals: 8 passed, 0 failed,
  0 skipped`.
- **The fix is at the cause and complete: every caller and sibling of what you changed was
  checked and stays consistent.** The cast site is guarded
  (`src/core/PluginHostChunking.cpp:66`) and the declaration states the contract
  (`include/PluginHostChunking.h:83-86`). Both callers were read
  (`Vst3Host.cpp:613,619`; `ClapHost.cpp:373-374,383`): each already refuses nonpositive
  frames before counting, so no legitimate count is lost — the `INT64_MAX` case and the
  7/7 family run prove it. Siblings were read and are unaffected: `recordChunk()` carries
  no value; `m_maxRequestedFrames` already ignores negatives; the multi-chunk pair is
  gated by `preparedBlock > 0 && frames > preparedBlock`; `m_preparedBlock` cannot corrupt
  a total. The sibling counter class `PluginHostNotesCounters`
  (`include/PluginHostNotes.h:92-99`) takes unsigned counts only, so the same defect cannot
  exist there.
- **No collateral damage: old projects and saved data still load as before, and any limit
  or check you added does not hit other callers that legitimately exceed it.** No save,
  load or project format file is touched (the diff is two source files, the test, its
  registration and this report). The only behavioural change is that `recordRequest()`
  rejects a nonpositive count, which neither host path can pass
  (`Vst3Host.cpp:613`, `ClapHost.cpp:373-374`); every positive request is still counted
  exactly as before, without a new upper bound — the `INT64_MAX` case pins that. No new
  control command, so the ControlCommandsSnapshot canary does not move.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it.** Not applicable — the verdict is FIXED; the RED run
  above (`test-1-red.log`) shows the defect present in this tree before the change, and
  the `git diff 4877530893 HEAD` output at the top shows the port dropped exactly the
  guard this change restores.
- **ASK: does anything you added run on the audio thread and allocate, free, lock, wait, do
  I/O or emit a signal?** No. The change adds one integer comparison at the head of
  `recordRequest()` (`src/core/PluginHostChunking.cpp:66`) before the same relaxed-atomic
  `fetch_add`/`store`/`compare_exchange_weak` sequence it already had; no allocation, lock,
  wait, log, I/O or signal. The test is a QtTest binary that never touches the engine.

## Other findings

- None outside this cluster. (The counters' process-wide `uint64_t` totals can still
  overflow after several `INT64_MAX` requests; that is the counter's inherent fixed-width
  design, not this finding, and changing it would alter the reported figures.)
