FIXED

## Verdict and evidence

REAL, fixed (product fix unchanged from round 1; the regression test's
injection was replaced in round 2, see below). On the base branch the
wake-pipe failure in the `MidiAlsaSeq` constructor
(`src/core/midi/MidiAlsaSeq.cpp`, was lines 215-219) only logged
`pipe failed` and returned. Everything acquired above it stayed live: the
sequencer handle, the started ALSA queue (`snd_seq_start_queue`, line 193),
the 1 s port-list timer (lines 209-212), the `tempoChanged` connection
(lines 203-204) and the port inventory from `updatePortList()` (line 207),
while the worker thread at the end of the constructor was never started.
Output queued on such a client had no thread to drain it, and the timer /
tempo slot could keep calling into a handle that a later destructor close
had already released once the object was held directly.

That was inconsistent with every sibling partial-startup path in the same
constructor (open/name/queue/queue-tempo/start-queue failures at lines
132-201 all free the queue, close the handle, null it and set the queue id
to -1) and with the other ALSA clients: `MidiAlsaRaw` resets its pipe
descriptors and closes its device when wake-pipe creation fails
(`src/core/midi/MidiAlsaRaw.cpp:119-125`), and `MidiOss` closes its device
when its output pipe cannot be opened (`src/core/midi/MidiOss.cpp:105-110`).
The factory already treats a non-running client as unavailable and deletes
it before trying the next backend (`src/core/AudioEngine.cpp:2329-2335`,
`tryMidiClients()` checking `isRunning()`), so the fix only has to make the
pipe-failure path release its resources like the others, with no
double-close in the destructor.

Fix (`src/core/midi/MidiAlsaSeq.cpp:215-235`, round-1 commit 7b29b0fc29):
on `pipe() == -1`, reset both pipe descriptors to -1, stop
`m_portListUpdateTimer`, disconnect the `tempoChanged` slot (so neither
timer nor tempo can touch the closed handle), stop and free the started
queue, close the sequencer handle, set `m_queueID = -1` /
`m_seqHandle = nullptr`, and clear the readable/writable port lists before
returning. The `PipeOnlyForTesting` constructor (`MidiAlsaSeq.cpp:251`)
likewise resets its descriptors on pipe failure, as `MidiAlsaRaw` already
did. No new branches were added in the constructor (the handle is non-null
and the queue id valid at that point, by the checks above), so its
complexity is unchanged; the success path (fcntl + `start()`, lines
236-239) is untouched.

Regression test:
`MidiAlsaSeqShutdownTest::pipeCreationFailureReleasesSequencer`
(`tests/src/core/MidiAlsaSeqShutdownTest.cpp:362-384`, with the
`g_queueStopCalls` / `g_freeQueueCalls` / `g_injectedPipeFailures`
counters on the existing fake sequencer entry points). Inside the client's
scope it asserts the injected failure happened exactly once, the client is
not running, and the queue was stopped, freed and the handle closed
exactly once during construction -- the old behaviour deferred all three
to the destructor and fails here -- and that two `stopInput()` calls and
destruction change none of the counts. Registration: entries for both
changed files in `tests/upstream-modifications.txt` (tab-separated, file
ends with a newline).

Round-2 test repair (reviewer: test-proves-nothing / nondeterministic):
round 1 injected the failure by lowering the process-wide soft
`RLIMIT_NOFILE`. That could deny a descriptor to an unrelated thread --
the reviewer's family run aborted in GLib ("Creating pipes for GWakeup:
Too many open files", SIGTRAP) instead of testing the cleanup. The test
now injects the failure with a thread-local seam in the same executable
fake layer the file already uses for libasound: an executable `pipe()`
definition (`MidiAlsaSeqShutdownTest.cpp:125-141`) fails with EMFILE only
when `t_failNextPipe` (`:69`) is armed on the calling thread, consuming the
arm on the first call; every other `pipe()` call on any thread forwards to
the real `pipe2` syscall (`:135-140`), so GLib/Qt wake pipes are never
denied a descriptor and no process limit is touched. The test arms the
flag on the constructing thread immediately before construction
(`:366`, cleared by a scope guard) and asserts
`g_injectedPipeFailures == 1` (`:370`), so a silently non-injecting run
cannot pass. Product code needed no change this round.

## Commands and exit codes

Round-2 logs are in the run's r2 log folder
(`.../new-p14-177.r2/logs/`).

GREEN candidate (new injection, fix present):

- `cmake --build build --target MidiAlsaSeqShutdownTest -j4` (build-1.log) EXIT=0
- `ctest -R '^MidiAlsaSeqShutdownTest$' --output-on-failure` from `build/tests`
  (test-1-green-candidate.log) EXIT=0 -- 1/1 passed.
- `./MidiAlsaSeqShutdownTest pipeCreationFailureReleasesSequencer` from
  `build/tests` (test-2-single-green.log) EXIT=0 -- PASS, with
  `MidiAlsaSeq: pipe failed: Too many open files` in the log, proving the
  injected EMFILE reached the constructor.

Negative control (procedure step 4b; the fix was committed in round 1, so
the patch is taken against its parent):

- `git diff HEAD~1 -- src/core/midi/MidiAlsaSeq.cpp > .../r2/logs/fix.patch` EXIT=0
  (HEAD was 7b29b0fc29, HEAD~1 the base 8e48d6bd35);
  `git apply -R .../r2/logs/fix.patch` EXIT=0
