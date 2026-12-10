FIXED

## Verdict and evidence

REAL, fixed. On the base branch the wake-pipe failure in the `MidiAlsaSeq`
constructor (`src/core/midi/MidiAlsaSeq.cpp`, was lines 215-219) only logged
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

Fix (`src/core/midi/MidiAlsaSeq.cpp:215-235`): on `pipe() == -1`, reset both
pipe descriptors to -1, stop `m_portListUpdateTimer`, disconnect the
`tempoChanged` slot (so neither timer nor tempo can touch the closed
handle), stop and free the started queue, close the sequencer handle, set
`m_queueID = -1` / `m_seqHandle = nullptr`, and clear the readable/writable
port lists before returning. The `PipeOnlyForTesting` constructor
(`MidiAlsaSeq.cpp:251`) likewise resets its descriptors on pipe failure, as
`MidiAlsaRaw` already did. No new branches were added in the constructor
(the handle is non-null and the queue id valid at that point, by the checks
above), so its complexity is unchanged; the success path (fcntl +
`start()`, lines 236-239) is untouched.

Regression test:
`MidiAlsaSeqShutdownTest::pipeCreationFailureReleasesSequencer`
(`tests/src/core/MidiAlsaSeqShutdownTest.cpp:333-360`, with the
`g_queueStopCalls` / `g_freeQueueCalls` counters added to the existing fake
`snd_seq_control_queue` / `snd_seq_free_queue` at lines 131-136). The fake
sequencer allocates no descriptors, so after `Engine::init` the test sets
the soft `RLIMIT_NOFILE` to the lowest free descriptor (helper at
`MidiAlsaSeqShutdownTest.cpp:66-74`), making the constructor's wake pipe
fail deterministically with EMFILE (restored by a scope guard). Inside the
client's scope it asserts the client is not running and that the queue was
stopped, freed and the handle closed exactly once during construction --
the old behaviour deferred all three to the destructor and fails here --
and that two `stopInput()` calls and destruction change none of the
counts. Registration: appended entries for both changed files to
`tests/upstream-modifications.txt` (tab-separated, file ends with a
newline).

## Commands and exit codes

All logs are in the run's log folder (`.../new-p14-177.r1/logs/`).

RED (test added, product code untouched):

- `cmake --build build --target MidiAlsaSeqShutdownTest -j4` (build-1.log) EXIT=0
- `ctest -R '^MidiAlsaSeqShutdownTest$' --output-on-failure` from `build/tests`
  (test-2-red.log) EXIT=8 -- `pipe failed: Too many open files`;
  `FAIL! pipeCreationFailureReleasesSequencer(), Actual (g_queueStopCalls.load()): 0,
  Expected (1): 1`, line 348; Totals: 9 passed, 1 failed. (A first ctest
  attempt from the wrong directory was refused by bunny-guard, EXIT=97,
  test-1-red.log; rerun from `build/tests` as above.)

GREEN (after the fix):

- `cmake --build build --target zene MidiAlsaSeqShutdownTest -j4` (build-2-green.log) EXIT=0
- `ctest -R '^MidiAlsaSeqShutdownTest$' --output-on-failure` from `build/tests`
  (test-3-green.log) EXIT=0 -- 1/1 passed.
- `cmake --build build --target MidiAlsaRawShutdownTest MidiOutQueueTest MidiOutTimingTest -j4`
  (build-3-family.log) EXIT=0
- `ctest -R '^(MidiAlsaSeqShutdownTest|MidiAlsaRawShutdownTest|MidiOutQueueTest|MidiOutTimingTest)$' --output-on-failure`
  from `build/tests` (test-4-family.log) EXIT=0 -- 4/4 passed.

Negative control (procedure step 4b):

- `git diff -- src/core/midi/MidiAlsaSeq.cpp > .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` EXIT=0
- `cmake --build build --target MidiAlsaSeqShutdownTest -j4` (build-4-negative.log) EXIT=0
- `ctest -R '^MidiAlsaSeqShutdownTest$' --output-on-failure` from `build/tests`
  (test-5-negative.log) EXIT=8 -- same FAIL as RED (queue-stop count 0 vs 1,
  Totals: 9 passed, 1 failed).
