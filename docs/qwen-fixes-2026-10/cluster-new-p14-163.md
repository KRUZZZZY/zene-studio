ALREADY-FIXED

# new-p14-163: ALSA raw-MIDI output can be used after a device-open failure

Verdict: ALREADY-FIXED on `bugs/qwen-new-p14-163` (HEAD `34b5e30a24`), by two commits that are
ancestors of HEAD. Nothing in `src/`, `include/` or `plugins/` is changed by this job; the report is
the whole deliverable and the existing regression test already holds the behaviour.

The finding describes the code as it was before cluster new-p12-118: `sendByte()` handed
`m_output` straight to `snd_rawmidi_write()`, so a backend whose `snd_rawmidi_open()` had failed
wrote with a null handle. On this branch `sendByte()` does not touch ALSA at all, and the single
remaining `snd_rawmidi_write()` is behind an explicit `m_output == nullptr` guard.

## Evidence (file:line, read this session)

Failure state, both handles null and no worker or writer started:

- `src/core/midi/MidiAlsaRaw.cpp:97` - `snd_rawmidi_open(m_inputp, m_outputp, ...)`; on error
- `src/core/midi/MidiAlsaRaw.cpp:100-102` - `m_input = nullptr; m_output = nullptr; return;`
- `src/core/midi/MidiAlsaRaw.cpp:111-114` - the output non-blocking call is itself guarded
- `src/core/midi/MidiAlsaRaw.cpp:150-153` - `m_outputWriter.start()` only when `m_output != nullptr`

The send path, which is where the finding said the null handle was written:

- `src/core/midi/MidiAlsaRaw.cpp:245-250` - `MidiAlsaRaw::sendByte()` now only appends the byte to
  the sender thread's `thread_local` buffer (`t_outBytes`, `:80-81`); no device call, no fd, no
  allocation. Its comment names the old write as the block cluster new-p12-118 removed.
- `src/core/midi/MidiAlsaRaw.cpp:358-368` - `writePending()` starts with
  `if (m_output == nullptr) { m_outUndelivered.fetch_add(1); m_written = m_writing.length; return true; }`,
  so an undeliverable message is counted (the contract of `outputQueueOverflowCount()`,
  `include/MidiAlsaRaw.h:67-74`) instead of reaching ALSA.
- `src/core/midi/MidiAlsaRaw.cpp:371` - the only `snd_rawmidi_write()` in the file, reached only
  after that guard returned false.
- `src/core/midi/MidiAlsaRaw.cpp:159-172` - the destructor stops and joins both threads
  (`stopOutput()` `:167`), runs the bounded flush (`finishOutput()` `:168`) and only then closes the
  device (`:170`), which is what covers a client whose writer never started.

Every ALSA entry point in the file, checked one by one (`src/core/midi/MidiAlsaRaw.cpp`):
`:97` open (error checked), `:105` `:107` `:118` `:134` `:433` input side, only after a successful
open; `:113` guarded by `m_output != nullptr`; `:201` `:206` in `closeDevice()`, both guarded;
`:371` behind the guard above. `snd_rawmidi_read()` in `run()` (`:447`) is reached only when the
worker was started, which happens only after a successful open (`:155`).

History (both ancestors of HEAD, `git merge-base --is-ancestor ... HEAD` exit 0):

- `ceb84d11ac` (Q050-488) added the first guard, inside `sendByte()`
  (`if (m_output == nullptr) { return; }`), found with
  `git log -S 'm_output == nullptr' -- src/core/midi/MidiAlsaRaw.cpp`.
- `14c4ce99bb` (cluster new-p12-118) moved the write to the output writer and added the
  writer-side guard plus its counting (`git log -S 'No device (it never opened' -- ...`), and
  rewrote the failed-open test so it goes through the production entry point (point 4 of
  `docs/qwen-fixes-2026-10/cluster-new-p12-118.md`).

Regression test that holds it (already on the branch):

- `tests/src/core/MidiAlsaRawShutdownTest.cpp:342` - `failedOpenStartsNothingAndDropsOutput()`:
  injects `g_openResult = -ENOENT` into the fake `snd_rawmidi_open` (`:122`), constructs the real
  client, drives `processOutEvent(MidiNoteOn, ...)` (the production entry point a track's note
  takes), and asserts `g_writeCalls == 0`, `g_closeCalls == 0`, `g_callsOnClosedHandle == 0`.
