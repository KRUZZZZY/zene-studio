FIXED

# Cluster new-p9-440-port: Loop-wrap count carries over when a new project is loaded

**Finding:** `Song::m_loopWraps` (the count behind `Song::loopWraps()`) is never reset when a new
project replaces the old one, so the new project opens with the count at however many loops the
previous project played.

**Verdict: REAL.** The `Song` object survives project replacement (`src/core/Song.cpp:1807`,
"issue a fresh path identity here" in `clearProject()`), and `clearProject()` is the funnel that
resets every other piece of per-document state — the tempo map, the groove pool, the chord track,
the detected key, the modulation layer, the punch region, the session grid. `m_loopWraps` was
initialised once (`include/Song.h:876`, `std::atomic<std::uint64_t> m_loopWraps{0};`), incremented
by the audio thread in `Song::enforceLoop` (`src/core/Song.cpp:729`), and read at
`src/core/Song.cpp:526` and `:663`. A tree-wide search for `m_loopWraps` found no reset anywhere,
and no save/load of the counter (it is never persisted, so old projects are unaffected either way).

## The fix

`src/core/Song.cpp:1835-1836`, in `Song::clearProject()` right after the record-latch reset and
after the `stop()` at `src/core/Song.cpp:1810-1813` (so no period can count a wrap of the old
project into the new count):

```cpp
m_loopWraps.store( 0, std::memory_order_relaxed );
MidiPlayback::instance().stopped();
```

The second line is the sibling the reset needs. `MidiPlayback` keeps its own wrap baseline: its
loop pass is the wraps since the last tick (`src/core/MidiPlayback.cpp:74-88` — on a restart it
re-baselines to the current count and zeroes the pass, then adds `loopWraps - m_lastWraps`).
`Song::stop()` raises that restart flag (`src/core/Song.cpp:1274`), but `clearProject()` only
calls `stop()` when `m_playing` is true. A paused transport has `m_playing == false`
(`togglePause`, `src/core/Song.cpp:1235-1258`) with the flag already consumed and the baseline at
the old project's count; resetting the Song counter to 0 against that stale baseline would make
the first tick of the new project count a huge modular pass (`0 - oldCount`). `stopped()` is one
atomic store (`src/core/MidiPlayback.cpp:91-94`), exchange-consumed by the next tick, which then
re-baselines from the reset count — one store, nothing allocated, locked or logged, and it runs
on the control thread in `clearProject()`, not on the audio thread.

The other consumers are delta-based and need no change, which the reset preserves because each
captures its baseline after the reset:

- `MidiTakeRecorder::begin()` captures `m_wrapsAtStart` from `loopWraps()` and re-publishes the
  position before any event is stamped (`src/core/MidiTakeRecorder.cpp:148-151`); `passOf` and
  `beforeRecordPoint` subtract/compare against that baseline (`:238`, `:244`).
- `MidiTakeCapture::publishPosition` packs tick and count per period from the live counter
  (`src/core/MidiTakeCapture.cpp:143-147`); while stopped nothing is published, and `begin()`
  above re-publishes before capture starts.

Refused loads are untouched: `loadProject()`'s refusal branch returns before `clearProject()`
runs (`src/core/Song.cpp:2184-2206`, `clearProject()` at `:2210`), so a failed open keeps the
previous project's count exactly as it keeps the previous project. Every successful replacement
path (`loadProject`, `createNewProject`, `createNewProjectFromTemplate` via `loadProject`)
funnels through `clearProject()`.

## Regression test

`tests/src/core/SongEmptyLoopRangeTest.cpp:175` `aProjectResetRestartsTheLoopWrapCount`:

1. Sets the count to 5 via the existing `setLoopWrapsForTest` seam and drives
   `MidiPlayback::tickPlayed(0, 5)` so the restart flag is consumed and the baseline sits at 5 —
   the paused-transport state `clearProject()` does not stop() out of.
2. Calls `song->clearProject()` and requires `loopWraps() == 0` (`:206`).
3. Enables a 0–48 loop, plays, and renders bounded periods (the 2000-period pattern the sibling
   tests use, no wall clock) until the first real wrap: requires `loopWraps() == 1` and
   `MidiPlayback::pass() == 1` — proving the new project's counting and pass both start clean,
   with no garbage pass from the stale baseline.

A scope guard stops the transport and disables the loop on every return path, matching the
sibling tests in the same file.

