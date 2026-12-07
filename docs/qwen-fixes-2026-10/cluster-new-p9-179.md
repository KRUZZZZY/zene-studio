FALSE-POSITIVE

# Cluster new-p9-179: `FifoBuffer` does not serialize concurrent readers or writers

new-p9-179: FALSE-POSITIVE

## Verdict and reasoning

The finding is right about the class itself: `include/FifoBuffer.h:58-64` (`write`) and `include/FifoBuffer.h:66-73`
(`read`) update `m_writeIndex` / `m_readIndex` with no lock, so the class is only safe with one producer and one
consumer. The semaphores (`include/FifoBuffer.h:97-98`) only count free and filled slots.

The scenario the finding describes cannot happen on this branch, though, because no product code uses `FifoBuffer`:

- A fff content search for `FifoBuffer`, `FifoBuffer<`, `FifoBuffer.h`, `FifoWriter` and `fifoWriter` over the whole
  worktree, excluding `src/3rdparty/`, finds only these:
  - `include/FifoBuffer.h` (the class),
  - `tests/src/core/ArrayVectorTest.cpp:26` (include) and `:137-138` (`QVERIFY_EXCEPTION_THROWN((lmms::FifoBuffer<int>(0)), ...)`
    and `(-1)`). This is the single-threaded constructor check from cluster new-p10-134. It never calls `read`/`write`.
  - the registration lists `tests/all-sources.txt:435` and `tests/upstream-modifications.txt:2505-2506`, plus
    `docs/qwen-fixes-2026-10/cluster-new-p10-134.md`.
  - The same search with no path filter also found nothing in `plugins/` or `src/`.
- The last caller was removed by upstream commit `6f50f90b9c` "Remove the FIFO thread (#7568)", which this branch
  contains (`git merge-base --is-ancestor 6f50f90b9c HEAD` → `ANCESTOR_EXIT=0`). That commit deletes
  `#include "FifoBuffer.h"` from `include/AudioEngine.h` and the only producer/consumer pair
  (logs `04-commit-6f50f90b9c-AudioEngine.h.diff`, `06-commit-6f50f90b9c-AudioEngine.cpp.diff`):
  - the single producer was `AudioEngine::fifoWriter::run()`, one dedicated `QThread` that looped
    `m_fifo->write(buffer)`, then wrote `nullptr` and called `waitUntilRead()`;
  - the single consumer was `AudioEngine::nextBuffer()` (`return hasFifoWriter() ? m_fifo->read() : renderNextBuffer();`),
    which the one callback thread of the active audio device called.

So the intended contract of this upstream class was single-producer / single-consumer, which is what its only
caller ever used, and on this branch it has no callers. "Two producer threads call `write()`" is not reachable from
any code path. Adding a lock would put a mutex into a class whose whole design is a lock-free audio-device
handoff, to protect a use that does not exist. A deterministic regression test of a data race on an uncalled class
is also impossible without inventing a caller. That makes the finding a false positive for this codebase.

No product file was changed.

## Commands run (EXIT codes from this session)

- `git log --oneline -S 'FifoBuffer' -- include/AudioEngine.h src/core/AudioEngine.cpp` → lists `6f50f90b9c Remove the FIFO thread (#7568)`, `770d2498b5 Rename Mixer to AudioEngine (#6127)`; EXIT=0
- `git show 6f50f90b9c -- include/AudioEngine.h > logs/04-commit-6f50f90b9c-AudioEngine.h.diff` (230 lines); EXIT=0
- `git show 6f50f90b9c -- src/core/AudioEngine.cpp > logs/06-commit-6f50f90b9c-AudioEngine.cpp.diff` (274 lines); EXIT=0
- `git merge-base --is-ancestor 6f50f90b9c HEAD` → ANCESTOR_EXIT=0
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-179 > logs/05-feature-check.log 2>&1` (Haiku) → EXIT=1;
  rerun by me to `logs/07-feature-check-lead.log` → EXIT=1. **This step is BLOCKED by the environment, not failed by
  this change.** The script never prints its table. The lane guard refuses the script's own baseline checkout:
  ```
  bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
  ...
  File "/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py", line 60, in base_listings
  subprocess.CalledProcessError: ... returned non-zero exit status 97.
  ```
  As the run rules require, I did not work around the guard. This change only adds this report (no product,
  test or list file changed), so no gate has new input from it. The train must run the gates outside the guarded lane.

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-179.r1/logs/`.

## Self-check

- **Regression test fails with the fix reverted and passes with it:** not applicable. The verdict is
  FALSE-POSITIVE and no product code changed, so there is no fix to revert.
- **Deterministic test:** not applicable (no test added). The race needs two concurrent producers or consumers, and
  no such caller exists to test.
- **Fix at the cause and complete, callers and siblings checked:** every reference to `FifoBuffer` in the worktree
  is listed above. The only use (`tests/src/core/ArrayVectorTest.cpp:137-138`) is single-threaded and constructor-only.
  Nothing was changed.
- **No collateral damage:** nothing changed. Old projects and saved data load exactly as before.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** `include/FifoBuffer.h:58-73` (the class), the absence of callers
  (search above), and upstream commit `6f50f90b9c`, which removed the single SPSC user
  `AudioEngine::fifoWriter::run()` → `AudioEngine::nextBuffer()`. Local TSan does not run on this machine, so this
  conclusion comes from reading the code, not from a sanitizer run.

- **Gates:** blocked by the lane guard (see Commands). The submit check's "gates" item will show FAIL for the same
  reason. It comes from the guard refusing `git checkout` in `qwen/gate-baselines/tree`, not from this diff.
- **Proof manifest:** `logs/proof.json` has a `code-reference` artifact. Its schema (`schemas/proof.json`) does not
  exist on this machine (`/home/kruzzzzy/.config/kads/zene/` holds only `state/`), so I could not check the
  `code-reference` field names (`file`, `line`) against it.

Delegation: Haiku ran the feature_check gate and reported the guard refusal (I checked the log myself); a second
Haiku searched the helper scripts for the proof-manifest schema and found none. I did the diagnosis (reading the code, searching for callers, the upstream history)
myself, because it was a few searches. No Sonnet or DeepSeek task was needed, since there was no fix or test to write.

## Other findings

- `include/FifoBuffer.h` is now dead code in the product (only a constructor test uses it). Removing it, or adding
  a "single producer / single consumer only" note if it is ever reused, is a cleanup for a separate job. It was not
  done here.
