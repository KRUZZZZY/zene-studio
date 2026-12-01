FIXED

# Cluster new-p14-12 — Chord detection can overflow when converting clip-relative ticks

Finding: `src/core/ControlCommandsChordEdit.cpp` (Luna patrol, "BUG 8", historical line 282).
Verdict: **REAL, FIXED** — the clip origin and the detected slice position are now summed in
`qint64`, proved against the ticks a chord-track event can hold (0..`MaxSchemaInteger`) over the
whole detection, and refused typed before the chord track is touched.

## Verdict and evidence

**REAL.** Before the fix the writer added three signed `tick_t` values in `tick_t`
(`include/LmmsTypes.h:35`: `using tick_t = std::int32_t`):

- `src/core/ControlCommandsChordEdit.cpp:243` — `event.pos = clipStart + match.pos;`
- `src/core/ControlCommandsChordEdit.cpp:282-283` — `clip->startPosition().getTicks() + clip->startTimeOffset().getTicks()`

The operand range is not bounded by `MaxSongLength` on the side that matters: a chord-track event's
tick is bounded by `chord.set`'s own `pos` bound of `0..MaxSchemaInteger` (2147483647,
`include/ControlChordSupport.h:61`, `src/core/ControlChordSupport.cpp:261`), and the chord track
itself refuses only a *negative* position (`src/core/ChordTrack.cpp:235-242`). A clip's position is
taken from the project file with no song-length bound (`src/tracks/MidiClip.cpp:518-520`) and
`Clip::movePosition` clamps only at zero (`src/core/Clip.cpp:284-288`), so a long-position project
is state the song holds — the same reachability argument recorded for cluster new-p16-282. The sum
therefore leaves `tick_t` for such a clip, which is signed overflow (undefined behaviour) and, in a
built binary, a tick outside the range the track can hold.

Measured on this branch before the fix (log `test-2.log`, EXIT=1): a clip whose origin is
`2147483647 - 96` with slices at 0 and 192 returned **ok** with `written: 1`, `skipped: 1` — the
first chord was stored at 2147483551 and the second slice, summed past the top of `tick_t`, was
counted as `skipped` ("no name in the vocabulary"), which is not what happened.

## The fix (cause, complete)

`src/core/ControlCommandsChordEdit.cpp`:

- `:233-239` `isWritableMatch()` — one definition of "a slice the track could store" (a name and a
  root); the old inline `match.chord.isEmpty() || match.root < 0` moves here so the check and the
  writer cannot drift.
- `:242-251` `detectedTick()` — the one place a detected tick is computed, in `qint64`:
  `clipOrigin + match.pos`.
- `:254-274` `detectedTicksFit()` — walks the whole detection **before** the track is changed and
  refuses typed when a writable slice lands outside `0..MaxSchemaInteger`, naming the slice tick,
  the tick it would land on and the range: `"...outside the chord track's ticks 0..2147483647:
  nothing was written"`.
- `:277-295` `writeDetectedMatch()` now takes the origin as `qint64` and narrows to `tick_t` only
  after `detectedTicksFit()` proved it fits.
- `:317-323` `chordDetectToTrack()` computes `origin = qint64(startPosition) + qint64(startTimeOffset)`
  and calls `detectedTicksFit(matches, origin, &error)` **before** `track->toXml()` and
  `track->clearEvents()`; `:334` passes that origin to the writer.

Callers and siblings checked:

- `writeDetectedMatch()` has exactly one caller, the write loop at `:334` (repo-wide search: only
  match). `chordDetectToTrack()` is the only writer that turns clip-relative detection into absolute
  chord ticks.
- The wider type it flows into: `ChordEvent::pos` is `tick_t`, and the bound used for the check is
  the chord track's own wire bound (`MaxSchemaInteger`), i.e. the widest range an event can hold —
  no legitimate caller is rejected.
- The family's other path, read-only `chord.detect` (`src/core/ControlCommandsChord.cpp:186-220`),
  reports clip-relative positions and does no absolute sum, so it needs no change.
- Same class elsewhere, **not** this cluster (see Other findings): `src/core/ControlCommandsNoteHarmony.cpp:93,95`
  and `include/Clip.h:448,455`.

## Regression test

