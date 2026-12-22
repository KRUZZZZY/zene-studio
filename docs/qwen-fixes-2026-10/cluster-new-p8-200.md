ALREADY-FIXED

# cluster new-p8-200: resampled audio saved as its unchanged source file

## Verdict

ALREADY-FIXED on this branch by commit `8077b2a143` ("fix(audio): clear stale source path after resampling (cluster new-p8-200)"), an ancestor of HEAD (`git merge-base --is-ancestor 8077b2a143 HEAD` EXIT=0, HEAD 3436a808b6).

## Evidence

- `src/core/SampleBufferResample.cpp:90-92`: the resampled buffer is built as `std::make_shared<const SampleBuffer>(std::move(output), static_cast<int>(rate))`. It no longer passes `input->audioFile()`, so `audioFile()` is empty (default argument `""`, `include/SampleBuffer.h:53`).
- Save path: `src/core/SampleClip.cpp:1031-1036` writes `src` from `sampleFile()` and embeds `data` (base64) when `sampleFile() == ""`. `sampleFile()` comes from the buffer: `include/Sample.h:109` (`m_buffer->audioFile()`). A resampled buffer therefore embeds its audio on save and reloads it (`SampleClip.cpp:1100`).
- Pass-through cases (same rate, empty, zero source rate) return the input itself, and its file path is still valid because it is unchanged (`SampleBufferResample.cpp:69-72`). Only `resampleBuffer` builds a transformed buffer in this file.
- Regression test already present: `tests/src/core/SampleBufferResampleTest.cpp:129-136` `aResampledBufferDoesNotPointBackToTheUntransformedSourceFile`.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p8-200.r1/logs)

Current branch (fix present):
- `cmake --build build --target SampleBufferResampleTest -j4 > build-1.log 2>&1` EXIT=0
- `cd build/tests && ctest -R SampleBufferResample --output-on-failure > test-1.log 2>&1` EXIT=0 (1/1 passed)

Fix removed (`git show 8077b2a143 -- src/core/SampleBufferResample.cpp > fix.patch; git apply -R fix.patch`):
- `cmake --build build --target SampleBufferResampleTest -j4 > build-2.log 2>&1` EXIT=0
- `ctest -R SampleBufferResample --output-on-failure > test-2.log 2>&1` EXIT=8: `FAIL! aResampledBufferDoesNotPointBackToTheUntransformedSourceFile() 'output->audioFile().isEmpty()' returned FALSE` (Totals: 8 passed, 1 failed)

Fix restored (`git apply fix.patch` EXIT=0, `git status --short` empty):
- `cmake --build ... -j4 > build-3.log 2>&1` EXIT=0
- `ctest -R SampleBufferResample --output-on-failure > test-3.log 2>&1` EXIT=0

No product code was changed in this session. Realtime/undo/commands: not affected (offline function, no commands added).

## Not verified

No end-to-end save/reopen of a project was run; the claim rests on the code path above plus the unit test.

## Delegation

Haiku ran the first build and ctest run (build-1/test-1). A second Haiku run (red/green mutant proof) died on an API rate limit after it had reverted the fix; I checked the tree state myself and ran steps 3-7 directly. Reason: the rate limit.

## Self-check

- Red/green: with the product change reverted the test fails (`ctest -R SampleBufferResample` EXIT=8, test-2.log: `'output->audioFile().isEmpty()' returned FALSE`); with it restored it passes (EXIT=0, test-3.log). See Commands above.
- Deterministic: the test builds a 4096-frame zero buffer in memory with a fixed rate and file name `source.wav` and asserts on the returned buffer; no timers, sleeps, threads or file I/O.
- Cause and siblings: `resampleBuffer` is the only function in `src/core/SampleBufferResample.cpp` that creates a transformed buffer; its pass-through returns (`:69-72`) return the unchanged input, whose file path is still correct. Other callers (`src/core/ControlStemSource.cpp:130`, the render-queue call recorded in docs/qwen-fixes-2026-10/cluster-new-p10-347.md) only consume the returned buffer, so none relied on the stale path.
- Collateral: old projects load as before: `SampleClip.cpp:1100` loads `data` when `src` is empty, and file-backed clips whose buffer is not resampled still write `src` as before. No saved format, limit or command changed (no product change in this session).
- ALREADY-FIXED evidence: `src/core/SampleBufferResample.cpp:90-92`, `include/Sample.h:109`, `src/core/SampleClip.cpp:1031-1036`, commit 8077b2a143 (ancestor of HEAD).

## Other findings

None.