- `tests/src/core/MidiAlsaRawShutdownTest.cpp:311-320` - `partialStartupFailureReleasesOnce()`
  (device opens, then no poll descriptors / descriptor retrieval fails): same assertions, three
  data rows.
- Registered at `tests/CMakeLists.txt:2038`, inside `if(LMMS_HAVE_ALSA)`.

## Reproduction and red/green proof

The un-fixed state was recreated by deleting the nine-line guard at
`src/core/midi/MidiAlsaRaw.cpp:360-368` (that is exactly what the finding reports), rebuilt, and the
test failed on the four cases that cover the open-failure path; restoring the guard with
`git apply logs/fix.patch` (the guard as a patch, generated with `git diff -R` over that file) brought
the suite back to green. `git status --porcelain` was empty afterwards (`STATUS_LINES=0`).

| step | command | exit |
|---|---|---|
| build (fixed HEAD) | `cd <wt> && cmake --build build --target MidiAlsaRawShutdownTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` | 0 |
| baseline, whole family | `cd build/tests && ctest -R MidiAlsaRawShutdownTest --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` | 0 |
| baseline, the test alone | `cd build/tests && ./MidiAlsaRawShutdownTest failedOpenStartsNothingAndDropsOutput > logs/test-2.log 2>&1; echo EXIT=$?` | 0 |
| save the un-fix patch | `git diff -- src/core/midi/MidiAlsaRaw.cpp > logs/unfix.patch; echo UNFIX_PATCH_EXIT=$?` | 0 |
| save the fix patch | `git diff -R -- src/core/midi/MidiAlsaRaw.cpp > logs/fix.patch; echo FIX_PATCH_EXIT=$?` | 0 |
| build (guard removed) | `cmake --build build --target MidiAlsaRawShutdownTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?` | 0 |
| RED | `cd build/tests && ctest -R MidiAlsaRawShutdownTest --output-on-failure > logs/test-3.log 2>&1; echo EXIT=$?` | 8 |
| restore the fix | `git apply logs/fix.patch; echo APPLY_EXIT=$?` | 0 |
| build (restored) | `cmake --build build --target MidiAlsaRawShutdownTest -j4 > logs/build-3.log 2>&1; echo EXIT=$?` | 0 |
| GREEN | `cd build/tests && ctest -R MidiAlsaRawShutdownTest --output-on-failure > logs/test-4.log 2>&1; echo EXIT=$?` | 0 |
| family sibling build | `cmake --build build --target MidiAlsaSeqShutdownTest -j4 > logs/build-4.log 2>&1; echo EXIT=$?` | 0 |
| family sibling run | `cd build/tests && ctest -R MidiAlsa --output-on-failure > logs/test-5.log 2>&1; echo EXIT=$?` | 0 |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 .../feature_check.py <wt> > logs/feature-check-1.log 2>&1; echo EXIT=$?` | 0 |

(`<wt>` = the worktree; `<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-163.r1/logs`.)

RED (`logs/test-3.log`): `Totals: 14 passed, 4 failed, 0 skipped` and
`100% tests passed` is absent - ctest reported `0% tests passed, 1 tests failed out of 1`. The four
failures are exactly the open-failure cases:

```
FAIL!  : MidiAlsaRawShutdownTest::partialStartupFailureReleasesOnce(no descriptors) Compared values are not the same
FAIL!  : MidiAlsaRawShutdownTest::partialStartupFailureReleasesOnce(negative count) Compared values are not the same
FAIL!  : MidiAlsaRawShutdownTest::partialStartupFailureReleasesOnce(retrieval fails) Compared values are not the same
FAIL!  : MidiAlsaRawShutdownTest::failedOpenStartsNothingAndDropsOutput() Compared values are not the same
```

GREEN (`logs/test-4.log`): `1/1 Test #745: MidiAlsaRawShutdownTest ... Passed`, exit 0.
Family (`logs/test-5.log`): `2/2` passed - `MidiAlsaRawShutdownTest` and `MidiAlsaSeqShutdownTest`.

