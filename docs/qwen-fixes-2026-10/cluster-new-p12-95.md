FIXED

# Cluster new-p12-95: the instrument play handle collected its notes into a QList per period

## Decision and evidence: REAL

- **The collection was on the per-period instrument path.** `InstrumentPlayHandle::play`
  (pre-fix `src/core/InstrumentPlayHandle.cpp:49`) began with
  `auto nphv = NotePlayHandle::nphsOfInstrumentTrack(instrumentTrack, true)`. The handle is a
  play-handle job: STAGE 1 queues every play handle (`src/core/AudioEngine.cpp:1113-1119`,
  `renderStageInstruments`) and its workers run `PlayHandle::doProcessing`, which calls
  `play()` (`src/core/PlayHandle.cpp:65-77`) - once per period per single-streamed instrument.
- **The returned list owns heap storage.** `ConstNotePlayHandleList` was
  `QList<const NotePlayHandle*>` (pre-fix `include/NotePlayHandle.h:53`), and
  `nphsOfInstrumentTrack` filled it with `push_back` (pre-fix
  `src/core/NotePlayHandle.cpp:599-613`): with at least one note of the track sounding, every
  `play()` grew a QList on the heap and freed it when the local died - one allocation and one
  free per period on the audio thread.
- **Measured, not inferred.** The regression slot samples the heap from inside the first
  note-on callback (which runs inside `NotePlayHandle::play`, itself driven from this loop, so
  the collected list is still alive at the sample). On the unfixed code the heap handed out by
  that point grew with the note count: 48 bytes for one note, 96 for twelve
  (`test-2-red.log`, and again `test-11-reverted.log`).
- This is the remaining half of the defect cluster new-p12-94 deliberately left here: its
  "Other findings" names `InstrumentPlayHandle.cpp:49` as the same collection, needing its own
  behaviour proof (`docs/qwen-fixes-2026-10/cluster-new-p12-94.md:180-183`).

## The fix, at the cause

`InstrumentPlayHandle::play` now walks the engine's own list in place
(`src/core/InstrumentPlayHandle.cpp:50-81`):

- Membership is exactly the old collection's with `allPlayHandles=true`: every
  `NotePlayHandle` whose instrument track matches - released notes and child notes included -
  in play-handle (play) order. The `dynamic_cast` + track filter is the same test the
  collector used (`handle->instrumentTrack()`, the accessor added for the arpeggio fix).
- The rescan loop is unchanged: repeat passes until every included handle is `Done` or
  finished, `process()`-ing the rest - the poll that waits out a note another worker is
  processing (`ThreadableJob::process` only takes a `Queued` handle).
- The handle **count is taken once**, as the collection was built once. A handle that joins
  `m_playHandles` mid-walk is next period's work, and `i < playHandles.size()` is re-checked
  per index so a shrink cannot walk off the end. In a real render this is belt-and-braces:
  new handles queue in the engine's staging list and join `m_playHandles` only when STAGE 0
  drains it (`src/core/AudioEngine.cpp:1088-1108`, before STAGE 1), deferred removals go to
  `m_playHandlesToRemove`, and control-thread removals block on the change mutex the render
  period holds throughout (`src/core/AudioEngine.cpp:1226`) - so the list is structurally
  stable while the walk runs. Access is through a `const PlayHandleList&`, so the walk can
  never detach the implicitly shared list (`AudioEngine::foldSynthesisLoads` uses the same
  const form for the same reason, `src/core/AudioEngine.cpp:1130`).
- `NotePlayHandle::nphsOfInstrumentTrack()` and the `ConstNotePlayHandleList` alias are
  **removed** (`include/NotePlayHandle.h`, `src/core/NotePlayHandle.cpp`): this was their
  last product caller (the preset-preview sibling was removed by cluster new-p12-94), and a
  helper that collects note handles into a heap list by value must not stay callable from the
  audio thread. The one test setup assertion that used it now counts by walking the same
  list (`countSoundingNotesOfTrack` in `tests/src/tracks/InstrumentTrackRenderPathTest.cpp`).
  `rg nphsOfInstrumentTrack` over product code finds no caller left (only comments, the
  ledgers and the historical reports mention it).
- `InstrumentPlayHandle::play` is now a **declared** audio-thread path in
  `tests/rt-safety-scope.txt`, so the sweep guards its body against direct growth/allocation
  constructs from now on.

Behaviour is otherwise unchanged: the notes are rendered in the same order, released and
child notes still render, other tracks' and already-done notes are still left alone, and a
note joining mid-play is still deferred - all six behaviour slots below pass on the unfixed
code as well as on the fix (they are the preservation proof; the heap slot is the regression).

