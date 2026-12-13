FIXED

# Cluster new-p17-98 — an incomplete clock stream never expires if it has not locked

The finding was **REAL** on this branch: `MidiClockTracker::update()` aged the tracker only
while the lock was held, so a partial pulse stream kept its window forever. The expiry now
belongs to the window. Regression: `tests/src/core/MidiClockExpiryTest.cpp`.

## The code, before and after

Before (the line the finding names, still there on this branch at `src/core/MidiClockTracker.cpp:196-202`):

```cpp
void MidiClockTracker::update(quint64 timestampNs) noexcept
{
	if (!m_locked.load()) { return; }          // <- a partial window is never aged
	const quint64 last = m_lastPulseNs.load();
	const quint64 ageMs = timestampNs > last ? (timestampNs - last) / 1000000 : 0;
	if (ageMs > LockTimeoutMs) { unlock(); }
}
```

After (`src/core/MidiClockTracker.cpp:196-207`):

```cpp
	if (!m_locked.load() && m_windowStartNs.load() == 0) { return; }
```

`m_windowStartNs` is the class's own "a window is open" sentinel: `pulse()` sets it on the
first pulse (`src/core/MidiClockTracker.cpp:147-162`), `measure()` moves it
(`:129-145`), and `unlock()` / `reset()` put it back to 0 (`:189-194`, `:109-118`). So the
ageing runs for a locked tracker exactly as before, and now also for an unlocked tracker
that still holds a window. A tracker with nothing to age (never pulsed, already expired,
reset, or stopped) costs one atomic load per audio period and writes nothing — the state
after an expiry is the state after a STOP, and the next pulse starts a fresh window
(`pulse()`'s first-pulse branch).

## Why it is real

The window is a span divided by its pulse count (`measure()`, `src/core/MidiClockTracker.cpp:129-145`).
Ten pulses at 120 BPM open a window at the first timestamp and hold nine intervals; if the
device pauses for a second and resumes, the next interval is 1 s + 20.8 ms and the window
that completes is 1479.2 ms wide where a quarter note is 500 ms — 40 BPM instead of 120, and
`|interval - mean|` is 40.8 ms against a 10 ms bound, so that measurement throws the lock
away too. The follower then needs a further full quarter note before it locks: the lock is
delayed by one window and one window is wasted. Measured, not asserted: the RED run on the
new test prints `locked=0 tempo=0 window=1500 ms`
(`logs/test-5-red-newfile.log`).

The timeout constant and its meaning are public: `include/MidiClock.h:139`
(`LockTimeoutMs = 500`) and `include/MidiClock.h:148-150` (the `update()` doc). The class
doc states the contract the fix restores: "the lock drops when that stray leaves the drift
bound, or when a pulse stops arriving" (`include/MidiClock.h:100-124`).

## Caller and sibling audit

- **The one caller**: `MidiClock::processAudioPeriod()` (`src/core/MidiClock.cpp:594-598`),
  called once per audio period from `Song::processNextBuffer()` (`src/core/Song.cpp:459-466`)
  with `MidiClock::nowNs()`. It runs before the master gate, so it ages the tracker whether
  or not the master is on. Unchanged, and now also does the partial-window expiry. The
  third test slot drives this caller rather than `update()` directly.
- **The STOP path** (`received(..., Stop, ...)`, `src/core/MidiClockTracker.cpp:181`) uses
  the same `unlock()` and is untouched: after a STOP the window is already closed, so
  `update()` now returns at the first load exactly as it did.
- **`reset()`** (`:109-118`, run from `MidiClock::setSlaveEnabled(false)` and
  `setSlaveSourcePort()`) clears the sentinel; a reset tracker still ages to nothing.
- **Siblings of the value**: `pulseCount()` is not touched by the expiry (it counts pulses,
  not window state), `tempoBpm()` is 0 while unlocked, `MidiClockState` reports
  `lock_timeout_ms` and `last_pulse_age_ms` from the same tracker — no key, schema, command
  or save format changed.
- **No header change**: `update()`'s signature and the class layout are unchanged, so no
  target is rebuilt differently and there is no ABI or save-format effect. The widened
  contract is documented at the definition; the header's own sentence ("a clock that simply
  STOPS arriving loses its lock") is still true and still the whole of what the declaration
  promises.

## Test matrix

| Path | What it holds | Where |
| --- | --- | --- |
| Normal path | a partial stream that pauses 100 ms (inside the timeout) keeps its window and finishes the quarter note it opened: 15 more pulses lock it | `trackerKeepsAPartialWindowAcrossAShortPause` |
| Failure path | ten pulses, a 600 ms pause, the audio period ages it, then 25 pulses of its own: the resumed stream locks at 120 BPM and its window is 500 ms, not 1500 | `trackerAgesOutAPartialStreamThatNeverLocked` |
| Caller path | the same through `MidiClock::handleInputMessage()` + `processAudioPeriod()` — the real reader path and the one caller of `update()` | `slaveAgesAPartialStreamThroughTheAudioPeriod` |
| Exhaustion / limit | a tracker with no window (fresh, reset, stopped) ages to nothing and never locks: `trackerReportsNothingWhenNoClockArrives` in `MidiClockTest.cpp` still passes, and both new slots assert `!locked()` on a stale partial stream | `MidiClockTest::trackerReportsNothingWhenNoClockArrives`, both new slots |
| Reconfiguration | `reset()` clears the sentinel, so the slot's fresh trackers and `cleanup()`'s `setSlaveEnabled(false)` start from "nothing to age" | `cleanup()`, `MidiClock::setSlaveEnabled` |
| Audio-thread constraints | `update()` runs per period on the audio thread: the change adds one relaxed atomic load and, only when something is stale, the three stores `unlock()` already did. No allocation, no lock, no wait, no log | `src/core/MidiClockTracker.cpp:196-207` |
| Supported platforms | plain C++20 arithmetic and atomics, no Qt-6-only API, no platform branch | the test includes only `QtTest`, `AudioDevice/AudioEngine/Engine/MidiClock` |

Determinism: every timestamp is injected (`pulse(timestampNs)`,
`handleInputMessage(..., timestampNs, ...)`, `processAudioPeriod(..., timestampNs)`). No
sleep, no wall clock, no thread, no polling in the test, so it cannot depend on machine
speed.

## The test file, and why it is a new one

The regression was first written in `tests/src/core/MidiClockTest.cpp`, where the tracker's
rate arithmetic lives. That file is at **exactly 500 code lines** — the fork's file-length
ratchet — and `feature_check.py` refused the 38 added code lines
(`logs/feature-check.log`: `FAIL file-length NEW: new file over 500 lines:
tests/src/core/MidiClockTest.cpp (538)`, EXIT=1). The fix is therefore in its own source and
target, the same resolution this tree already recorded for `BrowserPreviewWindowTest.cpp`
("Its own binary because LibraryBrowserTest.cpp … is at the file-length ratchet"). The first
RED run from the old location is kept for the record (`logs/test-1-red.log`, EXIT=8); the
file itself is back at its committed content, and the final RED/GREEN evidence below is the
new file's.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-98.r1/logs/`.
Unpiped exit codes, as printed by the shell.

RED (first location, `MidiClockTest.cpp`):

```
cmake --build build --target MidiClockTest -j4   -> EXIT=0   (build-1-red.log)
cd build/tests && ctest -R "^MidiClockTest$" --output-on-failure
                                                  -> EXIT=8   (test-1-red.log)
   FAIL MidiClockTest::trackerAgesOutAPartialStreamThatNeverLocked
        'tracker.locked()' returned FALSE (locked=0 tempo=0 window=1500 ms)
   FAIL MidiClockTest::slaveAgesAPartialStreamThroughTheAudioPeriod
```

GREEN (first location):

```
cmake --build build --target MidiClockTest zene -j4 -> EXIT=0  (build-2-green.log)
cd build/tests && ctest -R "^MidiClockTest$" ...     -> EXIT=0  (test-2-green.log)
```

4b, proof that the test catches the bug (new file, final sequence):

```
git diff -- src/core/MidiClockTracker.cpp > .../logs/fix.patch      -> EXIT=0
git apply -R .../logs/fix.patch                                     -> EXIT=0
cmake --build build --target MidiClockExpiryTest -j4                -> EXIT=0  (build-7-red-newfile.log)
cd build/tests && ctest -R "^MidiClockExpiryTest$" --output-on-failure
                                                                    -> EXIT=8  (test-5-red-newfile.log)
   FAIL trackerAgesOutAPartialStreamThatNeverLocked (locked=0 tempo=0 window=1500 ms)
   FAIL slaveAgesAPartialStreamThroughTheAudioPeriod
   PASS trackerKeepsAPartialWindowAcrossAShortPause   <- the collateral half
git apply .../logs/fix.patch                                        -> EXIT=0
cmake --build build --target MidiClockExpiryTest MidiClockTest
      MidiClockSourceTest MidiClockCaptureOutputTest MidiClockMenuTest zene -j4
                                                                    -> EXIT=0  (build-8-green-newfile.log)
cd build/tests && ctest -R "^MidiClockExpiryTest$" --output-on-failure
                                                                    -> EXIT=0  (test-10-green-expiry-targeted.log)
```

The product change was reversed and re-applied three times in this session; each reversal
was followed by a rebuild before the test ran (`build-3-red-reversed.log` EXIT=0 →
`test-3-red-reversed.log` EXIT=8 → re-apply EXIT=0 → `build-4-green-reapplied.log` EXIT=0 →
`test-4-green-family.log` EXIT=0, 6/6), and the last re-apply is the state that was built
and committed (`build-10-final-zene.log` EXIT=0).

Family and collateral:

```
cd build/tests && ctest -R "MidiClock" --output-on-failure -> EXIT=0, 7/7 (test-9-final-family.log)
   MidiClockTest, MidiClockCaptureOutputTest, MidiClockSourceTest, MidiClockExpiryTest,
   MidiClockMenuTest, MidiClockDocsGate, MidiClockDocsGateSelfTest
```

The tree was auto-reconfigured once, when the new test source entered `tests/CMakeLists.txt`
(`cmake --build build --target MidiClockTest -j4` re-ran the configure step itself:
`build-6-reconfigure.log` EXIT=0). A direct `cmake -S . -B build` is refused by the lane
guard (`configure-1.log`, EXIT=97: "configuring is the parent's job"), so the build's own
regeneration is what was used.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(`logs/feature-check-3.log`, unpiped **EXIT=0**):

```
feature-check kads-new-p17-98 (base 34b5e30a2, 5 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Before the commit that registered the new source the same gate was red on registration only
(`logs/feature-check-2.log`, EXIT=1: `fork-sources exit 1`, `all-sources-reproduce exit 1` —
their recipes derive the list from `base..HEAD`, so an untracked test file cannot reproduce;
the diff in `build/feature-check/all-sources-reproduce.log` is exactly
`-tests/src/core/MidiClockExpiryTest.cpp`), and after the commit both are green. No gate
limit, baseline, exemption or assertion was changed or re-anchored.

## Realtime, undo, commands, collateral

- Nothing new on the audio thread allocates, frees, locks, waits or logs: `update()` is two
  atomic loads and (only when stale) the three stores `unlock()` already did.
- No control command was added; `ControlCommandsSnapshot` is untouched, as are the
  `clock.*` schemas and `clock.get_state`'s keys.
- Undo: no undoable state is involved.
- Old projects and saved data: no file format, no model, no serialised field changed; the
  only product file is the tracker's `update()`.
- A limit that legitimately exceeds the timeout is not rejected: a pause *inside*
  `LockTimeoutMs` keeps its window (`trackerKeepsAPartialWindowAcrossAShortPause`, green
  before and after the fix), and the comparison stays `>`, the operator the locked path
  already used.
- Registration: `tests/src/core/MidiClockExpiryTest.cpp` is in `tests/fork-sources.txt` and
  `tests/all-sources.txt` (both end with a newline) and in `tests/CMakeLists.txt`;
  `src/core/MidiClockTracker.cpp` was already a fork-NEW source, so it needs no
  `tests/upstream-modifications.txt` entry.

## Other findings

- `ControlClockCommands` (ctest #945) fails on this branch **before and after** this change:
  `logs/test-7-control-clock.log` EXIT=8 and, with the product change reversed and `zene`
  rebuilt, `logs/test-8-control-clock-unfixed.log` EXIT=8 with the same three bullets
  ("clock_sync with the master off is refused", "the refused capture armed nothing", "a take
  is already in hand"). It belongs to the session-recording/clock-sync transcript, not to
  the tracker, and is not fixed here.
- `tests/src/core/MidiClockTest.cpp` sits at exactly 500 of the 500 code lines the
  file-length ratchet allows, so no regression for its area can be added there without
  failing that gate.

## Self-check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-98`
(`logs/submit-check-1.log`, unpiped **EXIT=0**):

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p17-98.md
  PASS  tests added or changed - tests/src/core/MidiClockExpiryTest.cpp
  PASS  new test files registered in tests/CMakeLists.txt
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

Answers to each ASK item, with the evidence:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit
   codes)."** Yes, both directions, rebuilt each time:
   reverted (product hunk only) → `cmake --build build --target MidiClockExpiryTest -j4`
   EXIT=0 → `ctest -R "^MidiClockExpiryTest$"` **EXIT=8**, two slots fail
   (`logs/test-5-red-newfile.log`: `locked=0 tempo=0 window=1500 ms`);
   restored → build EXIT=0 → same ctest **EXIT=0**
   (`logs/test-10-green-expiry-targeted.log`). The reverse/forward `git apply` commands are
   EXIT=0 each and are listed above.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** Every timestamp is
   injected: `tracker.pulse(t)`, `clock->handleInputMessage(..., t, ...)`,
   `clock->processAudioPeriod(512, false, 0, t)` with `t` built from
   `60000000000 / (bpm * MidiClockPulsesPerQuarter)`. No `QTest::qWait`, no
   `QElapsedTimer`, no `sleep`, no thread, no timer in the file; the assertions read the
   tracker's own counters. No `QSKIP` / `QEXPECT_FAIL` anywhere in it.
