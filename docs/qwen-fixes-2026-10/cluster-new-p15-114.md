FIXED

# Cluster new-p15-114: queued MIDI output can use a removed or reused ALSA port ID

## Verdict evidence

**REAL, fixed.** `MidiAlsaSeq::processQueuedOutEvent` read the source port ID under
`m_seqMutex`, dropped the lock, built the `snd_seq_event_t`, and only then re-acquired
the mutex for `snd_seq_event_output` — while `removePort()` and `applyPortMode()` delete
that ALSA port under the same mutex. A removal in the gap frees the ID (the event then
goes to a dead port) and ALSA may hand the ID to another port (the event then leaves
from the wrong port).

- Finding location, historical `src/core/midi/MidiAlsaSeq.cpp:310`: today the function
  is at `:450`.
- Lookup (lock released at the closing brace): `src/core/midi/MidiAlsaSeq.cpp:461-468`
  (pre-fix) — `QMutexLocker locker( &m_seqMutex ); ... sourcePort = ...; }` followed by
  `if( sourcePort < 0 ) { return; }` outside the lock.
- Submission (lock re-acquired): `src/core/midi/MidiAlsaSeq.cpp:591-600` (pre-fix).
- Deletion under the same mutex: `removePort()` `src/core/midi/MidiAlsaSeq.cpp:731-753`
  (`snd_seq_delete_simple_port` at `:743`, locked at `:735`) and `applyPortMode()`
  `:689-694` (locked at `:614`).
- The ID is a raw port number set on the event by macro:
  `/usr/include/alsa/seqmid.h:124-125` (`snd_seq_ev_set_source`).
- Audio-thread path unaffected by construction: `processOutEvent` /
  `processOutEventAt` only enqueue (`src/core/midi/MidiAlsaSeq.cpp:341-392`); all ALSA
  calls run on the sequencer thread or, after `stopInput()`, the stopping thread.

## Fix

`processQueuedOutEvent` now holds `m_seqMutex` from the lookup through
`snd_seq_event_output` (`src/core/midi/MidiAlsaSeq.cpp:461-480`, submission at `:603-612`),
plus a test-only seam (`include/MidiAlsaSeq.h:88-95`, `:267-276`; called at
`src/core/midi/MidiAlsaSeq.cpp:475-480` under `LMMS_TESTING` only) that lets a test hold
the lookup-to-submit window open deterministically. Every caller of the function goes
through the same lock: the worker drain (`:939`, `:945`), `drainOutQueue()` (`:311-319`,
called from `~MidiAlsaSeq:249`, `applyPortMode:624`, `removePort:745` only after the
worker is joined, so no second consumer can interleave). The only other
`snd_seq_event_output` user of a mapped port ID is this function; `removePort` and
`applyPortMode` are the only port deleters, both under `m_seqMutex`, so the submission
and the deletion are now serialized and the stale-ID window is closed.

The lock is held a little longer (event building), on the sequencer/stopping thread
only — never on the audio thread, which still only enqueues (`:341-392` unchanged).

## Regression test

New `tests/src/core/MidiAlsaSeqPortReuseTest.cpp` (fake ALSA sequencer interposed as in
`MidiOutTimingTest`; port IDs are recycled smallest-free, and submission from a dead
port fails as the kernel would):

- `queuedEventIsNotSentFromAReusedPortId` — port removed in the window, ID reused by a
  second port: without the fix the stale event is submitted from the reused port
  (test FAILs: event recorded); with the fix the removal serializes after the
  submission from the live port (PASS). Deterministic: the seam reports whether the
  sequencer mutex was free in the window (`tryLock` on the worker thread) and holds the
  window open for the removal; no sleeps, no wall-clock assertions (timeouts are
  fail-instead-of-hang bounds only).
- `queuedEventIsNotSubmittedToADeletedPort` — sibling without reuse: without the fix
  the submission errors `ENOENT` (FAIL); with the fix it never happens (PASS).
- `queuedEventIsSentFromItsOwnPort` — normal path control: passes with and without
  the fix.