## Why the heap probe, and what the sweep does and does not prove here

The runtime half used by cluster new-p12-94 (the `AllocationProbe` operator-new counter)
cannot see this allocation either: a `QList` grows through Qt's `malloc` (`QArrayData`), which
the probe does not count - the bound that cluster measured and documented
(`docs/qwen-fixes-2026-10/cluster-new-p12-94.md:50-58`). The static sweep is textual and does
not follow calls: the unfixed body contained no growth construct of its own (the `push_back`
lived inside the helper), so the sweep passes on the reverted code too (`sweep-2-reverted.log`,
exit 0) - recorded here rather than hidden. The sweep declaration now guards the body itself
against future `push_back`/`append`/`new`/lock constructs, and the runtime regression is the
heap-delta slot: on Linux/glibc it samples `mallinfo2().uordblks` inside the first note-on;
everything the note path itself hands out by that point is identical for one note and for
twelve (a warm-up play pays one-time path allocations first), so a delta that grows with the
note count is the collected list's buffer. On a platform without `mallinfo2` the heap half
reads a constant zero both ways and the slot still asserts the operator-new counts and the
processing order. Local TSan does not run on this box; the concurrency argument rests on the
code paths cited above (staging list, deferred removal, change mutex), not on a sanitizer run.

## Test matrix

New target `InstrumentPlayHandleTest` (`tests/src/tracks/InstrumentPlayHandleTest.cpp`, its
own target because `InstrumentTrackRenderPathTest.cpp` reached Gate 7's 500-code-line limit
with these slots in it - feature-check-1). Every slot drives the real
`InstrumentPlayHandle::play` over real queued note handles on the calling thread; notes are
queued explicitly, no clocks, sleeps or second threads.

| path | vehicle | pre-fix | post-fix |
|---|---|---|---|
| heap handed out by the first note-on, 1 vs 12 notes (the finding) | `theInstrumentPlayHandleCollectsNoNoteList` (heap delta + operator-new probe) | FAIL: delta 48 vs 96 bytes | PASS (deltas equal, operator-new 0/0) |
| normal: notes rendered in play order before the instrument's stream | `theInstrumentPlayHandleProcessesItsNotesBeforeTheInstrument` (keys 67, 60, 64) | PASS | PASS |
| released note (release ahead of it) and child note included; master parent renders no note itself | `theInstrumentPlayHandleIncludesReleasedAndChildNotes` | PASS | PASS |
| other track's note left queued; already-`Done` note not re-rendered | `theInstrumentPlayHandleLeavesOtherTracksAndDoneNotesAlone` | PASS | PASS |
| no notes sounding: instrument stream still plays once | `theInstrumentPlayHandleWithNoNotesStillPlaysTheInstrument` | PASS | PASS |
| reconfiguration: a note appended to the list mid-play (from inside the first note render) waits for the next period | `theInstrumentPlayHandleLeavesNotesJoinedMidPlayForTheNextPeriod` | PASS | PASS |
| static guard on the body | `RtSafetySweep` with the new scope line | PASS (textual bound, see above) | PASS |
| the arpeggio / note neighbours | `NotePlaybackTest`, `InstrumentTrackRenderPathTest` (incl. the count assertion moved off the removed helper) | PASS | PASS |

