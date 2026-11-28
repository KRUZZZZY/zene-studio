FALSE-POSITIVE

# Cluster new-p14-407: PulseAudio startup failure "leaves initialization waiting"

The reported hang cannot happen: nothing waits on the connection semaphore except the worker thread itself, and the two early returns happen before that worker reaches its wait. No product code was changed.

## Evidence (file:line, branch bugs/qwen-new-p14-407)

* `include/AudioPulseAudio.h:98` declares `m_connectedSemaphore`. `fff grep m_connectedSemaphore` over the worktree finds exactly two uses, both in `src/core/audio/AudioPulseAudio.cpp`: the only acquire is `:209` (`while (!m_connectedSemaphore.tryAcquire()) { pa_mainloop_iterate(...) }`, inside `run()`), and the only release is `:278` (inside `signalConnected()`).
* The constructor (`AudioPulseAudio.cpp:46-62`) only fills the sample spec and sets `_success_ful = true`. It does not wait on, or read, the connection state. So construction/initialization cannot block on the semaphore.
* `startProcessingImpl()` (`:81-84`) calls `start(QThread::HighPriority)` and returns, so the caller does not wait for the connection result either.
* The two early returns are `:186-191` (`pa_mainloop_new()` null) and `:194-200` (`pa_context_new()` null), both in `run()`, before the wait at `:209`. When they return, the only possible waiter (the same thread) has already exited. No other thread is parked on the semaphore, so nothing waits "forever".
* Adding `signalConnected(false)` there would not fix anything and would introduce a defect: it would release a permit nobody consumes. `run()` resets `m_connected`/`m_connectionReported` (`:202-203`) but never drains the semaphore, so a stale permit would make the next `run()` leave the connection wait at `:209` immediately with `m_connected == false`, wrongly sending a healthy restart to the render fallback.
* The existing test `contextCreationFailureFreesPulseMainloop` (`tests/src/core/AudioEngineTeardownTest.cpp:643-660`) already pins the current contract for the `pa_context_new()` failure: the worker thread stops (`device.wait()` returns) and frees the mainloop exactly once.

No regression test was added, because there is no defective behaviour to fail. No build or test was run; the verdict rests on code reading and the fff grep above.

## Other findings

* When `pa_mainloop_new()` or `pa_context_new()` fails, `run()` returns without entering the render fallback loop (`:231-234`) that the context-failed and stream-failed paths use. Nobody then drives `audioEngine()->renderNextPeriod()` for this device, so the engine would stall, which the comment at `:114-115` says it should not. This is a different defect from the one reported (no hang, but no fallback). I did not change it here: the existing test above asserts the thread stops, so a fix needs a design decision.

## Gates

`python3 .../feature_check.py <worktree>` was run (EXIT=1, `logs/gate-1.log`). It crashed before printing a table: its baseline step runs `git -C .../gate-baselines/tree checkout -q --detach <sha>`, and the session's bunny-guard refused that command ("not allowed in a Bunny lane"). I did not work around it. This commit changes only this report (no product or test file), so the complexity, file-length and registration gates have nothing new to measure. `submit_check.py` (`logs/submit-1.log`, EXIT=1) failed only its `gates (feature_check.py)` line, for that reason.

## Self-check

* Regression test fails without / passes with the fix: not applicable. This is a FALSE-POSITIVE with no product change, so there is no fix and no reverse-patch run.
* Determinism: no test added. The existing test it cites (`contextCreationFailureFreesPulseMainloop`) uses the fake libpulse symbols in the test file, not timing.
* Fix at the cause / callers and siblings: the semaphore has two uses (`:209` acquire in `run()`, `:278` release in `signalConnected()`); the three `signalConnected()` call sites (`:116`, `:140`, `:166`, `:176`) are all after the wait is entered. Nothing was changed.
* Collateral damage: none; no file other than this report changed.
* Verdict evidence: `AudioPulseAudio.cpp:46-62` (constructor, no wait), `:81-84` (`start()` returns at once), `:186-200` (early returns before the only wait at `:209`), `:202-203` and `:268-282` (why a stray release would leave a stale permit).
* Delegation: none used. The job needed no build or test run and the code reading was a handful of lookups smaller than a request.
