FALSE-POSITIVE

cluster new-p22-105: the finding says `m_recordedBytes += top.bytes - previousBytes` (`src/core/ControlRegistryRecords.cpp:117`) can underflow when `extendForMergedStep` recomputes a smaller serialised record. Neither half of that holds here: the difference is signed `int` end to end, so an unsigned wrap is impossible, and the re-measured record cannot shrink on that path, so a negative difference never arises.

## 1. Every byte count in the expression is a signed `int`

| Quantity | Declaration | Type |
| --- | --- | --- |
| the value subtracted | `const int previousBytes = top.bytes;` - `src/core/ControlRegistryRecords.cpp:106` | `int` |
| the minuend | `Transaction::bytes` - `include/ControlRegistry.h:128` (`int bytes = 0;`) | `int` |
| the measurement | `int control::serialisedRecordBytes(...)` - `include/ControlRegistry.h:606` and `src/core/ControlTransactions.cpp:48`; the sum itself is `int + int` with explicit `static_cast<int>` on the two `qsizetype` sizes (`:54-57`) | `int` |
| the accumulator | `int m_recordedBytes = 0;` - `include/ControlRegistry.h:398` | `int` |
| the bound it is compared with | `constexpr int MaxTransactionBytes = 262144;` - `include/ControlReversibility.h:443` | `int` |

`top.bytes - previousBytes` is therefore `int - int`: signed arithmetic, evaluated as -N and then subtracted from the accumulator, exactly what a shrinking record needs. There is no `size_t`, `quint64` or unsigned type anywhere on this path. The finding's premise ("if the byte counts are unsigned") is false in this tree.

## 2. The trigger cannot occur: nothing measured can shrink in that window

`serialisedRecordBytes` sums `before`, `inverse`, `mechanism` and `command` (`src/core/ControlTransactions.cpp:54-57`). Between the saved value (`src/core/ControlRegistryRecords.cpp:106`) and the re-measurement (`:116`) the code writes only:

- `top.cls` at `:111` - **not** part of the measurement;
- `top.reversible` at `:114` - **not** part of the measurement;
- `top.mechanism` at `:115-116`, and only in the `!reversible` branch, as `QStringLiteral("a nested command of a coalesced run is not reversible, so this step is not reported as reversible; ") + top.mechanism` - a **prepended longer string**, so it grows.

`before`, `inverse` and `command` are untouched in the whole function. So `top.bytes` after `:116` is `>=` its value at `:106`, and the delta at `:117` is `0` or positive. This matches the runtime probe below (`delta=0`), and the only other branch would add ~90 bytes, not remove them.

The sibling path is the same shape: `extendTopTransaction` (`src/core/ControlTransactions.cpp:84-89`) saves `const int previousBytes`, increments `commands` (not measured) and re-measures unchanged JSON, so its delta is also `0`. The other two writers keep the counter equal to the sum of the records by construction: append adds `stamped.bytes` (`:110`), eviction subtracts exactly the evicted record's bytes (`:68`), `clearTransactions` zeroes both (`:178`).

## 3. Runtime probe (temporary; removed byte-identically)

Because a static reading is easy to get wrong, I instrumented the merged path with an `fprintf` of `previousBytes`, the re-measured `top.bytes` and the delta, and drove the path through the real registry with a temporary test slot in `tests/src/core/ControlRegistryNestingTest.cpp` (a wrapper declaring `coalescesWrapped = "mixer.set_volume"`, three presses, the same shape as the existing `aBurstOfWrapperCallsIsOneUndoStep`). The probe also compiled two `static_assert`s - `Transaction::bytes` and `retainedTransactionBytes()` are signed - and checked, after every press, that `retainedTransactionBytes()` equals the recomputed serialised size of every retained record and is `>= 0`.

`logs/probe-3.log` (EXIT=0):

```
PROBE merged-step bytes: previous=164 now=164 delta=0 retained_before=463
PROBE merged-step bytes: previous=164 now=164 delta=0 retained_before=463
PROBE merged-step bytes: previous=164 now=164 delta=0 retained_before=463
PASS   : ControlRegistryNestingTest::mergedStepByteCounterStaysExact()
Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 552ms
```

The record stayed 164 bytes across the three merged steps: no shrink, no wrap, and the counter remained the exact sum. The second probe slot in that same run (`mergedStepGrowsOnlyAndStaysExact`) passed but never reached the merged path - its child command has no `ReversibilityTable` row, so `coalescingKey()` returns an empty string and `UndoCoalescer::continues()` rejects it at `src/core/ControlUndoCoalescing.cpp:51`; it printed no PROBE line, so it proves nothing and is not cited as proof.