Supported-platform build requirements: none added for the product change (plain C++20,
`dynamic_cast` as the neighbouring walks use). The heap half of the new test is
Linux/glibc-only (`mallinfo2`); elsewhere it degenerates to the operator-new + order
assertions, as its header comment states.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-95.r1/logs`.
Tests are run from `build/tests`; builds are `cmake --build build --target <t> -j4`.

| step | command | EXIT | log |
|---|---|---|---|
| build the new slots (first attempt: test-only compile error, deleted copy ctor hid the default ctor) | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | 2 | build-1-red.log |
| build the new slots | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | 0 | build-2-red.log |
| **RED** (slots in InstrumentTrackRenderPathTest, product unfixed) | `ctest -R InstrumentTrackRenderPathTest --output-on-failure` | 8 | test-2-red.log: heap slot FAIL `48 byte(s) for one note, 96 for twelve`; all behaviour slots PASS |
| build with the fix (long rebuild: NotePlayHandle.h changed) | `cmake --build build --target zene InstrumentTrackRenderPathTest -j4` | 0 | build-4-green.log (build-3-green.log was the same command killed at a 120 s wait, not a failure) |
| **GREEN** | `ctest -R InstrumentTrackRenderPathTest --output-on-failure` | 0 | test-3-green.log |
| sweep with the scope line | `python3 tests/rt-safety-sweep.py --check` | 0 | sweep-1-green.log (153 declared pairs) |
| family | `ctest -R "RtSafetySweep\|RtSafetySelfTest\|InstrumentTrackRenderPathTest\|NotePlaybackTest" --output-on-failure` | 0 | test-4-green-family.log |
| gates, first run (slots still in the render-path file) | `python3 .../feature_check.py <worktree>` | 1 | feature-check-1.log: `FAIL file-length NEW: ... InstrumentTrackRenderPathTest.cpp (659)` code lines - hence the split into its own target |
| split: configure takes effect via an existing target (the guard refuses a direct configure: build-9-configure.log exit 97; and a new target name is unknown to the old makefiles until then: build-8-split.log exit 2) | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | 0 | build-10-reconfigure.log (`Configuring done`) |
| build the new target | `cmake --build build --target InstrumentPlayHandleTest -j4` | 0 | build-11-newtest.log |
| split GREEN | `ctest -R "InstrumentPlayHandleTest\|InstrumentTrackRenderPathTest" --output-on-failure` | 0 | test-7-split-green.log |
| gates, second run (new file not yet staged, so `git ls-files` in the manifest recipes cannot derive it) | `python3 .../feature_check.py <worktree>` | 1 | feature-check-2.log: fork-sources + all-sources-reproduce FAIL |
| stage the new file, re-check the manifest recipe | `git add tests/src/tracks/InstrumentPlayHandleTest.cpp && bash tests/all-sources-reproduce.sh` | 0 | sweep-4-allsources.log |
| gates, third run | `python3 .../feature_check.py <worktree>` | 0 | feature-check-3.log: RESULT PASS (basis for the mid-play slot added after it; re-run below) |
| build with the mid-play slot | `cmake --build build --target InstrumentPlayHandleTest InstrumentTrackRenderPathTest -j4` | 0 | build-14-midplay.log |
| mid-play GREEN | `ctest -R "InstrumentPlayHandleTest\|InstrumentTrackRenderPathTest" --output-on-failure` | 0 | test-10-midplay-green.log |
| 4b: capture the product diff | `git diff -- src/core/InstrumentPlayHandle.cpp include/NotePlayHandle.h src/core/NotePlayHandle.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | fix.patch |
| 4b: rebuild reverted | `cmake --build build --target zene InstrumentPlayHandleTest InstrumentTrackRenderPathTest -j4` | 0 | build-15-reverted.log |
| 4b: **RED** | `ctest -R "InstrumentPlayHandleTest\|InstrumentTrackRenderPathTest" --output-on-failure` | 8 | test-11-reverted.log: heap slot FAIL `48 ... 96 ...`; Totals 7 passed, 1 failed (the mid-play and other behaviour slots pass on unfixed code, as they should) |
| 4b: re-apply | `git apply logs/fix.patch` | 0 | - |
| 4b: rebuild | `cmake --build build --target zene InstrumentPlayHandleTest InstrumentTrackRenderPathTest NotePlaybackTest -j4` | 0 | build-16-reapplied.log |
| 4b: **GREEN** through the family | `ctest -R "RtSafetySweep\|RtSafetySelfTest\|InstrumentPlayHandleTest\|InstrumentTrackRenderPathTest\|NotePlaybackTest" --output-on-failure` | 0 | test-12-reapplied-family.log |
| sweep, final | `python3 tests/rt-safety-sweep.py --check` | 0 | sweep-5-green.log |
| gates, final | `python3 .../feature_check.py <worktree>` | 0 | feature-check-4.log: RESULT PASS |

An earlier 4b cycle with the slots still inside InstrumentTrackRenderPathTest gave the same
result (test-5-reverted.log exit 8 with the same 48/96 line; test-6-reapplied.log exit 0) and
sweep-2-reverted.log records the sweep passing on the reverted body (exit 0, its textual
bound) - superseded by the final-location cycle above, kept in the log folder as evidence.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` printed
(unpiped exit **0**, feature-check-4.log):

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
```

## Registration

- New product-adjacent file `tests/src/tracks/InstrumentPlayHandleTest.cpp`: entry in
  `tests/fork-sources.txt` and in `tests/all-sources.txt` (sorted place, both terminated by
  newline), staged so the manifests' `git ls-files` recipes derive it. No upstream entry.