- `cmake --build build --target MidiAlsaSeqShutdownTest -j4` (build-2-negative.log) EXIT=0
- `ctest -R '^MidiAlsaSeqShutdownTest$' --output-on-failure` from `build/tests`
  (test-3-negative.log) EXIT=8 -- `pipe failed: Too many open files`, then
  `FAIL! pipeCreationFailureReleasesSequencer(), Actual
  (g_queueStopCalls.load()): 0, Expected (1): 1`, line 372; Totals:
  9 passed, 1 failed. No GLib/GWakeup abort; the other slots all pass.
- `git apply .../r2/logs/fix.patch` EXIT=0 (tree back to the round-1
  committed product code; `git diff HEAD` then shows only the test file)
- `cmake --build build --target zene MidiAlsaSeqShutdownTest MidiAlsaRawShutdownTest MidiOutQueueTest MidiOutTimingTest -j4`
  (build-3-reapplied.log) EXIT=0
- `ctest -R '^(MidiAlsaSeqShutdownTest|MidiAlsaRawShutdownTest|MidiOutQueueTest|MidiOutTimingTest)$' --output-on-failure`
  from `build/tests` (test-4-family-1.log) EXIT=0 -- 4/4 passed. Repeated
  twice more with the same command (test-5-family-2.log, test-6-family-3.log)
  EXIT=0 each -- three consecutive family passes, no GWakeup abort.

Round 1 (superseded test injection; product fix and its RED/GREEN evidence
already recorded there): RED EXIT=8 and negative control EXIT=8 at the
same queue-stop assertion, GREEN EXIT=0, feature gate EXIT=0. The r2 logs
above replace that injection evidence.

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-177`
  (gate-1-feature.log) EXIT=0 -- PASS on fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity ("no new item in your files") and file-length; RESULT: PASS
  (5 changed files vs base 8e48d6bd3).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-177`
  run after committing this round's changes; its log is in this round's r2
  log folder and was checked for RESULT: PASS - submit before finishing.

## Self-check

- The regression test FAILS with the product change reverted and PASSES
  with it: negative control EXIT=8 (test-3-negative.log:
  `Actual (g_queueStopCalls.load()): 0 Expected (1)`,
  `MidiAlsaSeqShutdownTest.cpp:372`), GREEN EXIT=0 (test-1-green-candidate.log)
  and EXIT=0 for the whole 4-test family three times after re-applying
  `fix.patch` (test-4-family-1.log, test-5-family-2.log,
  test-6-family-3.log). Both directions were rebuilt from source.
- The test is deterministic, with no wall-clock timing, sleeps, races or
  process-wide state: the seam is the test file's existing executable-fake
  layer -- a thread-local arm (`t_failNextPipe`,
  `MidiAlsaSeqShutdownTest.cpp:69`) consumed by the first `pipe()` call on
  the constructing thread only (`:125-141`), with EMFILE and descriptor
  reset injected there and an assertion that exactly one failure was
  injected (`:370`). All other threads' `pipe()` calls forward to the real
  `pipe2` syscall, so GLib GWakeup / Qt dispatcher pipes cannot be denied
  descriptors -- the round-1 RLIMIT_NOFILE approach, which caused exactly
  that abort in review, is gone. Counters are read synchronously inside
  the client's scope; no worker thread is started in this path.
- The fix is at the cause and complete: the pipe-failure branch releases
  everything acquired above it and disconnects/stops the two callbacks
  that could touch the closed handle. Callers checked:
  `AudioEngine::tryMidiClients()` (`src/core/AudioEngine.cpp:2329-2335`)
  deletes a non-running `MidiAlsaSeq` and falls through to `MidiAlsaRaw` --
  unchanged, and its destructor now finds a null handle (counts stay 1 in
  the test, so no double stop/free/close). Siblings checked: the other
  partial-startup failures in this constructor (lines 132-201) already
  free/close/null and are now matched; `MidiAlsaRaw.cpp:119-125` and
  `MidiOss.cpp:105-110` already close their device on pipe failure and
  needed no change; the `PipeOnlyForTesting` constructor
  (`MidiAlsaSeq.cpp:251`) got the same descriptor reset.
- No collateral damage: the success path is unchanged after the failure
  branch, no project/save format or loading behaviour changes, and the
  constructor change runs only on the pipe-failure path. No new product
  limit or check was added (the injected EMFILE exists only inside the
  test's pipe() fake, scoped to one thread's next call); nothing new runs
  on the audio thread (construction-time cleanup only, `processOutEvent`
  untouched); no control commands were added and undo is untouched. The
  4-test MIDI family passes three consecutive runs (EXIT=0 each).
- ALREADY-FIXED / FALSE-POSITIVE: not applicable -- the verdict is FIXED.
  The bug was present on the base branch before the fix, shown by the
  negative-control run above (EXIT=8) against the base code at
  `MidiAlsaSeq.cpp:215-219`, where the handle, started queue, timer,
  tempo connection and port lists were all left live.

## Other findings

- Using a client whose construction failed in ways beyond `stopInput()` /
  destruction (e.g. creating ports on it) remains the caller's
  responsibility, exactly as for the pre-existing partial-startup failures;
  the factory contract (`isRunning()` check, `AudioEngine.cpp:2329-2335`)
  deletes such clients immediately. Not changed here.
