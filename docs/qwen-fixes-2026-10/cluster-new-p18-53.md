FIXED

# cluster new-p18-53: Clock source lookup uses the ALSA handle outside its mutex

## Verdict evidence

REAL on this branch. `MidiAlsaSeq::run()` resolved a clock pulse's sender with
`clockSenderName( m_seqHandle, ev->source )` after the mutex-scoped
`snd_seq_event_input` had released `m_seqMutex`, while every other user of the
shared handle (event input, `updatePortList()`, `applyPortMode()`,
`applyPortName()`, `removePort()`, both subscribe methods, `changeQueueTempo()`,
output) serializes on that mutex. `clockSenderName` reaches
`snd_seq_get_any_port_info` / `snd_seq_get_any_client_info` on `m_seqHandle`
through the file-local `portName( snd_seq_t*, const snd_seq_addr_t* )` helper, so a
clock pulse arriving while the port list was being refreshed or a port changed
raced those ALSA calls on the handle.

## Fix

- `src/core/midi/MidiAlsaSeq.cpp:984-999` (`run()`): the clock sender name is now
  resolved inside a `QMutexLocker( &m_seqMutex )` scope and the lock is released
  before `MidiClock::handleInputMessage`, preserving the existing consume-then-
  dispatch contract (dispatch may re-enter port management; see the batch comment
  at the top of the input loop).
- Sibling with the same helper and handle, found by auditing every
  `m_seqHandle` use in the file: `src/core/midi/MidiAlsaSeq.cpp:717-728`
  (`sourcePortName()`) called `portName( m_seqHandle, addr )` unlocked. It now
  locks `m_seqMutex` the same way.
- `include/MidiAlsaSeq.h:210`: `m_seqMutex` is `mutable` so the const
  `sourcePortName()` can lock it (no ABI/API change beyond that).
- Same function, same pattern: the poll-descriptor setup at the top of `run()`
  (`src/core/midi/MidiAlsaSeq.cpp:886-897`) queried the handle unlocked; it now
  takes the same mutex. Constructor uses are single-threaded before `start()`,
  and the destructor joins the worker before closing under the mutex, so those
  were left unchanged. The `clockSenderName` doc comment
  (`src/core/midi/MidiAlsaSeq.cpp:835`) now states the lock contract.
- Registration: entries added to `tests/upstream-modifications.txt` for
  `include/MidiAlsaSeq.h` and `src/core/midi/MidiAlsaSeq.cpp`.

No behaviour changes outside the locking: resolved names, the per-sender cache,
clock dispatch, and all other handle users are byte-for-byte the same logic.
Nothing was added to the audio thread (`run()` is the sequencer worker;
`sourcePortName()`'s only caller is the GUI's ControllerConnectionDialog), no
control command was added, and no saved data is involved.

## Regression test

Added to `tests/src/core/MidiAlsaSeqShutdownTest.cpp` (the existing fake-ALSA
harness for `MidiAlsaSeq`; no new file, no registration change):

- `clockSenderLookupRunsUnderTheSequencerMutex` (`:461`): queues one
  `SND_SEQ_EVENT_CLOCK` event; the fake `snd_seq_get_any_port_info` (`:207`)
  probes `seqMutexForTesting().tryLock()` from inside the lookup - acquisition
  succeeds only if the lookup ran unlocked - and counts it. A semaphore releases
  the test when the lookup happens. No contender timing, sleep, or race: the
  mutex state is read synchronously inside the call under test.
- `sourcePortNameLookupRunsUnderTheSequencerMutex` (`:479`): same probe through
  the sibling path, and pins the resolved name `77:3 ClockClient:ClockSrc`.

All ALSA entry points are faked in-process; no `/dev/snd/seq` is needed. Local
TSan does not run on this box (per the job rules); the race is instead proved by
the in-call mutex probe.

## Commands run (logs in the run's log folder)