`tests/src/core/ControlChordCommandsTest.cpp:462`
`aDetectionPastTheTickRangeIsRefusedAndWritesNothing()`. Deterministic: no timing, no sleeps, no
races; the clip is placed through the product's own seam (`control::resolveMidiClip` +
`Clip::movePosition`, the same call the loader makes) and every reading is taken off the wire.

- Positive control (unchanged behaviour, guards over-strict rejection): origin
  `MaxSchemaInteger - 500`; the slices at 0 and 192 land on 2147483147 and 2147483339 — both
  written, `written == 2`, `skipped == 0`, positions asserted.
- The bug: origin `MaxSchemaInteger - 96`; the slice at 192 lands on 2147483743, past `tick_t`.
  The call must be `Refused` with "nothing was written", the chord that was on the track before the
  call (`Maj7` at 0) must still be the whole track, and `Engine::projectJournal()->undoDepth()` must
  be unchanged by the refusal (the file's "a refusal records nothing" rule).
- RED without the fix: `run()` answers ok and the track grows — the first assertion fails
  (`test-2.log`, and again in the 4b run `test-5.log`).

## Command evidence

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-12`,
`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-12.r1/logs`. Each row's exit code is
the `EXIT=` line written into that log by `result=$?; echo "EXIT=$result"`.

| Purpose | Exact command | EXIT |
|---|---|---|
| Build the test target before any change | `cd <worktree> && cmake --build build --target ControlChordCommandsTest -j4 > LOGS/build-1.log 2>&1; echo EXIT=$?` | 0 |
| Baseline: existing suite unmodified | `cd <worktree>/build/tests && ctest -R '^ControlChordCommandsTest$' --output-on-failure > LOGS/test-1.log 2>&1; echo EXIT=$?` | 0 |
| Build with the new test, old product code (first attempt) | `cd <worktree> && cmake --build build --target ControlChordCommandsTest -j4 > LOGS/build-2.log 2>&1; echo EXIT=$?` | 2 (missing `ProjectJournal.h` include in the test — compile error, no test ran) |
| Build with the new test, old product code | `cd <worktree> && cmake --build build --target ControlChordCommandsTest -j4 > LOGS/build-3.log 2>&1; echo EXIT=$?` | 0 |
| **RED**: new test, old product code | `cd <worktree>/build/tests && ./ControlChordCommandsTest aDetectionPastTheTickRangeIsRefusedAndWritesNothing > LOGS/test-2.log 2>&1; echo EXIT=$?` | **1** — `FAIL! ... '!past.ok' returned FALSE`, line 500 |
| Build with the fix (app + test) | `cd <worktree> && cmake --build build --target zene ControlChordCommandsTest -j4 > LOGS/build-4.log 2>&1; echo EXIT=$?` | 0 |
| **GREEN**: same test, fix in place | `cd <worktree>/build/tests && ./ControlChordCommandsTest aDetectionPastTheTickRangeIsRefusedAndWritesNothing > LOGS/test-3.log 2>&1; echo EXIT=$?` | **0** — `Totals: 3 passed, 0 failed` |
| Build the chord family | `cd <worktree> && cmake --build build --target zene ChordTrackTest ChordDetectTest ChordProgressionTest ControlChordCommandsTest ControlChordWriteTest -j4 > LOGS/build-5.log 2>&1; echo EXIT=$?` | 0 |
| Chord family tests | `cd <worktree>/build/tests && ctest -R 'ChordTrackTest|ChordDetectTest|ChordProgressionTest|ControlChordCommandsTest|ControlChordWriteTest' --output-on-failure > LOGS/test-4.log 2>&1; echo EXIT=$?` | 0 — **5/5 passed** |
| 4b: save the product diff and reverse it | `cd <worktree> && { git diff -- src/core/ControlCommandsChordEdit.cpp > LOGS/fix.patch; echo "DIFF_EXIT=$?"; git apply -R LOGS/fix.patch; echo "REVERSE_EXIT=$?"; } > LOGS/fix-4b-1.log 2>&1` | DIFF_EXIT=0, REVERSE_EXIT=0 |
| 4b: rebuild without the fix | `cd <worktree> && cmake --build build --target zene ControlChordCommandsTest -j4 > LOGS/build-6.log 2>&1; echo EXIT=$?` | 0 |
| 4b: **RED again** (fix removed) | `cd <worktree>/build/tests && ./ControlChordCommandsTest aDetectionPastTheTickRangeIsRefusedAndWritesNothing > LOGS/test-5.log 2>&1; echo EXIT=$?` | **1** — same `FAIL!` at line 500 |
| 4b: re-apply the fix | `cd <worktree> && { git apply LOGS/fix.patch; echo "APPLY_EXIT=$?"; } > LOGS/fix-4b-2.log 2>&1` | APPLY_EXIT=0 |
| 4b: rebuild with the fix | `cd <worktree> && cmake --build build --target zene ControlChordCommandsTest -j4 > LOGS/build-7.log 2>&1; echo EXIT=$?` | 0 |
| 4b: **GREEN again** | `cd <worktree>/build/tests && ./ControlChordCommandsTest aDetectionPastTheTickRangeIsRefusedAndWritesNothing > LOGS/test-6.log 2>&1; echo EXIT=$?` | **0** — `Totals: 3 passed, 0 failed` |
| Gates | `cd /tmp && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1; echo EXIT=$?` | 0 — `RESULT: PASS` |
| Final state: chord family re-run on the committed tree | `cd <worktree>/build/tests && ctest -R 'ChordTrackTest|ChordDetectTest|ChordProgressionTest|ControlChordCommandsTest|ControlChordWriteTest' --output-on-failure > LOGS/test-7.log 2>&1; echo EXIT=$?` | 0 — **5/5 passed** |
| Completion check | `cd /tmp && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-12 > LOGS/submit-2.log 2>&1; echo EXIT=$?` | 0 — `RESULT: PASS - submit`, no FAIL |

Gate table (`LOGS/gates-1.log`): `fork-sources` PASS, `all-sources-reproduce` PASS,
`no-upstream-regression` PASS, `check-namespace` PASS, `no-tautology` PASS, `doc-figures` PASS,
`complexity` "no new item in your files" PASS, `file-length` "no new item in your files" PASS.

## Files committed

- `src/core/ControlCommandsChordEdit.cpp` — the fix.
- `tests/src/core/ControlChordCommandsTest.cpp` — the regression test.
- `docs/qwen-fixes-2026-10/cluster-new-p14-12.md` — this report.

No new product file, so `tests/fork-sources.txt` is unchanged (`src/core/ControlCommandsChordEdit.cpp`
is already listed there, line 1723). No inherited file changed, so
`tests/upstream-modifications.txt` is unchanged. No control command added, so the
ControlCommandsSnapshot canary is untouched. Realtime: the change is inside a control-command handler
on the main thread — nothing on the audio path allocates, frees, locks, waits or logs. Undo: one
step, unchanged — `recordChordTrackRestore()` still runs only after a successful write, and the new
refusal returns before `track->toXml()`, so it records nothing (asserted: `undoDepth()` unchanged).

## Other findings

- `src/core/ControlCommandsNoteHarmony.cpp:93` computes `clip->startPosition().getTicks() + clip->startTimeOffset().getTicks()` in `tick_t`, and `:95` adds `note->pos().getTicks()` to it, for `note.follow_chords`. Same latent class (a wrong tick follows the wrong chord); different command and cluster — not changed here.
- `src/core/ControlCommandsChordWrite.cpp:159-160` sums the same two clip ticks in `tick_t` for `chord.track_write`, and `:116` subtracts that origin from `event.pos` in `tick_t`. The mirror conversion, same latent class, different command — not changed here.
- `include/Clip.h:448` (`sourceFrameAt`) and `:455` (`timelinePosAt`) add clip start, offset and a frame count in `tick_t`. Same latent class, engine code, not changed here.

## Self-check

Answers to the six ASK items of `submit_check.py`
(`LOGS/submit-1.log`: `RESULT: PASS - submit`, exit 0).

1. **The regression test FAILS without the product change and PASSES with it (exit codes).**
   RED: `git apply -R LOGS/fix.patch` (REVERSE_EXIT=0), rebuild (`build-6.log`, exit 0), then
   `./ControlChordCommandsTest aDetectionPastTheTickRangeIsRefusedAndWritesNothing` exits **1** with
   `FAIL! : ... '!past.ok' returned FALSE` at `tests/src/core/ControlChordCommandsTest.cpp:500`
   (`test-5.log`). GREEN: `git apply LOGS/fix.patch` (APPLY_EXIT=0), rebuild (`build-7.log`, exit 0),
   the same run exits **0** with `Totals: 3 passed, 0 failed` (`test-6.log`). The first pair
   (`test-2.log` exit 1, `test-3.log` exit 0) agrees.
2. **Deterministic.** No wall-clock, no sleeps, no threads. The test injects its values directly:
   the clip origin through the product's own seam `control::resolveMidiClip` + `Clip::movePosition`
   (the call `MidiClip::loadSettings` itself makes), at `control::MaxSchemaInteger - 500` and
   `control::MaxSchemaInteger - 96`; notes at clip ticks 0 and 192 through `note.add`; and it drives
   `chord.detect_to_track` through `ControlRegistry::invoke` synchronously, reading the track back
   through `chord.get_state` and the undo depth through `Engine::projectJournal()->undoDepth()`.
3. **Fix at the cause and complete.** The command's only absolute-tick sum is `detectedTick()`
   (`src/core/ControlCommandsChordEdit.cpp:242-251`); its only caller is the write loop (`:334`) and
   the proof `detectedTicksFit()` runs over the whole detection before the track is touched
   (`:317-323`). The wider type it flows into, `ChordEvent::pos` (`tick_t`), is narrowed from `qint64`
   in `writeDetectedMatch()` (`:288`) only after that proof. The bound is the chord track's own wire
   bound, `MaxSchemaInteger` (`include/ControlChordSupport.h:61`), so no legitimate caller is
   rejected — proved by the test's positive control.
4. **No collateral damage.** Old projects and saved data load exactly as before: no loader, save
   path, schema or persisted attribute changed, and the change is read-only with respect to clip and
   note state. For every detection whose ticks stay inside `0..MaxSchemaInteger` the widened sum
   equals the old one, so written events, positions, counts and the single undo step are identical —
   the three pre-existing detection tests and the four other chord-family executables still pass
   (`test-4.log`, 5/5, exit 0). The one limit added rejects only ticks `ChordTrack::rangesAreWritable`
   refuses too (`src/core/ChordTrack.cpp:242`). One edge outside the bug changes shape, stated rather
   than hidden: a clip whose origin is *negative* (a `clip.slip` offset larger than the clip's start,
   or a loaded project with such an `off`) used to be half-written — slices that landed on a
   non-negative tick were stored and the rest counted `skipped` — and is now refused whole. Nothing is
   written in either version for that state, and no in-range caller is affected.
5. **Not an ALREADY-FIXED or FALSE-POSITIVE verdict.** The verdict is FIXED, so no contract citation
   is needed; the reachability evidence is in the Verdict section (`src/tracks/MidiClip.cpp:518-520`,
   `src/core/Clip.cpp:284-288`, `src/core/ChordTrack.cpp:235-242`, `src/core/ControlChordSupport.cpp:261`).
6. **The ten sibling commands of the changed file.** `chord.set`, `chord.remove` and `chord.clear`
   take an absolute tick from the caller, bounded by `readChordEvent`/`readTicks` to
   `0..MaxSchemaInteger` — no clip-relative sum, and the same bound my check enforces, so they are
   consistent. `chord.get_state` and `chord.progression_list` only read state and the catalogue.
   `chord.detect` reports the detector's clip-relative slice positions and performs no absolute sum,
   so it needs no change. `chord.detect_to_track` is the fixed command. `chord.follow_set` writes the
   follower list, not ticks. `chord.progression_generate` and `chord.track_write` write notes inside
   the clip from the progression (clip-relative positions, `writeNoteSpecs`); `chord.track_write`'s
   own clip-origin sum and subtraction (`src/core/ControlCommandsChordWrite.cpp:159-160`, `:116`) is
   the same latent class but a different conversion, left unchanged and listed under Other findings —
   my fix neither changes its inputs beyond refusing an out-of-range detection nor depends on it.
   Realtime: the change runs in a control-command handler on the main thread; undo stays one step
   and the refusal records none.

**Registration and gates.** `fork-sources` and `all-sources-reproduce` PASS, so the existing entry
for `src/core/ControlCommandsChordEdit.cpp` covers the change; `complexity` and `file-length` report
no new item in either changed file; all eight gate rows PASS with exit 0 (`gates-1.log`).