Both temporary edits were then reversed with `git apply -R logs/probe-current.patch`: `git status --short` printed nothing and `git diff --stat` was empty, so HEAD is byte-identical again.

## 4. Not ALREADY-FIXED either

`git log --oneline -S 'previousBytes' -- src/core/ControlRegistryRecords.cpp` returns a single commit, `1751e87f21`, which introduced the line already as `const int previousBytes` over the same signed `Transaction::bytes`. No unsigned form ever existed here, so there is nothing that was quietly fixed earlier.

## Commands and exit codes

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build the probe | `cmake --build build --target ControlRegistryNestingTest -j4` | 0 | `build-3.log` |
| Run the probe | `cd build/tests && ./ControlRegistryNestingTest mergedStepByteCounterStaysExact mergedStepGrowsOnlyAndStaysExact` | 0 (4 passed) | `probe-3.log` |
| Reverse the probe | `git diff > logs/probe-current.patch && git apply -R logs/probe-current.patch` | 0 (`REVERT_EXIT=0`); `git status --short` empty | `probe-current.patch` |
| Rebuild at HEAD | `cmake --build build --target ControlRegistryNestingTest -j4` | 0 | `build-head.log` |
| HEAD suite | `cd build/tests && ctest -R '^ControlRegistryNestingTest$' --output-on-failure` | 0 (1/1 passed) | `test-head.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | `gates-1.log` |

Probe scaffolding that failed on the way is kept in the log folder rather than hidden: `build-2.log` EXIT=2 (my probe wrote a variable it never read, `-Werror=unused-but-set-variable`) and `probe-2.log` EXIT=1 (that build left the old binary, so the second slot was "Unknown test function"). Both were probe code, not product code, and both were removed.

The gates were run twice: `gates-1.log` on the tree with no changes (`RESULT: PASS`, EXIT=0), and the completion check after this report's commit, `submit-1.log` (`RESULT: PASS - submit`, EXIT=0), which runs `feature_check.py` again. No product file is touched by this commit: `git diff` against HEAD is empty and `git status --short` prints nothing.

## Why there is no regression test

This is the procedure's not-real branch: no product file changed, so there is no red/green pair to prove - any test on this path passes before and after, and a test that passes without a fix is not regression proof. The verdict rests on the type declarations in section 1, the three-line measurement window in section 2, the runtime probe in section 3, and the history in section 4.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Not applicable: the verdict is claim-only, with no product change (`git diff` against HEAD is empty; `submit_check.py`'s claim-only closure covers "tests added or changed"). The temporary probe was green at HEAD (EXIT=0) and was then removed, not kept as a regression test that would prove nothing.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** The probe used no sleeps and no wall clock: it drove `ControlRegistry::invoke` synchronously and compared the counter with a recomputation from the returned JSON. It did not depend on the coalescing window's timing because the presses are back-to-back in one test function.
- **"The fix is at the cause and complete: every caller and sibling checked."** No fix was made. Every writer of `m_recordedBytes` was checked and keeps the counter equal to the sum of the retained records' bytes: the merged extension (`src/core/ControlRegistryRecords.cpp:117`), the coalesced extension (`src/core/ControlTransactions.cpp:88`), the append (`:110`), the eviction (`:68`) and the clear (`:178`). The only other reader/writer is the report field at `:164`.
- **"No collateral damage."** No product change, no data-format change, no schema or limit change: old projects and saved data cannot be affected. The HEAD suite for the area passes (1/1, EXIT=0) after the probe was reverted.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."** `src/core/ControlRegistryRecords.cpp:106` and `:117` (signed `int` on both sides), `include/ControlRegistry.h:128`, `:398`, `:606`, `include/ControlReversibility.h:443`, and the growth-only window at `src/core/ControlRegistryRecords.cpp:111-116` against the measured fields at `src/core/ControlTransactions.cpp:54-57`.
- **Realtime / undo / commands.** Nothing was added anywhere; no control command, no snapshot change, nothing on the audio thread.
- **Registration.** No product or test file changed, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` are untouched.

## Other findings

- `extendForMergedStep` grows the newest record but does not call `trimTransactions()`, while its sibling `extendTopTransaction` does (`src/core/ControlTransactions.cpp:89`). Until the next append or clear, `control.transactions` can therefore report `retained_bytes` above `cap_bytes`. Not reproduced and not fixed here: it is a different defect from the reported underflow, and enforcing the cap on that path would evict older records earlier, a behaviour change outside this finding.
- In the `!reversible` branch (`src/core/ControlRegistryRecords.cpp:115-116`) the same ~90-byte sentence is prepended on every press of an open run, so the mechanism text grows with the burst instead of being stated once. Also outside this finding.