- Inherited files changed: `src/core/InstrumentPlayHandle.cpp`, `include/NotePlayHandle.h`,
  `src/core/NotePlayHandle.cpp` and `tests/CMakeLists.txt` (registering the new target) -
  one `tests/upstream-modifications.txt` line each, same commit.
- `tests/src/tracks/InstrumentTrackRenderPathTest.cpp` is fork-new; its setup assertion now
  counts via `countSoundingNotesOfTrack` instead of the removed collector.
  `tests/rt-safety-scope.txt` gains the `InstrumentPlayHandle::play` declaration.
- The changed header (`NotePlayHandle.h`) was rebuilt into `zene` and every test target above
  (`cmake --build build --target zene InstrumentPlayHandleTest InstrumentTrackRenderPathTest
  NotePlaybackTest`, build-16-reapplied.log exit 0).
- No control command, undo step or journal entry is touched: this is a render-path change
  only, so the `ControlCommandsSnapshot` canary is not in play.

## Self-check

- **Verdict and evidence**: REAL, with the pre-fix allocation site
  (`src/core/InstrumentPlayHandle.cpp:49`, `include/NotePlayHandle.h:52-53` pre-fix,
  `src/core/NotePlayHandle.cpp:599-613` pre-fix), the live call path
  (`AudioEngine.cpp:1113-1119`, `PlayHandle.cpp:65-77`) and a measured heap delta
  (48 vs 96 bytes, test-11-reverted.log) - not a by-design entry and not already fixed:
  cluster new-p12-94 left this exact line as its other finding.
- **The regression fails without the fix and passes with it**: the 4b rows. Reverted:
  `InstrumentPlayHandleTest` fails the heap slot, ctest exit **8**. Re-applied: family ctest
  exit **0** (5/5 targets). The five behaviour slots pass in both states by design - they are
  the preservation proof, and the report does not use them as the regression.
- **Deterministic**: no wall-clock, sleep, race or second thread. Notes are queued explicitly
  on the calling thread; the heap is sampled inside the first note-on callback; the mid-play
  join is injected from inside the first note render. No skip of any kind was added
  (`QSKIP`/`QEXPECT_FAIL` absent); on non-glibc platforms the heap half reads zero both ways
  and the operator-new + order asserts still run (stated in the test header).
- **At the cause and complete**: the collection call is gone from the only per-period caller;
  the collector itself is deleted with its last caller so no future audio-thread caller can
  reintroduce it (sibling of the preset-preview removal in new-p12-94). Membership
  (all handles incl. released/children), order and the rescan loop are preserved and each is
  covered by a slot. No other caller of `nphsOfInstrumentTrack` existed in product code
  (`rg` evidence above); the one test caller was converted to the same walk.
- **No collateral damage**: no saved-data, project or settings code is touched; no limit or
  check was added (the captured count is the list size, not a cap - a longer list is walked
  in full next period exactly as the collection was built from the same list). Projects load
  identically: the change is confined to how one render loop enumerates handles already in
  the engine list. NotePlaybackTest and InstrumentTrackRenderPathTest pass unchanged in
  behaviour.
- **Realtime, undo, commands**: the new walk allocates, frees, locks, waits and logs nothing
  (const list access - no detach; index walk, no iterators over a list another path could
  grow; the count is a plain int). The operator-new probe in the heap slot measures 0
  allocations and 0 frees for the whole `play()` including the trailing
  `processAudioBuffer`. No undo step and no control command was added.
- **ALREADY-FIXED / FALSE-POSITIVE do not apply**: the verdict is FIXED; the pre-fix
  construct was in this branch's own source and is measured above.
- **No command file changed**: `src/gui`, `ControlRegistry` and every command handler are
  untouched, so no sibling command family is affected and the
  `ControlCommandsSnapshot` canary does not move.
- **Not verified here**: the wider test suite was not run (only the family above plus the
  gates); TSan is unavailable on this box, so the list-stability argument rests on the cited
  engine paths (staging drain, deferred removal, period change mutex), and the malloc half
  of the heap slot is Linux/glibc-only. The `zene` binary builds clean with the fix
  (build-16-reapplied.log).

## Other findings

- Creating a sub-note still grows its parent's `m_subNotes` QList on the audio thread
  (`src/core/NotePlayHandle.cpp`, constructor `parent->m_subNotes.push_back(this)`) - already
  noted by cluster new-p12-94, still unfixed and out of scope here; it is a note-creation
  allocation, not this collection.
- `NotePlayHandle::index()` and several GUI-side walks still call the engine list directly -
  read-only walks, no collection, not on the per-period instrument path.
