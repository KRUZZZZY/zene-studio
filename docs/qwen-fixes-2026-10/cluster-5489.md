FIXED

# Cluster 5489: permanent ALSA capture errors can spin and leave capture reported open

5489: FIXED

## Verdict: REAL (now fixed)

Evidence on the base of this branch (23cd3568d9):
- `captureLoop()` called `handleCaptureError(ready)` / `handleCaptureError(got)` and threw away the result, then `continue`d (old `src/core/audio/AudioAlsa.cpp:689-693` and `:718-722`).
- `handleCaptureError()` returns `_err` unchanged for anything other than -EPIPE/-ESTRPIPE (old `:639`). A removed device (-ENODEV) therefore re-entered the loop forever with no delay.
- Both recovery branches returned 0 even when their `snd_pcm_prepare()` failed (old `:597-608` overrun, `:627-636` suspend), so a failed recovery spun too.
- `AudioInputPath::live().open` only changes through `publishOpen/publishUnavailable/publishClosed`. Their header contract forbids calling them from the capture thread (`include/AudioInputPath.h:64-66`), and `closeCapture()` is the only caller after open (old `:557-558`). So a dead capture kept reporting `open == true`.
- The test proves it on unfixed code: the capture thread was still reading after 33 failed reads (test-5.log below).

## Fix
- `src/core/audio/AudioAlsa.cpp:702` `recoverCaptureOrStop()`: the loop's decision after a failed wait or read (capture thread: no allocation, no lock, no log).
  - With the stop flag set, it just ends. closeCapture's drop fails a waiting read with -EBADFD; that is a closure, not a failure.
  - A recovered error resets the failed-recovery counter and the loop continues.
  - An overrun or suspend whose recovery `prepare()` failed is retried, but at most `kCaptureRecoveryAttempts` (3, `include/AudioAlsa.h:183`) consecutive times. Cluster 4584's existing test needs one retry.
  - Any other error (e.g. -ENODEV) is fatal at once. The error is parked in `m_captureFailedError` and published with `AudioInputPath::markCaptureFailed()`, and the loop breaks.
- `handleCaptureError()` now returns the prepare error when a recovery fails (`:608`, `:638`). The codes are still parked for cluster 4584's report.
- `readCaptureBlock()` (`:734`) holds the read and S16 widening, moved out of the loop unchanged, so `captureLoop()` (`:756`) stays at CCN 9 (it was 10).
- `AudioInputPath::markCaptureFailed()` (`src/core/AudioInputPath.cpp:259`) is one atomic store, so it is capture-thread safe.
  - `live()` overlays it: `open=false`, `channels=0`, and a reason "the capture device failed (error N)…" (`:187`).
  - `publishOpen/Unavailable/Closed` clear it, so a later open starts clean.
  - `recordableChannelCount()` follows `live()`, so it falls back to the stereo bus.
- `closeCapture()` publishes "capture failed: <snd_strerror>" instead of "closed" when the thread stopped on a failure (`:562`). `reportCaptureErrors()` prints "ALSA capture stopped after an unrecoverable error" from the closing thread (`:671`).
- Siblings:
  - The playback loop (`AudioAlsa::run`) already stops on an unrecoverable `handleError()` (cluster new-p17-220), and its `handleError` already treats a failed prepare as fatal.
  - The capture side is now consistent, except for the bounded retry that cluster 4584's contract needs.
  - JACK capture is callback-driven and has no loop of this kind.
- Realtime: the capture thread only gained an int counter and two atomic stores. There is no allocation, lock, wait or log, and the new strings are built in `live()`/`closeCapture()` on the UI/closing thread.