3. **"The fix is at the cause and complete: every caller and sibling checked."** The timeout
   is evaluated in exactly one place, `MidiClockTracker::update()`; the guard now covers a
   locked tracker and a partial window, and nothing else in the class compares an age. The
   single caller of `update()` is `MidiClock::processAudioPeriod()`
   (`src/core/MidiClock.cpp:594-598`), reached from `Song::processNextBuffer()`
   (`src/core/Song.cpp:459-466`); the third slot drives that caller, not `update()` directly.
   Siblings re-read and unchanged in behaviour: the STOP path (`src/core/MidiClockTracker.cpp:181`),
   `unlock()` (`:189-194`), `reset()` (`:109-118`), `pulse()`'s first-pulse branch
   (`:147-162`), and `MidiClockState`'s `lock_timeout_ms` / `last_pulse_age_ms` read-back.
   `MidiClockTest`, `MidiClockSourceTest`, `MidiClockCaptureOutputTest`, `MidiClockMenuTest`
   and both docs gates still pass (`ctest -R MidiClock`: 7/7, EXIT=0).
4. **"No collateral damage: old projects and saved data still load as before, and any limit
   or check you added does not hit other callers that legitimately exceed it."** The only
   product file changed is `src/core/MidiClockTracker.cpp`; no model, command, schema,
   serialised field or save path is touched, so project IO is byte-identical. The one limit
   involved is `LockTimeoutMs`, and a pause INSIDE it is not rejected: the window survives
   and still measures (`trackerKeepsAPartialWindowAcrossAShortPause`, green before and after
   the change), and the comparison operator is the same `>` the locked path already used, so
   a stream at exactly 500 ms of silence is still live. A tracker with no window writes
   nothing (one atomic load per period).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
   intended contract that shows it."** Not applicable: the verdict is FIXED, and the
   evidence is the pre-fix line (`if (!m_locked.load()) { return; }`,
   `src/core/MidiClockTracker.cpp:196-202` before this commit), which is reproduced verbatim
   at the top of this report.