Registered in `tests/CMakeLists.txt:2186-2190` (ALSA-gated beside
`MidiAlsaSeqShutdownTest`), `tests/fork-sources.txt:73-76` (header note) and `:832`
(entry), `tests/all-sources.txt:3151`; ledger entry added to
`tests/upstream-modifications.txt` (`src/core/midi/MidiAlsaSeq.cpp` Q050-488 line).

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-114.r1/logs/`.
Builds run from the worktree; ctest from `build/tests`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target MidiAlsaSeqPortReuseTest -j4` (before CMake re-read the new CMakeLists; no such target yet) | 2 | `build-1-red.log` |
| 2 | `cmake -S . -B build` | 97 (refused: parent owns configure) | `configure-1.log` |
| 3 | `cmake --build build --target zene -j4` (re-reads CMakeLists, registers the new test) | 0 | `build-2-zene.log` |
| 4 | `cmake --build build --target MidiAlsaSeqPortReuseTest -j4` (first compile of the test: 2 errors — missing `AudioEngine.h`, `QVERIFY`/`QCOMPARE` in a value-returning helper; fixed in the test) | 2, then 0 at step 5 | `build-3-test.log`, `build-4-test.log`, `build-5-test.log` |
| 5 | GREEN, fix in place: `ctest -R '^MidiAlsaSeqPortReuseTest$' --output-on-failure` | 0 (1/1, 0.74 s) | `test-1-green.log` |
| 6 | `git diff -- src/core/midi/MidiAlsaSeq.cpp include/MidiAlsaSeq.h > .../logs/fix.patch` | 0 | `fix.patch` |
| 7 | `git apply -R .../logs/fix.patch` | 0 | — |
| 8 | `cmake --build build --target MidiAlsaSeqPortReuseTest -j4` (full revert also removes the seam the test compiles against: `setAfterPortLookupHookForTesting` missing) | 2 | `build-6-red-nofix.log` |
| 9 | `git apply .../logs/fix.patch`, then revert only the locking hunk, keeping the seam | 0 | — |
| 10 | RED (seam present, fix absent): build | 0 | `build-7-red-seamonly.log` |
| 11 | RED: `ctest -R '^MidiAlsaSeqPortReuseTest$' --output-on-failure` | **8**: `queuedEventIsNotSentFromAReusedPortId` FAIL (`takeFakeEvents().empty()` false — sent from the reused ID), `queuedEventIsNotSubmittedToADeletedPort` FAIL (`fakeOutputErrors()`: 1, `cannot queue outbound MIDI event: No such file or directory`), control PASS | `test-2-red.log` |
| 12 | Restore the locking hunk (tree matches `fix.patch` byte-for-byte, verified by `diff`) | 0 | `fix2.patch` |
| 13 | GREEN family build: `cmake --build build --target zene MidiAlsaSeqPortReuseTest MidiOutTimingTest MidiAlsaSeqShutdownTest MidiOutQueueTest MidiClockCaptureOutputTest -j4` | 0 | `build-8-green-family.log` |
| 14 | GREEN family: `ctest -R '^(MidiAlsaSeqPortReuseTest\|MidiOutTimingTest\|MidiAlsaSeqShutdownTest\|MidiOutQueueTest\|MidiClockCaptureOutputTest)$' --output-on-failure` | 0 (5/5) | `test-3-green-family.log` |
| 15 | `FEATURE_CHECK_LOG_DIR=.../logs python3 .../feature_check.py <worktree>` (first run: fork-sources/all-sources FAIL because the new file was untracked, so `git ls-files` did not derive it; staged it with `git add tests/src/core/MidiAlsaSeqPortReuseTest.cpp`, EXIT=0) | 1, then **0** | `gates-1.log`, `gates-2.log` |

Gates (final, `gates-2.log`): PASS fork-sources, PASS all-sources-reproduce, PASS
no-upstream-regression, PASS check-namespace, PASS no-tautology, PASS doc-figures,
PASS complexity (no new item in changed files), PASS file-length (no new item in
changed files); RESULT: PASS.

## Self-check

1. **Regression test FAILS without the fix, PASSES with it.** Step 11 (EXIT=8,
   `test-2-red.log`): reuse test FAILs on the recorded event from the reused ID,
   deleted-port test FAILs with `ENOENT`; both PASS at steps 5/14 (`test-1-green.log`,
   `test-3-green-family.log`, EXIT=0). A full revert cannot compile (step 8, EXIT=2)
   because the seam is part of the product change, so the RED proof reverts only the
   locking hunk and keeps the seam — the smallest behavioural difference that can
   compile, and exactly the behaviour under test.
2. **Deterministic.** The seam parks the worker between lookup and submission; the
   hook reports the mutex state exactly (`tryLock` outcome) and holds the window open
   on a condition variable. No sleeps or races; the 15 s waits are
   fail-instead-of-hang bounds, not timing assertions.
3. **Fix at the cause, complete.** The lock now spans lookup→submission in the one
   function that submits; both deleters (`removePort`, `applyPortMode` mode-change
   deletion) already take the same mutex, so no other path can free/reuse the ID
   mid-submission. All callers (`run` drain ×2, `drainOutQueue` from destructor /
   `applyPortMode` / `removePort` after the join) go through the one function.
4. **No collateral damage.** No saved-data or project format change; events sent with
   no concurrent removal behave identically (control test + `MidiOutTimingTest` +
   `MidiOutQueueTest` + `MidiClockCaptureOutputTest` all PASS, step 14). No new limit
   or check rejects anything; a port already gone at lookup is dropped exactly as
   before.
5. **Realtime / undo / commands.** Nothing added on the audio thread: the enqueue path
   (`processOutEvent`/`processOutEventAt`/`enqueueOutEvent`) is untouched; the longer
   lock hold is on the sequencer/stopping thread only. No command added, no undo
   surface touched.
6. **Verdict evidence.** REAL is backed by the pre-fix code cited above (`:461-468`
   lookup scope ending before `:591` re-lock, deleters at `:735`/`:743` and
   `:614`/`:689-694`) and by the RED run (step 11), which reproduces both halves of
   the finding (loss to a dead port, send from a reused port) through the real worker.

## Other findings

- `src/core/midi/MidiAlsaSeq.cpp:775-810` (`subscribeReadablePort`) and `:816-860`
  (`subscribeWritablePort`) read `m_portIDs` before taking `m_seqMutex` (lines 775,
  820-828) and then index it again under the lock; a concurrent `removePort` could
  erase the entry between the check and the locked use. Same shape as this bug, on
  the subscribe path. Noticed while checking siblings; not fixed here (separate unit).
- TSan was not run (does not run on this box). The race is reasoned from the mutex
  contract and proven by the deterministic interleaving test, not by a sanitizer.