## Regression test
`tests/src/core/AudioAlsaCaptureErrorTest.cpp`, the existing file for this area. It drives the real `AudioAlsa` on the ALSA "null" PCM with interposed `snd_pcm_readi/prepare/drop`.
- Synchronisation is a `thread_local` probe (`:101`) whose destructor runs when the capture thread exits, plus a spin detector at read 33. Both release one semaphore. There is no polling and no timing assertion; the 5 s `tryAcquire` is only a safety bound, as in AudioAlsaSuspendShutdownTest.
- `permanentReadErrorStopsTheCapture` (`:394`): every read returns -ENODEV. It checks that exactly 1 read happens, the thread exits, and `live()` is not open with a "fail" reason. After close the reason still says it failed, it is reported by a non-capture thread, and a restart opens the capture again.
- `failedRecoveriesStopTheCaptureAfterABudget` (`:410`): -EPIPE with the capture PCM's prepare always failing. It checks for 2..32 reads, then exit; the overruns are counted, the capture is published failed, and both messages are reported off the capture thread.
- `closingIsNotReportedAsAFailure` (`:425`) is a collateral guard. A read failing with -EBADFD during close leaves reason "closed" and logs nothing. It passes both before and after the fix.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5489.r1/logs)
- RED, test written against unfixed code:
  - `cmake --build build --target zene AudioAlsaCaptureErrorTest -j4` (build-2.log): EXIT=0
  - `ctest -R AudioAlsaCaptureErrorTest --output-on-failure` (test-2.log): EXIT=8, 6 passed, 2 failed.
- GREEN:
  - `cmake --build build -j4 --target zene AudioAlsaCaptureErrorTest AudioAlsaWriteTest AudioAlsaFatalWriteTest AudioAlsaPollDescriptorTest AudioAlsaSuspendShutdownTest AudioAlsaResumeRecoveryTest AudioDeviceDiagnosticsTest CapturePublisherTest RecordingInputPathTest CpuDiagnosticsDialogTest` (build-4.log). This covers every test target that includes `AudioAlsa.h` or `AudioInputPath.h`. EXIT=0.
  - `ctest -R AudioAlsaCaptureErrorTest -V` (test-3.log): EXIT=0, `Totals: 8 passed, 0 failed`.
  - `ctest -R "AudioAlsa|AudioDeviceDiagnostics|CapturePublisher|RecordingInputPath|CpuDiagnosticsDialog" --output-on-failure` (test-4.log): EXIT=0, `100% tests passed out of 10`.
- Step 4b:
  - `git diff -- include/AudioAlsa.h include/AudioInputPath.h src/core/AudioInputPath.cpp src/core/audio/AudioAlsa.cpp > logs/fix.patch && git apply -R logs/fix.patch`: EXIT=0
  - `cmake --build build -j4 --target zene AudioAlsaCaptureErrorTest` (build-5.log): EXIT=0
  - `ctest -R AudioAlsaCaptureErrorTest --output-on-failure` (test-5.log): **EXIT=8**. `permanentReadErrorStopsTheCapture()` and `failedRecoveriesStopTheCaptureAfterABudget()` both fail with "'!run.spun && run.exited' returned FALSE. (the capture thread kept calling snd_pcm_readi() after an unrecoverable error: 33 calls)".
  - `git apply logs/fix.patch`: EXIT=0
  - `cmake --build build -j4 --target zene AudioAlsaCaptureErrorTest` (build-6.log): EXIT=0
  - `ctest -R AudioAlsaCaptureErrorTest --output-on-failure` (test-6.log): **EXIT=0**, `100% tests passed out of 1`.