| # | Command | EXIT | Log |
|---|---------|------|-----|
| 1 | `cmake --build build --target MidiAlsaSeqShutdownTest -j4` (RED build, test only) | 0 | `build-1-red.log` |
| 2 | `ctest -R '^MidiAlsaSeqShutdownTest$' --output-on-failure` from `build/tests` (RED) | 8 | `test-1-red.log` - both new slots FAIL: `g_unlockedLookups` actual 1, expected 0; the other 9 tests pass |
| 3 | `cmake --build build --target zene MidiAlsaSeqShutdownTest MidiClockSourceTest MidiClockTest MidiOutQueueTest -j4` | 0 | `build-2-green.log` |
| 4 | `ctest -R '^(MidiAlsaSeqShutdownTest\|MidiClockSourceTest\|MidiClockTest\|MidiOutQueueTest)$' --output-on-failure` from `build/tests` | 0 | `test-2-green.log` - 4/4 passed |
| 5 | `git diff -- src/core/midi/MidiAlsaSeq.cpp include/MidiAlsaSeq.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | (console) |
| 6 | `cmake --build build --target MidiAlsaSeqShutdownTest -j4` (product reverted) | 0 | `build-3-reverted.log` |
| 7 | `ctest -R '^MidiAlsaSeqShutdownTest$' --output-on-failure` from `build/tests` (product reverted) | 8 | `test-3-reverted.log` - both new slots FAIL with actual 1, expected 0 |
| 8 | `git apply .../logs/fix.patch` | 0 | (console) |
| 9 | `cmake --build build --target zene MidiAlsaSeqShutdownTest -j4` | 0 | `build-4-reapplied.log` |
| 10 | `ctest -R '^MidiAlsaSeqShutdownTest$' --output-on-failure` from `build/tests` | 0 | `test-4-reapplied.log` |
| 11 | `ctest -R '^MidiAlsaSeqShutdownTest$' --repeat until-fail:5` from `build/tests` | 0 | `test-6-repeat5.log` - 5/5 passed |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` - PASS on every row (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p18-53` (before the commit existed) | 1 | `submit-1.log` - FAILs were only "nothing committed / missing report / uncommitted tests", expected pre-commit; re-run after committing the fix |

## Self-check

- **Regression test fails without the fix and passes with it (exit codes).**
  Without the product change: commands 2 and 7 above, EXIT=8, both new slots
  report `g_unlockedLookups` actual 1 vs expected 0
  (`test-1-red.log`, `test-3-reverted.log`). With it: commands 4, 10, 11,
  EXIT=0 (`test-2-green.log` 4/4 family, `test-4-reapplied.log`,
  `test-6-repeat5.log` 5/5 repeats). The 4b revert/reapply cycle used
  `fix.patch` containing only the two product files (commands 5-9).
- **Deterministic: no wall-clock timing, sleeps or races.** The seam is the
  fake-ALSA probe in `snd_seq_get_any_port_info`
  (`tests/src/core/MidiAlsaSeqShutdownTest.cpp:207`): from inside the lookup
  itself it calls `tryLock()` on the sequencer mutex (via the existing
  `seqMutexForTesting()` seam, `include/MidiAlsaSeq.h:79`). `tryLock` succeeds
  iff no thread holds the mutex at that instant, so the assertion reads the
  held-state synchronously at the call site; a `QSemaphore` (`g_lookupDone`)
  signals completion with a 5 s guard timeout identical in shape to the
  harness's existing `entered.tryAcquire(1, 5000)` pattern. Injected values:
  the clock event is built in-test (client 77, port 3) and delivered through
  the harness pipe. The test never holds the mutex itself and never waits for
  a contender.
- **Fix at the cause, every caller and sibling checked.** Audited every
  `m_seqHandle` use in `src/core/midi/MidiAlsaSeq.cpp`: constructor (before
  `start()`, single-threaded), destructor (joins the worker first, then locks),
  output (already locked at `snd_seq_event_output`), `applyPortMode`,
  `applyPortName`, `removePort`, both subscribe methods, `changeQueueTempo`,
  `updatePortList`, and the worker's own event input - all already under
  `m_seqMutex`. The three unlocked sites were the finding's clock lookup
  (fixed at `:993-994`), its sibling `sourcePortName()` through the same
  `portName()` helper (fixed at `:724`, header `mutable` at
  `include/MidiAlsaSeq.h:210`), and the poll-descriptor setup in the same
  `run()` (fixed at `:893-896`). `clockSenderName`'s only caller is `run()`;
  the lock is released before the `MidiClock` dispatch so the
  re-entering-dispatch contract is unchanged. Both new test slots cover the
  two `portName()` callers.
- **No collateral damage.** No limit or check was added; no file format,
  project, or saved data is touched (MIDI backend threading only). Resolved
  sender names are unchanged - pinned by
  `sourcePortNameLookupRunsUnderTheSequencerMutex` (`77:3 ClockClient:ClockSrc`)
  and by `MidiClockSourceTest` still passing in command 4, which filters the
  follower on exactly that vocabulary. The mutex was already the serialization
  point for event input in the same loop, so clock dispatch gains no new
  class of delay; the audio thread is untouched (no new lock, allocation, or
  log on any audio path), no command was added, and undo is not involved.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
  FIXED and the bug was reproduced on this branch before the change
  (commands 1-2).

## Other findings

None noticed beyond the audited-and-fixed sibling sites above.
