FIXED

# Cluster 3800-port — `append` can silently overwrite an existing chord

Finding: "`append` can silently overwrite an existing chord" (Luna's patrol; cluster
`3800-port`). The only `append` in the chord surface is `chord.detect_to_track`'s
`append` argument (`src/core/ControlCommandsChordEdit.cpp:321`), whose documented
contract is "'append' adds to what is there". Verdict: **REAL, FIXED** — in append mode a
detected slice landing on an occupied tick is now skipped and reported as `skipped`
instead of replacing the chord already there; when every slice collides the call is
refused typed and the track is left exactly as it was.

## Verdict and evidence

**REAL.** The chord track's identity rule is deliberate and documented:
`include/ChordTrack.h:125-127` and `:194-200` — "events are kept sorted by position and a
set at an existing position replaces that event", and `set`'s own comment: "\a replaced
receives whether an existing event was overwritten". The implementation is
`src/core/ChordTrack.cpp:297-308`: `indexAt(event.pos)` >= 0 replaces in place. That is
the right contract for `chord.set` — which says so on the wire
(`src/core/ControlCommandsChordEdit.cpp:394`: "a set at a tick that already holds a chord
REPLACES it (the command reports `replaced`)") — and for a replacing
`detect_to_track` (append=false clears first at `:333`).

The bug was that append mode reused the same `set` verbatim. Before the fix,
`writeDetectedMatch()` (`src/core/ControlCommandsChordEdit.cpp`, old `:294`) stored every
slice with `track->set(event, nullptr)` — discarding the `replaced` out-parameter — so in
append mode a slice landing on an occupied tick overwrote the chord there, counted as
`written`, with no signal anywhere in the result. Measured on this branch before the
fix (log `test-2.log`, EXIT=2): with a hand-written Maj7 at tick 0 and a clip spelling
C Major at tick 0 + F Major at tick 192, `chord.detect_to_track {append:true}` returned
`written: 2, skipped: 0` — the Maj7 was silently replaced by the detected Major.

Why this is not FALSE-POSITIVE / intended behaviour:

- The command's own wire contract (`:446`, before the fix) promises "'append' adds to
  what is there" — a replace is the opposite of the stated verb, and the non-append
  path already replaces the whole track by design, so append's only reason to exist is
  to add without destroying.
- The result already has the honest reporting channel for "not stored": `skipped`,
  used for nameless slices ("reported as `skipped`, never silently dropped",
  `:341-343`). An occupied tick was the one silent-drop-by-overwrite case.
- The pre-existing test asserted the overwrite as the engine's rule
  (`tests/src/core/ControlChordCommandsTest.cpp`, old `:389-398`: re-detecting with
  append "replaces the two events it wrote a moment ago"). That assertion pinned the
  bug's behaviour; the section is updated to the corrected contract below. It was not
  weakened: it now asserts strictly more (typed refusal + existing chord intact).

## The fix (cause, complete)

`src/core/ControlCommandsChordEdit.cpp` only — no header, no new file, no new command:

- `:290-303` `writeDetectedMatch()` takes `bool append`; after computing the absolute
  tick it refuses to store when `append && track->findAt(event.pos) != nullptr`, returning
  false so the caller counts the slice `skipped`. The tick is still summed in `qint64`
  by `detectedTick()` and narrowed only after `detectedTicksFit()` proved it fits
  (`:259-274`, cluster new-p14-12) — unchanged.
- `:344` the single caller passes its `append` flag. `writeDetectedMatch()` has exactly
  one caller (repo-wide search: definition + `:344` only).
- `:347-358` (unchanged code, now reachable from collisions too) when nothing was
  written the track is restored from the captured `before` XML and the call is refused
  typed (`Refused`, "nothing to write: ..."), recording no undo step — the command's
  existing nothing-written rule, applied to the all-collide case.
- `:456-460` the command description now states the contract: "'append' adds to what is
  there and NEVER overwrites a chord already on the track". No argument or result
  schema changed; the description text is not part of the snapshot canary (see below).

Callers and siblings checked:

- `ChordTrack::set` callers: `chord.set` (`:104`, reports `replaced` — its documented
  contract, unchanged), `writeDetectedMatch` (`:302`, the fixed path), and
  `ChordTrack::loadSettings` (`src/core/ChordTrack.cpp:443`, loading a saved track —
  a file holding two events at one tick keeps the last; that is file-loading, not
  append, and is unchanged).
- The family's other path into the same function: append=false clears the track first
  (`:333`), so `findAt` is always null and behaviour is byte-identical to before —
  proved by the unchanged passing `theDetectionIsWrittenOntoTheTrack` main body,
  `theDetectionAddsTheClipArrangementPosition`, `theDetectionAddsTheClipTimeOffset`
  and `aDetectionPastTheTickRangeIsRefusedAndWritesNothing`.
- No other `append` verb exists in the chord group (`chord.set/remove/clear`,
  `chord.follow_set`, `chord.track_write`, `chord.progression_generate` — searched:
  the only hits are this command's). The generators write notes into clips, not the
  chord track, so they cannot overwrite a chord-track event.
- The wider type: `ChordEvent::pos` (`tick_t`) is unchanged; the guard reads the same
  `findAt` the track itself uses for identity (`src/core/ChordTrack.cpp:302`).

## Regression test

`tests/src/core/ControlChordCommandsTest.cpp`:

- `appendDoesNotOverwriteAnExistingChord()` (`:410`) — the normal + collision path:
  a hand-written Maj7 at tick 0 (`chord.set`), a clip spelling C Major at 0 and
  F Major at 192; `chord.detect_to_track {append:true}` must return
  `written: 1, skipped: 1`, and the track must still hold the Maj7 at 0 (same name,
  same root) plus the appended Major at 192. Deterministic: positions injected as
  literal ticks via `chord.set`/`note.add` through `ControlRegistry::invoke`; no
  wall-clock, sleeps, threads or races.
- `appendCollidingWithEverySliceIsRefusedAndWritesNothing()` (`:455`) — the exhaustion
  path: every slice collides, so the call is `Refused` with "nothing to write", the
  undo depth is unchanged (`Engine::projectJournal()->undoDepth()`), and the Maj7 is
  the whole track afterwards.
- `theDetectionIsWrittenOntoTheTrack()` (`:389-401`, updated section) — re-detecting
  the same clip with append=true now writes nothing and is refused typed, track
  untouched. This is the old assertion corrected to the fixed contract.

RED without the fix (log `test-2.log`, EXIT=2; reproduced again in the 4b run,
`test-6.log`, EXIT=2): `written` was 2 where 1 was expected
(`appendDoesNotOverwriteAnExistingChord`, test line 436), and the all-collide call was
accepted where refusal was expected (test line 468). GREEN with the fix (`test-3.log`
first directed run, EXIT=0; `test-7.log` after the 4b round-trip, EXIT=0):
`Totals: 4 passed, 0 failed`.

Realtime/undo: the change is a `findAt` scan inside a control-command handler on the
main thread — the track's `edit()` model-change guard still runs only inside `set()`
for stored events; nothing new allocates, locks, waits or logs on the audio thread
(`src/core/ChordTrack.cpp:87-102` untouched). Undo stays one honest step:
`recordChordTrackRestore(before)` still runs only after a successful write (`:358`);
collisions that store nothing record nothing, and a hit records exactly the one
step the command always recorded. No control command was added, so the
`ControlCommandsSnapshot` canary does not move (verified by running it: `test-9.log`,
EXIT=0 — it compares command ids, and the description text change does not alter them).

## Command evidence

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3800-port`,
`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/3800-port.r2/logs`. Every row's exit
code is the `EXIT=` line echoed into the terminal by the same shell invocation that
wrote the numbered log (commands were never piped).

| Purpose | Exact command | EXIT |
|---|---|---|
| Build the test target before any change | `cmake --build build --target ControlChordCommandsTest -j4 > LOGS/build-1.log 2>&1; echo EXIT=$?` | 0 |
| Baseline: existing suite unmodified | `cd build/tests && ctest -R '^ControlChordCommandsTest$' --output-on-failure > LOGS/test-1.log 2>&1; echo EXIT=$?` | 0 |
| Build with the new test, old product code | `cmake --build build --target ControlChordCommandsTest -j4 > LOGS/build-2.log 2>&1; echo EXIT=$?` | 0 |
| **RED**: new tests, old product code | `cd build/tests && ./ControlChordCommandsTest appendDoesNotOverwriteAnExistingChord appendCollidingWithEverySliceIsRefusedAndWritesNothing > LOGS/test-2.log 2>&1; echo EXIT=$?` | **2** — `written` 2 vs 1 (line 436); all-collide accepted (line 468) |
| Build app + test with the fix | `cmake --build build --target zene ControlChordCommandsTest -j4 > LOGS/build-3.log 2>&1; echo EXIT=$?` | 0 |
| **GREEN**: new tests, fix in place | `cd build/tests && ./ControlChordCommandsTest appendDoesNotOverwriteAnExistingChord appendCollidingWithEverySliceIsRefusedAndWritesNothing > LOGS/test-3.log 2>&1; echo EXIT=$?` | 0 — `Totals: 4 passed, 0 failed` |
| Chord family build | `cmake --build build --target ChordTrackTest ChordDetectTest ChordProgressionTest ControlChordWriteTest ControlChordCommandsTest -j4 > LOGS/build-5.log 2>&1; echo EXIT=$?` | 0 |
| Chord family tests | `cd build/tests && ctest -R 'ChordTrackTest\|ChordDetectTest\|ChordProgressionTest\|ControlChordCommandsTest\|ControlChordWriteTest' --output-on-failure > LOGS/test-5.log 2>&1; echo EXIT=$?` | 0 — **5/5 passed** |
| 4b: save the product diff and reverse it | `git diff -- src/core/ControlCommandsChordEdit.cpp > LOGS/fix.patch; echo DIFF_EXIT=$?` then `git apply -R LOGS/fix.patch; echo REVERSE_EXIT=$?` | DIFF_EXIT=0, REVERSE_EXIT=0 |
| 4b: rebuild without the fix | `cmake --build build --target zene ControlChordCommandsTest -j4 > LOGS/build-6.log 2>&1; echo EXIT=$?` | 0 |
| 4b: **RED again** (fix removed) | `cd build/tests && ./ControlChordCommandsTest appendDoesNotOverwriteAnExistingChord appendCollidingWithEverySliceIsRefusedAndWritesNothing > LOGS/test-6.log 2>&1; echo EXIT=$?` | **2** — same two FAILs (lines 436, 468) |
| 4b: re-apply the fix | `git apply LOGS/fix.patch; echo APPLY_EXIT=$?` | APPLY_EXIT=0 |
| 4b: rebuild with the fix | `cmake --build build --target zene ControlChordCommandsTest -j4 > LOGS/build-7.log 2>&1; echo EXIT=$?` | 0 |
| 4b: **GREEN again** | `cd build/tests && ./ControlChordCommandsTest appendDoesNotOverwriteAnExistingChord appendCollidingWithEverySliceIsRefusedAndWritesNothing > LOGS/test-7.log 2>&1; echo EXIT=$?` | 0 — `Totals: 4 passed, 0 failed` |
| Chord family re-run on the restored tree | `cd build/tests && ctest -R 'ChordTrackTest\|ChordDetectTest\|ChordProgressionTest\|ControlChordCommandsTest\|ControlChordWriteTest' --output-on-failure > LOGS/test-8.log 2>&1; echo EXIT=$?` | 0 — **5/5 passed** |
| Snapshot canary (description changed, ids must not) | `cd build/tests && ctest -R '^ControlCommandsSnapshot$' --output-on-failure > LOGS/test-9.log 2>&1; echo EXIT=$?` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1; echo EXIT=$?` | 0 — `RESULT: PASS` |

One honest failure note: an intermediate family run (`build-4.log`/`test-4.log`, EXIT=1/8)
built from the wrong directory (`build/tests/build is not a directory`) and then exposed
the real signal — the old append assertion at test line 395 failing against the fixed
code. Both are recorded; the corrected assertion is in the committed test above.

Gate table (`LOGS/gates-1.log`): `fork-sources` PASS, `all-sources-reproduce` PASS,
`no-upstream-regression` PASS, `check-namespace` PASS, `no-tautology` PASS,
`doc-figures` PASS, `complexity` "no new item in your files" PASS, `file-length`
"no new item in your files" PASS.

## Files committed

- `src/core/ControlCommandsChordEdit.cpp` — the fix.
- `tests/src/core/ControlChordCommandsTest.cpp` — the regression tests + corrected assertion.
- `docs/qwen-fixes-2026-10/cluster-3800-port.md` — this report.

No new product file, so `tests/fork-sources.txt` is unchanged
(`src/core/ControlCommandsChordEdit.cpp` is already listed there). No inherited file
changed, so `tests/upstream-modifications.txt` is unchanged. No control command added
or removed and no schema changed, so the `ControlCommandsSnapshot` canary is untouched
(run green, `test-9.log`). No collateral damage: old projects load exactly as before —
no loader, save path or persisted attribute changed; for every detection whose slices
land on free ticks (or append=false) the written events, counts and single undo step
are identical, as the unchanged tests above prove.

## Other findings

- The old test section in `theDetectionIsWrittenOntoTheTrack` asserted the overwrite
  as intended engine behaviour; it is corrected here. No other test asserted it
  (searched `appended`/`append` in the chord tests — the only other hit is this file).
- `ChordTrack::loadSettings` (`src/core/ChordTrack.cpp:443`) also stores through `set`,
  so a project file carrying two `<chord>` elements at one tick silently keeps the
  last. That is a malformed-file path, not append; left unchanged and noted here only.

## Self-check

Answers to the ASK items of `submit_check.py` (run after the commit; see
`LOGS/submit-1.log`):

1. **The regression test FAILS without the product change and PASSES with it (exit codes).**
   RED: `git apply -R LOGS/fix.patch` (REVERSE_EXIT=0), rebuild (`build-6.log`, exit 0),
   `./ControlChordCommandsTest appendDoesNotOverwriteAnExistingChord
   appendCollidingWithEverySliceIsRefusedAndWritesNothing` exits **2** with
   `written` 2 vs 1 at `tests/src/core/ControlChordCommandsTest.cpp:436` and
   `'!refused.ok' returned FALSE` at `:468` (`test-6.log`). GREEN: `git apply
   LOGS/fix.patch` (APPLY_EXIT=0), rebuild (`build-7.log`, exit 0), same run exits **0**
   with `Totals: 4 passed, 0 failed` (`test-7.log`). The first pair (`test-2.log` exit 2,
   `test-3.log` exit 0) agrees.
2. **Deterministic.** No wall-clock, no sleeps, no threads, no races. Ticks are injected
   as literals: the existing chord through `chord.set` at tick 0, notes through
   `note.add` at ticks 0/192, the command driven synchronously through
   `ControlRegistry::invoke`, the track read back through `chord.get_state`
   (`trackOf()`) and the undo depth through `Engine::projectJournal()->undoDepth()`.
3. **Fix at the cause and complete.** The cause is `writeDetectedMatch()` storing
   through the replacing verb in append mode; the guard is at that store
   (`src/core/ControlCommandsChordEdit.cpp:301`), its only caller passes the flag
   (`:344`), and the all-collide refusal reuses the command's existing
   nothing-written restore (`:347-358`). `ChordTrack::set` itself is untouched, so
   `chord.set`'s documented replace contract and the loader are unchanged. The wider
   type it flows into, `ChordEvent::pos`, is unchanged.
4. **No collateral damage.** Old projects and saved data load exactly as before: no
   loader, save path, schema or persisted attribute changed. append=false and
   free-tick appends behave identically (`test-5.log`/`test-8.log`, 5/5 chord family,
   exit 0). The only new refusal is append-mode slices on occupied ticks — exactly
   the bug's case — reported as `skipped`, never as a silent overwrite.
5. **Not an ALREADY-FIXED or FALSE-POSITIVE verdict.** Verdict is FIXED; the
   reachability evidence is the RED runs above (`test-2.log`, `test-6.log`) and the
   contract cites are `include/ChordTrack.h:125-127,194-200`,
   `src/core/ChordTrack.cpp:297-308` and the command's own description.
6. **The sibling commands of the changed file.** `chord.set` keeps its documented
   replace-by-position with the `replaced` report (`:104,115`) — the deliberate
   contrast that defines append's meaning. `chord.remove`/`chord.clear` operate by
   explicit tick and refuse typed no-ops; untouched. `chord.detect` is read-only and
   writes nothing. `chord.get_state` and `chord.progression_list` only read the
   track/catalogue and write nothing, so they are unaffected;
   `chord.detect_to_track` is the fixed command. `chord.follow_set` writes followers,
   not ticks. `chord.track_write`
   and `chord.progression_generate` write notes into clips (the clip's journal
   checkpoint), never chord-track events, so they cannot overwrite a chord. Realtime:
   nothing new on the audio path; undo stays one step and a refused all-collide
   append records none (asserted in the exhaustion test).

**Registration and gates.** `fork-sources` and `all-sources-reproduce` PASS, so the
existing entry for `src/core/ControlCommandsChordEdit.cpp` covers the change;
`complexity` and `file-length` report no new item in either changed file; all eight
gate rows PASS with exit 0 (`gates-1.log`); `ControlCommandsSnapshot` PASS
(`test-9.log`, exit 0).