- Gates:
  - `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (gates-1.log): EXIT=1, **BLOCKED by the session guard**, not by a gate. Its own baseline step `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9…` was refused: "bunny-guard: ... is not allowed in a Bunny lane". I did not work around it.
  - So I ran the same gate scripts the tool runs, directly in the worktree (logs gate-<name>-1.log):
    - fork-sources EXIT=0
    - all-sources-reproduce EXIT=0
    - no-upstream-regression EXIT=0
    - check-namespace EXIT=0
    - no-tautology EXIT=0
    - doc-figures EXIT=0
    - file-length `--check` EXIT=0 ("PASS (check mode: no regressions)")
    - complexity `--check` EXIT=2: "complexity-gate: lizard is not installed". **Not verified by the tool.** Counted by hand (1 + decision points):
      - `captureLoop` 9 (was 10)
      - `recoverCaptureOrStop` 5
      - `readCaptureBlock` 4
      - `isRecoverableCaptureError` 3
      - `AudioInputPath::live` 3
      - `markCaptureFailed` 2
      - `closeCapture` +1 (ternary)
      - the test helpers are each under 10.

## Registration
- `tests/upstream-modifications.txt`: new reason lines for `src/core/audio/AudioAlsa.cpp` and `include/AudioAlsa.h`.
- `AudioInputPath.{h,cpp}` and the test file are already in `tests/fork-sources.txt`, and the test is already in `tests/CMakeLists.txt`. No new files.

Delegation:
- Sonnet wrote the three regression slots and fakes to my design, and ran the RED build and test (build-1/2, test-1/2).
- Haiku's full-build attempt was refused by the build guard ("build a named target", build-3.log).
- DeepSeek ran the named-target build and tests, but its sandbox could not write to the log folder and its /tmp logs were not visible to me, so I reran those commands myself (build-4, test-3/4).
- I wrote the product fix myself: it was smaller than a full spec for it, with all the code already open. I also did 4b, the gates, the report and the commit.

## Other findings
- `snd_pcm_start()` after a successful overrun prepare ignores its result in `handleCaptureError()`. It is harmless because the start threshold restarts the stream on the next read, but it is unchecked. Not changed here.
- `feature_check.py` cannot run in a guarded lane: its baseline `git checkout` is refused. Also, lizard is not installed on this box, so the complexity gate cannot run locally.

## Self-check
- **RED without the fix, GREEN with it.**
  - Reverted with `git apply -R logs/fix.patch` (EXIT=0), rebuilt (build-5.log, EXIT=0), and ran `ctest -R AudioAlsaCaptureErrorTest`: **EXIT=8** (test-5.log). Both new slots failed: "the capture thread kept calling snd_pcm_readi() after an unrecoverable error: 33 calls".
  - Re-applied with `git apply logs/fix.patch` (EXIT=0), rebuilt (build-6.log, EXIT=0), and ran the same ctest: **EXIT=0** (test-6.log).
- **Deterministic.**
  - The seams are interposed ALSA calls on the real null PCM:
    - `snd_pcm_readi` returns an injected -ENODEV or -EPIPE.
    - `snd_pcm_prepare` fails for the capture PCM only.
    - `snd_pcm_drop` marks the closure.
  - Synchronisation uses no polling or sleep. The thread-exit hook is a `thread_local CaptureExitProbe` (test `:101`), whose destructor releases a semaphore. A read-count spin detector (read 33) releases the same semaphore.
  - The outcome is judged by call counts and published state, never by a duration. The 5 s `tryAcquire` is only a hang guard, as in AudioAlsaSuspendShutdownTest.
- **Fix at the cause, siblings checked.**
  - The cause is the discarded return value in `captureLoop()` plus the recovery branches that reported success after a failed prepare. Both are fixed (`AudioAlsa.cpp:608`, `:638`, `:702`, `:756`).
  - `handleCaptureError()` has exactly two callers, both in `captureLoop()`, and both now go through `recoverCaptureOrStop()`.
  - The playback twin `handleError()`/`run()` already stops on an unrecoverable error (cluster new-p17-220).
  - The capture state's other publishers (`publishOpen/Unavailable/Closed`) all clear the new failure overlay.
  - `recordableChannelCount()` reads `live()`, so it follows the failure.
  - JACK capture is callback-based and has no such loop.
  - The cluster 5490 suspend-shutdown contract is unchanged: `outcome.stopped` still returns 0, and AudioAlsaSuspendShutdownTest passed in test-4.log.
- **No collateral damage.**
  - No project, save or config format is touched.
  - A normal close (drop → -EBADFD with the stop flag set) still publishes "closed" and logs nothing (`closingIsNotReportedAsAFailure`).
  - The one-failed-prepare-then-continue behaviour of cluster 4584 is kept, because the budget is 3 consecutive attempts; `captureThreadDoesNotLogTheFailedRecovery` passes.
  - The budget resets on every recovered error and every delivered block, so it only counts consecutive failures.
  - The family `ctest -R "AudioAlsa|AudioDeviceDiagnostics|CapturePublisher|RecordingInputPath|CpuDiagnosticsDialog"` gave EXIT=0, 10/10 (test-4.log).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is REAL/FIXED.
- **Gates (feature_check.py): BLOCKED by the session guard, not failing on a gate.**
  - `feature_check.py` (and `submit_check.py`, which reruns it) fails with EXIT=1 before evaluating anything. Its baseline step `git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9…` is refused with "bunny-guard: ... is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)" (gates-1.log, submit-1.log). Per the run rules I did not work around it.
  - Every gate script it wraps was run directly in the worktree and passed: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures and file-length all gave EXIT=0. fork-sources was rerun after the commit: EXIT=0.
  - The exception is complexity, which cannot run here ("lizard is not installed"). The hand count is above: every new or changed function is at CCN ≤ 9.

### Round 2: complexity ratchet (sent back by kads_submit_extra)
- **What came back:** "RATCHET REGRESSION: new function over target: snd_pcm_readi@167-217@tests/src/core/AudioAlsaCaptureErrorTest.cpp (CCN 17)".
- **Change:** test file only; no product code changed in round 2. The fake `snd_pcm_readi` is now a three-line dispatcher. Its two modes moved into helpers in the anonymous namespace, with identical behaviour:
  - `failingRead()` handles the cluster 5489 permanent-error and closing modes.
  - `noteSpin()` is the read-33 spin detector.
  - `parkUntilDropped()` holds the gate park.
  - `overrunRead()` is the unchanged cluster 4584 overrun hand-over.
- **Hand-counted CCN** (1 + if/&&/||/?:; lizard is not installed on this box, so the complexity gate cannot run locally):
  - `snd_pcm_readi` 3
  - `failingRead` 6
  - `noteSpin` 4
  - `parkUntilDropped` 3
  - `overrunRead` 5
  - All are ≤ 10.
- **Step 4b, round 2** (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5489.r2/logs). The product fix is already committed, so the patch is taken against the base: a plain `git diff` would be empty.
  - Build and run with the fix:
    - `cmake --build build -j4 --target zene AudioAlsaCaptureErrorTest` (build-1.log): EXIT=0
    - `ctest -R AudioAlsaCaptureErrorTest -V` (test-1.log): EXIT=0, "Totals: 8 passed, 0 failed".
  - Revert: `git diff 23cd3568d9 HEAD -- include/AudioAlsa.h include/AudioInputPath.h src/core/AudioInputPath.cpp src/core/audio/AudioAlsa.cpp > logs/fix.patch && git apply -R logs/fix.patch`: EXIT=0
  - Rebuild (build-2.log): EXIT=0. `ctest -R AudioAlsaCaptureErrorTest --output-on-failure` (test-2.log): **EXIT=8**, "Totals: 6 passed, 2 failed". `permanentReadErrorStopsTheCapture` and `failedRecoveriesStopTheCaptureAfterABudget` fail with "...after an unrecoverable error: 33 calls".
  - Reapply: `git apply logs/fix.patch`: EXIT=0. `git status` afterwards shows only the test file modified.
  - Build the 10 header-dependent test targets plus zene (build-3.log): EXIT=0
  - `ctest -R AudioAlsaCaptureErrorTest --output-on-failure` (test-3.log): **EXIT=0**
  - `ctest -R "AudioAlsa|AudioDeviceDiagnostics|CapturePublisher|RecordingInputPath|CpuDiagnosticsDialog" --output-on-failure` (test-4.log): EXIT=0, "100% tests passed out of 10".
- **Gates, round 2:**
  - `feature_check.py` (gates-1.log): EXIT=1, still **BLOCKED** by the guard at its baseline `git ... checkout -q --detach 23cd3568d9…` ("bunny-guard: ... is not allowed in a Bunny lane").
  - Its gate scripts run directly (gate-<name>-1.log): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures and file-length (`--check`, "PASS ... no regressions") all EXIT=0.
  - complexity EXIT=2: "lizard is not installed". The CCN figures above are hand counts.

Delegation (round 2): Haiku ran the green build and test, the step-4b revert/rebuild/RED/reapply/GREEN sequence and the family run. I did the test-function split myself: it was a 60-line edit in a file I already had open, smaller than a full spec for it.
