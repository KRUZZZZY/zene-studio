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
