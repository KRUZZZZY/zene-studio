FIXED

# Cluster new-p16-235 — An empty loop range traps playback at its start

Finding: `src/core/Song.cpp:~600` (Luna patrol, "BUG 10"), *"`enforceLoop` does not reject `begin >= end`. For such a
range, playback reaches the start and wraps there on every tick."*

## Verdict and evidence

**REAL, and FIXED for the reachable half of it.** The trap is real and I reproduced it (`240 240 240 240 240 240 240 240`
below). The finding's "reversed" half is already impossible: every loop setter stores the pair as `min`/`max`, so a
reversed pair can never be held.

Before the fix, `Song::enforceLoop` (`src/core/Song.cpp:702-720` now; the pre-fix body is this function without
lines 704-711) moved the play head to `begin` whenever the head was at or past `end`, and never asked whether the
range held anything:

- `begin == end == x`, head < x: `playedToEnd` false, `pos >= begin` false → falls through to
  `getTimeline().setTicks(begin)` (`src/core/Song.cpp:718`).
- head == x: `playedToEnd` (`pos >= end`) is true → `setTicks(x)` on every tick.

Either way the head lands on `x`, and the next tick's `setTicks(x + 1)` is pulled back to `x` by the next period's
`enforceLoop` (`src/core/Song.cpp:620`, inside the tick loop), so every period renders from the same position.

Reachability of `begin == end` (the reversed case cannot occur):

- `Timeline::setLoopBegin` / `setLoopEnd` / `setLoopPoints` all store `min(begin,end)`/`max(begin,end)`
  (`src/core/Timeline.cpp:33-63`). `QCOMPARE`s in
  `tests/src/core/SongEmptyLoopRangeTest.cpp::aReversedLoopRangeIsNormalisedBeforeItIsStored` pass, so a reversed
  range is not storable through any setter.
- `Timeline::loadSettings` restores a project's loop through exactly `setLoopPoints(lp0pos, lp1pos)` and
  `setLoopEnabled(lpstate)` (`src/core/Timeline.cpp:130-136`). A project file with `lp0pos == lp1pos` and `lpstate`
  set therefore loads an enabled loop with an empty range — the trap. No other guard exists on that path.
- The same shape reaches `enforceLoop` from its other callers: a pattern of zero length
  (`src/core/Song.cpp:606`) and a MIDI clip of zero length (`src/core/Song.cpp:610`).

The fix is one guard at the function that decides the wrap (`src/core/Song.cpp:704-711`):

```cpp
if (begin >= end) { return false; }
```

It refuses the move (no `setTicks`, no wrap count), so an empty range behaves exactly like no loop, for all four
callers. It is two `TimePos` comparisons — no allocation, lock, wait, log or signal on the render thread.

## Test matrix (procedure step 3)

| Path | Test |
| --- | --- |
| Normal path | `aValidLoopRangeStillWrapsAndCounts`: loop `[0,48)` enabled → `loopWraps()` +1, head < 48 (the fix must not disable looping) |
| Failure (the bug) | `anEmptyLoopRangeDoesNotTrapThePlayHead`: loop `[240,240)` enabled → the head leaves 240 and the per-period sequence equals the loop-free control's |
| Exhaustion | the trap is unbounded by nature; the test runs the same 8 periods for both runs, and the pre-fix sequence is flat (`240` × 8) |
| Reconfiguration | the test re-configures the timeline inside one process: loop off → points `(240,240)` → loop on → loop off; `aReversedLoopRangeIsNormalisedBeforeItIsStored` re-configures `setLoopPoints`, `setLoopBegin`, `setLoopEnd` |
| Audio-thread constraints | the test drives `Song::processNextBuffer()` — the render thread's own entry — synchronously, with the dummy device's thread stopped (`initTestCase`), so there is one thread and no wall-clock, sleep or race. The fix itself adds two comparisons |
| Supported platforms | `std::vector`, `QStringList`, `QString`, QtTest only; no Qt-6-only API, no `windows.h` name, no `std::filesystem` |

Prerequisites checked before editing: the test target, the `Song`/`Timeline` API (`setPlayPos`, `setLoopPoints`,
`loopWraps`, `processNextBuffer`), and the render harness that stops the device thread all exist and build.

## Changes