- `git apply .../logs/fix.patch` EXIT=0
- `cmake --build build --target zene MidiAlsaSeqShutdownTest MidiAlsaRawShutdownTest MidiOutQueueTest MidiOutTimingTest -j4`
  (build-5-reapplied.log) EXIT=0
- `ctest -R '^(MidiAlsaSeqShutdownTest|MidiAlsaRawShutdownTest|MidiOutQueueTest|MidiOutTimingTest)$' --output-on-failure`
  from `build/tests` (test-6-reapplied-green.log) EXIT=0 -- 4/4 passed.

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-177`
  (gate-1-feature.log) EXIT=0 -- PASS on fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity ("no new item in your files") and file-length; RESULT: PASS.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-177`
  before this report/commit existed (submit-1-pre.log) EXIT=1 with the
  expected pre-commit FAILs (nothing committed, dirty tree, report missing);
  rerun after committing, see the final check in the session log.

## Self-check

- The regression test FAILS with the product change reverted and PASSES
  with it: RED EXIT=8 and negative-control EXIT=8 (test-2-red.log,
  test-5-negative.log: `Actual (g_queueStopCalls.load()): 0 Expected (1)`,
  `MidiAlsaSeqShutdownTest.cpp:348`), GREEN EXIT=0 (test-3-green.log), and
  after re-applying `fix.patch` EXIT=0 for the whole 4-test family
  (test-6-reapplied-green.log). Both directions were rebuilt from source.
- The test is deterministic, with no wall-clock timing, sleeps or races:
  the seam is the test file's existing fake-sequencer executable symbols
  (`snd_seq_*` fakes, `MidiAlsaSeqShutdownTest.cpp:107-136` onward) plus
  injected descriptor exhaustion -- soft `RLIMIT_NOFILE` set to the lowest
  free fd (lines 337-344, restored by `qScopeGuard` even on a failed
  `QVERIFY`) after `Engine::init`, so the constructor's only descriptor
  allocation, the wake pipe, must fail with EMFILE. No worker thread is
  started in this path, and the fake-sequencer counters are read
  synchronously inside the client's scope. (Other slots in this file keep
  their pre-existing synchronisation; the new slot adds none.)
- The fix is at the cause and complete: the pipe-failure branch now
  releases everything acquired above it and disconnects/stops the two
  callbacks that could touch the closed handle. Callers checked:
  `AudioEngine::tryMidiClients()` (`src/core/AudioEngine.cpp:2329-2335`)
  deletes a non-running `MidiAlsaSeq` and falls through to `MidiAlsaRaw` --
  unchanged, and its destructor now finds a null handle (counts stay 1 in
  the test, so no double stop/free/close). Siblings checked: the other
  partial-startup failures in this constructor (lines 132-201) already
  free/close/null and are now matched; `MidiAlsaRaw.cpp:119-125` and
  `MidiOss.cpp:105-110` already close their device on pipe failure and
  needed no change; the `PipeOnlyForTesting` constructor
  (`MidiAlsaSeq.cpp:251`) got the same descriptor reset.
- No collateral damage: the success path is byte-for-byte the same after
  the failure branch, no project/save format or loading behaviour changes,
  and the constructor change runs only on the pipe-failure path. No new
  product limit or check was added (the `RLIMIT_NOFILE` change exists only
  inside the test and is restored); nothing new runs on the audio thread
  (construction-time cleanup only, `processOutEvent` untouched); no
  control commands were added and undo is untouched. The 4-test MIDI family
  passes (test-4-family.log, test-6-reapplied-green.log, EXIT=0).
- ALREADY-FIXED / FALSE-POSITIVE: not applicable -- the verdict is FIXED.
  The bug was present on this branch before the fix, shown by the RED /
  negative-control runs above (EXIT=8) against the base code at
  `MidiAlsaSeq.cpp:215-219`, where the handle, started queue, timer,
  tempo connection and port lists were all left live.

## Other findings

- Using a client whose construction failed in ways beyond `stopInput()` /
  destruction (e.g. creating ports on it) remains the caller's
  responsibility, exactly as for the pre-existing partial-startup failures;
  the factory contract (`isRunning()` check, `AudioEngine.cpp:2329-2335`)
  deletes such clients immediately. Not changed here.