Gates (`logs/feature-check-1.log`):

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
EXIT=0
```

## Test matrix of the area (all rows already hold on this branch)

| path | test | state |
|---|---|---|
| normal: device open, note queued and written by the writer | `audioPathQueuesOutputInsteadOfWritingIt` (test-1/test-4 green) | PASS |
| failure: open fails (`-ENOENT`) - the finding | `failedOpenStartsNothingAndDropsOutput` | PASS (RED without the guard) |
| failure: opens, then startup fails (no/failed descriptors, pipe) | `partialStartupFailureReleasesOnce` (3 rows) | PASS (RED without the guard) |
| failure: device refuses a write (`-EAGAIN`) | `fullDeviceBufferKeepsTheMessageForTheWorker`, `shutdownStillDeliversWhenTheDeviceAcceptsAgain` | PASS |
| exhaustion: device never takes anything, queue fills | `queueOverflowIsCountedAndTheAudioPathNeverBlocks`, `shutdownCountsWhatTheDeviceNeverTook` | PASS |
| reconfiguration: engine shutdown with the raw client live | `engineShutdownStopsRawInputBeforePortsAreDestroyed` | PASS |
| audio thread: no I/O, no allocation in the sink | `sendByteStaysAllocationFree` | PASS |
| platform: ALSA build only | file and test under `#ifdef LMMS_HAVE_ALSA`; registration `tests/CMakeLists.txt:2038` | n/a elsewhere |

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
There is no product change; the fix is committed on the branch. Reverting it (the guard block,
`src/core/midi/MidiAlsaRaw.cpp:360-368`, removed in the worktree) and rebuilding gives ctest
EXIT=8 with the four open-failure failures above (`logs/test-3.log`); `git apply logs/fix.patch`,
rebuild, gives EXIT=0 (`logs/test-4.log`). Both directions are recorded in the table.

**ASK: The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
values it uses).** `failedOpenStartsNothingAndDropsOutput` injects `g_openResult = -ENOENT` into the
fake `snd_rawmidi_open` (`tests/src/core/MidiAlsaRawShutdownTest.cpp:53`, `:122`), constructs the
client synchronously (no thread is started when the open fails) and drives
`processOutEvent()` on the test thread; the oracle is the fake device's counters
(`g_writeCalls`, `g_closeCalls`, `g_callsOnClosedHandle`), not a duration. No sleep, no wait, no
second thread. (The suite has timing-based sibling tests for the close bound; they are not the
oracle for this finding and they pass unchanged.)

**ASK: The fix is at the cause and complete: every caller and sibling of what you changed was
checked and stays consistent.** Nothing is changed, and the existing cause-level fix is complete on
all paths: `sendByte()` (`:245`) has no device access, the writer is started only after a successful
open (`:150-153`), the one `snd_rawmidi_write()` (`:371`) is guarded (`:360`), and the destructor
flushes and closes only after both joins (`:159-172`). Sibling backends keep the same invariant:
`MidiOss::sendByte` returns when `m_fd < 0` (`src/core/midi/MidiOss.cpp:191-196`), and
`MidiSndio::sendByte` collects into its own `thread_local` buffer and lets `processOutEvent()`
queue the whole event (`src/core/midi/MidiSndio.cpp:276-282`), so neither writes a device from the
sender. Callers of `sendByte` are the raw encoder's three-byte emitters
(`src/core/midi/MidiClient.cpp:401-426`); they reach the queue, never the device.

**ASK: No collateral damage: old projects and saved data still load as before, and any limit or check
you added does not hit other callers that legitimately exceed it.** No product, save/load, command,
undo or realtime code is touched; the diff of this job is this report. The guard's accounting feeds
`outputQueueOverflowCount()`, whose contract is unchanged (`include/MidiAlsaRaw.h:67-74`): refused
and undelivered messages are counted, and the family test
`shutdownStillDeliversWhenTheDeviceAcceptsAgain` still requires `0` for a message the device
eventually takes.

**ASK: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it.** `src/core/midi/MidiAlsaRaw.cpp:360-368` (guard), `:371` (the only write,
behind it), `:245-250` (`sendByte` no longer writes), `:97-102` (open failure nulls both handles),
plus the existing regression test `tests/src/core/MidiAlsaRawShutdownTest.cpp:342` and its red/green
run above.

## Other findings

- The finding's line number (`~102`, `sendByte`) and its description of `sendByte` writing to the
  device are older than commit `ceb84d11ac`; this is why it was reported three times with "medium"
  confidence. The line numbers in this report are the ones on HEAD.
- `MidiAlsaRaw`'s constructor reports a failed open with `printf` to stdout
  (`src/core/midi/MidiAlsaRaw.cpp:99`); it is startup code, not the audio path, so it is left alone.