- `src/core/Song.cpp:704-711` — the guard, with its reason.
- `tests/src/core/SongEmptyLoopRangeTest.cpp` — new fork-NEW regression file (3 slots).
- `tests/CMakeLists.txt` — registers the target in `LMMS_TESTS`.
- `tests/fork-sources.txt`, `tests/all-sources.txt` — registration (the all-sources list reproduces from its recipe
  now that the file is tracked).
- `tests/upstream-modifications.txt` — the declared divergence for the inherited `Song.cpp`.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-235.r1/logs`; worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-235`.

RED, before any product change (the new target needed the build tree's own re-run of CMake, which building `zene`
triggers):

    cmake --build build --target zene -j4                          # build-2-regen.log  EXIT=0
    cmake --build build --target SongEmptyLoopRangeTest -j4        # build-3-red.log     EXIT=0
    cd build/tests && ctest -R SongEmptyLoopRangeTest --output-on-failure   # test-1-red.log EXIT=8

    FAIL! : anEmptyLoopRangeDoesNotTrapThePlayHead() 'looped[i] > ...' returned FALSE.
            (period 0 of the empty loop: 240 240 240 240 240 240 240 240)

GREEN, with the fix:

    cmake --build build --target zene -j4                          # build-4-green-zene.log EXIT=0
    cmake --build build --target SongEmptyLoopRangeTest -j4        # build-5-green-test.log EXIT=0
    cd build/tests && ctest -R SongEmptyLoopRangeTest --output-on-failure   # test-2-green.log EXIT=8

`test-2` is my own over-strict assertion, not a product failure: with the fix the head moved
(`240 241 241 242 243 243 244 245`), but a dummy period covers less than one tick, so "every period advances a tick"
is false even for correct playback. I replaced it with the invariant that matters — the head leaves the loop's start,
never goes backwards, and the sequence equals the loop-free control's. That made the test *stronger* (an equality
against the product's own loop-free path), not weaker: the pre-fix sequence fails both the "leaves the start" and the
equality assertion (step 4b below).

    cmake --build build --target SongEmptyLoopRangeTest -j4        # build-6-green-test2.log EXIT=0
    cd build/tests && ctest -R SongEmptyLoopRangeTest --output-on-failure   # test-3-green.log   EXIT=0

Neighbourhood (loop/transport siblings, built for this run and all green):

    cmake --build build --target NotePlaybackTest UnmuteChaseTest MidiTakeRecordTest \
        FrozenTakeRoundTwoTest AutomationModesTest -j4             # build-7-siblings.log EXIT=0
    cmake --build build --target ControlAutomationModesTest -j4    # build-8-cams.log      EXIT=0
    cd build/tests && ctest -R \
      "SongEmptyLoopRangeTest|NotePlaybackTest|UnmuteChaseTest|MidiTakeRecordTest|\
       FrozenTakeRoundTwoTest|AutomationModesTest" --output-on-failure
                                                                   # test-6-family.log    EXIT=0 (7/7 passed)

