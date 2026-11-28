ALREADY-FIXED

new-p9-260: ALREADY-FIXED

# Cluster new-p9-260: "ALSA Raw MIDI destruction can free resources while its thread runs"

## Verdict

The finding was real for the inherited code, but this branch already fixes it. Commit
`ceb84d11ac` ("wake and join the ALSA raw-MIDI worker instead of terminating it (Q050-488)")
replaced `wait(1000)` + `terminate()` with a wake pipe and an unbounded join. It also added
a regression test that this session built and ran green. No product code was changed in
this job.

## Evidence (file:line, read this session)

- The defect as reported existed before the fix: `git show ceb84d11ac^:src/core/midi/MidiAlsaRaw.cpp`
  lines 64-75: `~MidiAlsaRaw()` did `m_quit = true; if (!wait(1000)) { terminate(); wait(); }`,
  while `run()` polled with a 10 s timeout.
- The fix is on this branch: `git merge-base --is-ancestor ceb84d11ac HEAD` gives EXIT=0.
- The destructor now joins before it releases anything: `src/core/midi/MidiAlsaRaw.cpp:160-173`
  calls `stopWorker()`, then `stopOutput()`/`finishOutput()`, and only then `closeDevice()`,
  `delete[] m_pfds` and `closeWakePipe()`.
- Wake and join, no terminate: `src/core/midi/MidiAlsaRaw.cpp:178-194`. `stopWorker()` stores
  `m_quit` (release), writes one byte to `m_wakePipe[1]`, then `wait(StopWarnAfterMs)`. On a
  timeout it logs a warning and calls an unbounded `wait()`. `terminate()` no longer appears
  in this file: an fff grep for `terminate` in `src/core/midi/` finds only the comment at
  `MidiAlsaRaw.cpp:54-55`.
- The worker wakes on the pipe: `src/core/midi/MidiAlsaRaw.cpp:392-434`. It polls
  `m_npfds + 1` descriptors, the last being the wake pipe (set up at `:144-146`). It drains
  the pipe and re-checks `m_quit` before it touches the device.
- Startup failure paths start no thread and release everything: `src/core/midi/MidiAlsaRaw.cpp:115-141`.
- Regression test: `tests/src/core/MidiAlsaRawShutdownTest.cpp:265-285`
  (`closingAWorkerBlockedOnInputIsBounded`). It fakes libasound. The fake `snd_rawmidi_close`
  records whether the worker thread is still running at the moment of close (`:136`), and
  `noteUse()` counts any call on a closed handle (`:90-93`). The test asserts
  `!g_workerRunningAtClose` and `g_callsOnClosedHandle == 0`. `duplicateStopIsHarmless`
  (`:289-307`) covers repeated stops.

## Commands run this session (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-260.r1/logs)

- `cmake --build build --target zene MidiAlsaRawShutdownTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` gave EXIT=0
- `cd build/tests && ctest -R MidiAlsaRaw --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?`
  gave EXIT=0. Log: `Test #733: MidiAlsaRawShutdownTest ... Passed 1.15 sec`, `100% tests passed out of 1`.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?`
  gave EXIT=1, and the rerun to `gates-2.log` also gave EXIT=1. **The gate did not run.** The
  script's own baseline step,
  `git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...`
  (feature_check.py:60), is refused by the environment: `bunny-guard: '... checkout -q --detach ...'
  is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)`, exit status 97, followed by
  `CalledProcessError` at feature_check.py:83. No PASS/FAIL table was produced. Per the run rules
  I did not work around the guard. This job changes no product code (only this report), so no
  gate result depends on product code from this job.

No RED/GREEN pair was produced (step 4b) because there is no product change to revert. The
pre-fix behaviour is shown by the old code cited above. The test's guard is
`g_workerRunningAtClose` / `g_callsOnClosedHandle`, which the old destructor would trip when
`terminate()` raced the close.

## Self-check

- Verdict backed by evidence seen this session: yes, see the file:line citations and logs above.
- Regression test: an existing one, `MidiAlsaRawShutdownTest`, built and passed this session (test-1.log).
- Gates: BLOCKED by the environment guard (gates-1.log, gates-2.log). This is not a product failure.
- Registration: no new or changed product files, so there is nothing to register.
- Realtime, undo and commands: untouched.
- Completion check (`submit_check.py ... new-p9-260`, logs/submit-1.log): EXIT=1. The only FAIL is
  `gates (feature_check.py)`, which is the guard refusal described above. Every other item is PASS.

Answers to the check's "?" items:
- *Does the test fail without the fix and pass with it?* Not run as a RED/GREEN pair this session,
  because this job has no product change to revert. GREEN is shown: test-1.log, EXIT=0. The fix
  dates from `ceb84d11ac`, and its pre-fix code (`ceb84d11ac^`, lines 64-75) is cited above.
- *Is the test deterministic?* The assertions that cover this bug are deterministic. The libasound
  fakes in the test executable are the seam: `snd_rawmidi_close` samples `g_client->isRunning()`
  (`MidiAlsaRawShutdownTest.cpp:136`), and `noteUse()` counts calls on closed handles (`:90-93`).
  The inherited test also has a 500 ms close bound and a `qWait(50)` warm-up (`:267`, `:274`). Those
  are not from this job, and I did not edit them, because existing tests must not be changed here.
- *Is the fix at the cause and complete?* The cause is the destructor releasing resources before
  the join. `~MidiAlsaRaw` (`:160-173`) and `stopInput()` (`include/MidiAlsaRaw.h`) both go
  through `stopWorker()` (`:178-194`), which joins unconditionally. The output writer is joined by
  `stopOutput()` before the close too. Sibling backends that still use `terminate()` are listed
  under Other findings.
- *Is there collateral damage?* None from this job: it changes no product code and no saved data.
- *Which code shows the ALREADY-FIXED verdict?* `src/core/midi/MidiAlsaRaw.cpp:160-173`,
  `:178-194` and `:404`. Commit `ceb84d11ac` is an ancestor of HEAD (merge-base EXIT=0).

Delegation: Haiku ran the build, ctest and gate script and reported exit codes (I checked
test-1.log and gates-1.log myself). A second Haiku call confirmed the last commit touching
the test file. Sonnet and DeepSeek were not used: the verdict needed no code change, so there
was no test or fix to write.

## Other findings

- `src/core/midi/MidiJack.cpp:151`, `src/core/midi/MidiOss.cpp:128` and
  `src/core/midi/MidiSndio.cpp:125` still call `QThread::terminate()` on their shutdown paths. They are
  the same pattern in sibling backends. They are not fixed here (out of scope for this cluster), and I
  did not check whether they are already reported.
- `feature_check.py` cannot run in this lane, because its baseline `git checkout --detach` is blocked
  by bunny-guard.