## Commands run (all output in the run log folder)

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| RED build | `cmake --build build --target SongEmptyLoopRangeTest` | 0 | `build-1.log` |
| RED test (no fix yet) | `ctest -R SongEmptyLoopRangeTest --output-on-failure` (in `build/tests`) | 8 | `test-1-red.log` — `FAIL! aProjectResetRestartsTheLoopWrapCount`: Actual (`song->loopWraps()`) 5, Expected 0, `SongEmptyLoopRangeTest.cpp:206` |
| GREEN build | `cmake --build build --target SongEmptyLoopRangeTest` | 0 | `build-2.log` |
| GREEN test | `ctest -R SongEmptyLoopRangeTest --output-on-failure` (in `build/tests`) | 0 | `test-2-green.log` — Passed |
| Product + siblings build | `cmake --build build --target zene NotePlaybackTest UnmuteChaseTest MidiTakeRecordTest` | 0 | `build-3.log` |
| Sibling tests | `ctest -R "NotePlaybackTest|UnmuteChaseTest|MidiTakeRecordTest" --output-on-failure` (in `build/tests`) | 0 | `test-3-siblings.log` — 3/3 Passed |
| 4b: save patch, revert product change | `git diff -- src/core/Song.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `fix.patch` |
| 4b: rebuild reverted | `cmake --build build --target SongEmptyLoopRangeTest` | 0 | `build-4-reverted.log` |
| 4b: test without fix must FAIL | `ctest -R SongEmptyLoopRangeTest --output-on-failure` (in `build/tests`) | 8 | `test-4-red-reverted.log` — same FAIL, Actual 5 Expected 0 |
| 4b: reapply fix | `git apply .../logs/fix.patch` | 0 | |
| 4b: rebuild with fix | `cmake --build build --target SongEmptyLoopRangeTest zene` | 0 | `build-5-reapplied.log` |
| 4b: test with fix must PASS | `ctest -R SongEmptyLoopRangeTest --output-on-failure` (in `build/tests`) | 0 | `test-5-green-reapplied.log` — Passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-440-port` | 0 | `gate-1.log` — all 8 gates PASS, `RESULT: PASS` |

## Self-check

- **Regression test fails without the fix, passes with it:** proven by the 4b sequence above —
  product patch reverted (`git apply -R`, EXIT 0), rebuild EXIT 0, ctest EXIT 8 with
  `Actual 5, Expected 0` at `SongEmptyLoopRangeTest.cpp:206` (`test-4-red-reverted.log`);
  patch reapplied (`git apply`, EXIT 0), rebuild EXIT 0, ctest EXIT 0 (`test-5-green-reapplied.log`).
- **Deterministic, no wall clock:** the count is set through the `setLoopWrapsForTest` seam and
  the baseline through a direct `tickPlayed(0, 5)` call; rendering is a bounded period loop
  (2000 max) that exits on the count changing, the same pattern as the sibling tests in this file.
  No sleeps, no timing, no races (the dummy device's thread is stopped in `initTestCase`).
- **Fix at the cause, every caller/sibling checked:** the reset is in `clearProject()`, the one
  funnel all project-replacement paths pass through after a load is accepted
  (`src/core/Song.cpp:2210` in `loadProject`, `:2010` in `createNewProject`). Siblings checked:
  `MidiPlayback`'s baseline/pass (fixed by the `stopped()` store, paused case included),
  `MidiTakeRecorder`'s per-pass baseline (captured after the reset), `MidiTakeCapture`'s
  published position (re-published by `begin()` before stamping), and the refused-load path
  (returns before `clearProject()`, previous project intact).
- **No collateral damage:** the counter is never persisted (no save/load site exists), so saved
  projects and old files load exactly as before; `NotePlaybackTest`, `UnmuteChaseTest` and
  `MidiTakeRecordTest` all pass unchanged (3/3, EXIT 0). No limit or check was added.
- **Realtime/undo/commands:** the change runs only in `clearProject()` on the control thread —
  one relaxed atomic store and one atomic flag store. Nothing new allocates, locks, waits or
  logs on the audio thread; no control command was added; project replacement stays outside the
  undo journal exactly as before (`clearProject()` already ran with journalling suspended).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED (REAL).
  The pre-fix tree had no reset of `m_loopWraps` anywhere (search evidence in the verdict
  section above), and the RED runs show the count surviving `clearProject()` at 5.
- **Registration and gates:** `src/core/Song.cpp` and `tests/src/core/SongEmptyLoopRangeTest.cpp`
  are entered in `tests/upstream-modifications.txt` (same commit, file ends with a newline);
  `feature_check.py` EXIT 0 with all gates PASS (`gate-1.log`).

## Other findings

- `include/Song.h:386-390` documents `loopWraps()` as "starts at 0 with the song" and "only
  counts up". After this fix it also restarts at 0 on each project replacement; the header
  comment was left unchanged to keep the header untouched. A one-line wording update there would
  be a tidy follow-up for whoever next touches the header.
- TSan does not run on this box, so the reset's concurrency argument is by design only: it runs
  after `stop()` under `clearProject()`'s existing model-lock discipline, the counter is atomic,
  and `MidiPlayback`'s baseline is re-taken from the reset value on the next tick via the
  restart flag consumed with `exchange` (`src/core/MidiPlayback.cpp:76`).