Step 4b — the test catches the bug (product files only, tests excluded):

    git diff -- src/core/Song.cpp > .../logs/fix.patch              # DIFF_EXIT=0
    git apply -R .../logs/fix.patch                                 # REVERSE_EXIT=0
    cmake --build build --target SongEmptyLoopRangeTest -j4         # BUILD_EXIT=0
    cd build/tests && ctest -R SongEmptyLoopRangeTest --output-on-failure
                                                                    # TEST_EXIT=8 (test-7-reverted.log)
    FAIL! : anEmptyLoopRangeDoesNotTrapThePlayHead() 'looped.back() > begin' returned FALSE.
            (the head never left the loop's start: 240 240 240 240 240 240 240 240)

    git apply .../logs/fix.patch                                    # RESTORE_EXIT=0
    cmake --build build --target zene -j4                           # ZENE_BUILD_EXIT=0
    cmake --build build --target SongEmptyLoopRangeTest -j4         # TEST_BUILD_EXIT=0
    cd build/tests && ctest -R SongEmptyLoopRangeTest --output-on-failure
                                                                    # TEST_EXIT=0 (test-8-restored.log)

Gates:

    python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                                    # gates-1.log EXIT=1
    FAIL fork-sources, FAIL all-sources-reproduce: the new test file was untracked, so the manifests' `git ls-files`
    recipe could not derive the path that the manifest lists. Not a content problem; `git add` fixed it.

    python3 .../feature_check.py <worktree>  (after git add)         # gates-2.log EXIT=0
    python3 .../feature_check.py <worktree>  (after the ledger line) # gates-3.log EXIT=0

    feature-check kads-new-p16-235 (base 3436a808b, 6 changed files)
      PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
            no-tautology / doc-figures / complexity / file-length
    RESULT: PASS

## Siblings checked and not changed

- Other callers of `enforceLoop`: `src/core/Song.cpp:570` (a seek into the loop, `wrapping=false`), `:606` (pattern
  loop), `:610` (MIDI-clip loop), `:620` (the timeline wrap). All four go through the one guard; nothing else calls
  it (`grep enforceLoop` → only these plus the declaration at `include/Song.h:851`).
- Consumers that already treat an empty range as "no loop", so the guard is consistent with them rather than a new
  rule: `Track::updateFrozenVoiceCapacity` requires `loopEnd > loopBegin` (`src/core/Track.cpp:387`),
  `MidiTakeRecorder::loopLength() > 0` (`src/core/MidiTakeRecorder.cpp:206`), and `splitPasses` refuses
  `loop <= 0` (`src/core/ControlCommandsCompGroup.cpp:263`).
- `Song::startExport`'s render-between/loop-render arithmetic (`src/core/Song.cpp:1348-1380`, `1028-1060`) reads the
  same empty pair. Pre-fix, an export with `m_loopRenderCount > 1` and an empty loop range could not advance past
  `loopBegin`, so `isExportDone()` (`getPlayPos() >= m_exportSongEnd`) could never become true and the export would
  not finish. With the guard the head advances to `m_exportSongEnd` and the export ends (one pass, as an empty loop
  allows). This is reasoning from the code, not a test; no test drives `setLoopRenderCount`.
- `m_vstSyncController.startCycle(begin, end)` still announces the stored pair (empty included) at
  `src/core/Song.cpp:616-617`. That is plugin-visible wire state read from the project, not the wrap decision, and
  changing it would alter what a loaded project reports; deliberately untouched.
- The loader and the save side (`src/core/Timeline.cpp:111-154`) are untouched, so stored data is read and written
  exactly as before; only the transport's reaction to a range that holds nothing changed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `git apply -R fix.patch`,
  rebuild, `ctest -R SongEmptyLoopRangeTest` → `TEST_EXIT=8` with `240 240 240 240 240 240 240 240`; restore, rebuild,
  → `TEST_EXIT=0`. Both runs and their logs are named above.
- **The test is deterministic.** No wall clock, no sleeps, no threads: `initTestCase` stops the dummy device's
  processing thread, and the test calls `Song::processNextBuffer()` synchronously for a fixed 8 periods from a fixed
  tick (240). The expectation is not a hard-coded tick count but the product's own loop-free sequence for the same
  eight periods, so it does not depend on the period size or tempo.
- **The fix is at the cause and complete.** One guard in the one function that decides a wrap, reached by all four
  call sites; the other three call sites and the consumers listed above were read and stay consistent. The reversed
  half of the finding is shown impossible by the setters, with a test.
- **No collateral damage.** No loader/save change; a valid loop still wraps and still counts (`loopWraps()` +1 in the
  control test, and the pre-existing `NotePlaybackTest`/`UnmuteChaseTest`/`MidiTakeRecordTest` loop tests pass). The
  guard cannot hit a caller that legitimately exceeds a limit: it tests the range, not a bound.
- **Realtime/undo/commands.** The added code is `if (begin >= end) { return false; }` on two `TimePos` values: no
  allocation, free, lock, wait, I/O or signal, and it runs before any `setTicks`. Nothing is written to any model, so
  undo state is unchanged and there is nothing to coalesce; no control command was added.
- **ALREADY-FIXED / FALSE-POSITIVE** — not claimed; the verdict is FIXED, so no code-reference contract applies.

## Other findings

- `Timeline::setLoopPoints(begin, end)` accepts `begin == end`, so the GUI can store an empty loop range that the
  transport now silently ignores. Rejecting it in the setter would change what `Timeline::loadSettings` restores for
  an existing project file, which the "old projects load exactly as before" rule forbids; left alone.
- `Song::startExport` renders an empty loop range as a zero-length loop region; the guard turns what was a possible
  non-terminating render into a finished one, but the export still reports a loop region of no length. A validation
  at the export entry would be the place to refuse it.
