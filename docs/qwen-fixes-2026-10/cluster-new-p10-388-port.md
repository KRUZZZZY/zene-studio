FIXED

# Cluster new-p10-388-port — unbounded loop-start values overflow the playback position

## Verdict

**REAL, and fixed here.** A session cell's loop start is an unvalidated `int`
(`include/SessionModel.h:170` before this change:
`void setLoopStart( int ticks ) { m_loopStart = ticks; }`, and
`src/core/SessionClip.cpp:226`: `m_loopStart = clipIntegerAttribute(... "loopstart" ...)`).
It reaches the render view through `publishSessionCell`
(`src/core/SessionPlayback.cpp:233`) and is added to the running position in
`SessionScheduler::playbackForColumn()` — `src/core/SessionPlayback.cpp:197`
before this change was `position += start;`. `tick_t` is `std::int32_t`
(`include/LmmsTypes.h:35`), so that addition is signed overflow: with a loop
start of `INT_MAX` the position wrapped to **-2147483549**, a negative tick the
render path would read. The control path really can deliver it: the
`loop_start` argument is declared `integerProperty(0, 0x7fffffff)`
(`src/core/ControlCommandsSession.cpp:497`) and `applySlotShape` hands the value
straight to the setter (`src/core/ControlCommandsSession.cpp:207`); a project
file's `loopstart` attribute is equally unbounded.

The same fix exists on branch `bugs/qwen-new-p10-388` (commit `cfdb70ee75`,
"Saturate session cell loop start in playback and clamp it in model (cluster
new-p10-388)"). It is **not** in this port line:
`git merge-base --is-ancestor cfdb70ee75 HEAD` exited **1**. This branch is the
port, so the bug is live here and the fix is ported.

## The fix (at the cause, both directions)

| File:line | Change |
| --- | --- |
| `include/SessionModel.h:169-174` | `static constexpr int MaxLoopStartTicks = 1 << 30;` and the setter ceilings to it. Negative values are still kept exactly: this is a ceiling, not a range check. |
| `src/core/SessionClip.cpp:226` | `restoreState()` stores through `setLoopStart(...)`, so a loaded project gets the same ceiling as a live edit. |
| `src/core/SessionPlayback.cpp:198-201` | The playback arithmetic saturates instead of wrapping: `headroom = INT_MAX - position`, then `position = start > headroom ? INT_MAX : position + start`. `position >= 0` at that point, so a positive start is the only way to overflow. |

The playback guard is in `playbackForColumn()`, which runs on the audio thread:
it adds no allocation, lock, I/O, logging or signal — two integer comparisons
and a subtraction on values already in registers.

### Callers and siblings checked

- `ClipSlot::setLoopStart` — the only writer besides `restoreState`; the
  control path (`src/core/ControlCommandsSession.cpp:207`) goes through it, so
  the ceiling covers both the wire and the file.
- `publishSessionCell` (`src/core/SessionPlayback.cpp:233`) forwards
  `slot.loopStart()` into `publishSlotContent`, the only producer of
  `SessionSlotContent::startTicks`; the guard is in the consumer, so every
  publisher is covered.
- The audio-cell sibling converts the same value to frames:
  `src/core/ClipAudioLoop.cpp:126` (`framesFor` returns `std::int64_t`,
  `src/core/ClipAudioLoop.cpp:59`) and already refuses a region outside the
  clip's window (`src/core/ClipAudioLoop.cpp:128-136`, model thread). With the
  1<<30 ceiling the product is ~7.4e11 frames even at 20 bpm, far inside int64 —
  no second source of truth was added.
- `loopLength` is unchanged: it is only used as a modulo divisor behind a
  `> 0` guard (`src/core/SessionPlayback.cpp:195`), so it cannot overflow this
  arithmetic.
- No control command was added or changed; the `loop_start` schema keeps its
  0..0x7fffffff range, so a large but legal request is accepted and clamped
  rather than refused.

## Regression tests

Both live in the existing test files for their area.

| Test | File:line | What it pins |
| --- | --- | --- |
| `SessionPlaybackTest::aHugeCellStartSaturatesInsteadOfWrapping` | `tests/src/core/SessionPlaybackTest.cpp:185` | launch at clock 0 with `startTicks = INT_MAX` reads back `INT_MAX`; at clock 100 it still reads `INT_MAX` (not a wrapped negative); re-publishing start 48 gives 148, so the ordinary add is unchanged |
| `SessionMalformedAttributeTest::hugeLoopStartIsClampedOnSetAndOnLoad` | `tests/src/core/SessionMalformedAttributeTest.cpp:217` | `setLoopStart(INT_MAX)` -> `1 << 30`; 48 and -5 kept exactly; a `<clip loopstart="2147483647">` loads clamped |
| `SessionMalformedAttributeTest::anOrdinaryLoopStartLoadsExactlyAsSaved` | `tests/src/core/SessionMalformedAttributeTest.cpp:236` | control: `loopstart="96" looplength="384"` loads as 96 / 384 |

Determinism: no clock, sleep or thread. The scheduler is driven by injected
`SessionClockContext` values through `processAudio(clock(n), 16)`; the model
test parses a fixed XML string. Nothing depends on wall time.

### Test matrix

| Path | Covered by |
| --- | --- |
| normal path | `anOrdinaryLoopStartLoadsExactlyAsSaved`; the 48-tick tail of `aHugeCellStartSaturatesInsteadOfWrapping`; `aCellStartsAtItsLoopStartAndALegatoRelaunchGoesOn` and `aLoopWrapsBackToItsStart` still pass |
| failure path | the INT_MAX loop start in both new tests (wrapped position / unclamped model) |
| exhaustion / boundary | `INT_MAX` start at elapsed 0 and 100 (the second one overflows int32); clamp boundary 1<<30 |
| reconfiguration | re-publishing the same cell with start 48 after the huge one (148); `republishingACellReplacesItsContent` still passes |
| audio-thread constraints | the guard is plain integer arithmetic in `playbackForColumn` (no alloc/lock/log/signal) |
| supported platforms | `std::int32_t`/`std::numeric_limits<tick_t>` only; no Qt-6-only API, no POSIX API, no `windows.h`; `1 << 30` is a portable int constant |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-388-port.r2/logs`.
Every command below was run from the worktree root
(`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-388-port`)
unless it says `build/tests`.

### RED (tests before the fix)

```sh
cmake --build build --target SessionPlaybackTest SessionMalformedAttributeTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-388-port.r2/logs/build-1.log 2>&1; echo EXIT=$?
```
EXIT=0 (`build-1.log`).

```sh
cd build/tests && ctest -R '^(SessionPlaybackTest|SessionMalformedAttributeTest)$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-388-port.r2/logs/test-1-red.log 2>&1; echo EXIT=$?
```
EXIT=**8**. `test-1-red.log`:

```
FAIL!  : SessionPlaybackTest::aHugeCellStartSaturatesInsteadOfWrapping() Compared values are not the same
   Actual   (scheduler.playbackForColumn( 0 ).positionTicks): -2147483549
   Expected (huge)                                          : 2147483647
FAIL!  : SessionMalformedAttributeTest::hugeLoopStartIsClampedOnSetAndOnLoad() Compared values are not the same
   Actual   (slot.loopStart()): 2147483647
   Expected (1 << 30)         : 1073741824
```

### GREEN (with the fix)

```sh
cmake --build build --target zene SessionPlaybackTest SessionMalformedAttributeTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-388-port.r2/logs/build-2-green.log 2>&1; echo EXIT=$?
```
EXIT=0 (`build-2-green.log`; `zene` rebuilt too, because a header changed).

```sh
cd build/tests && ctest -R '^(SessionPlaybackTest|SessionMalformedAttributeTest)$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-388-port.r2/logs/test-2-green.log 2>&1; echo EXIT=$?
```
EXIT=0 — `100% tests passed out of 2`.

Case-level run, so the new cases themselves are visible (`test-3-green-cases.log`):

```sh
cd build/tests && ./SessionPlaybackTest aHugeCellStartSaturatesInsteadOfWrapping > .../test-3-green-cases.log 2>&1; rc1=$?; echo EXIT1=$rc1 >> .../test-3-green-cases.log; ./SessionMalformedAttributeTest hugeLoopStartIsClampedOnSetAndOnLoad anOrdinaryLoopStartLoadsExactlyAsSaved >> .../test-3-green-cases.log 2>&1; rc2=$?; echo EXIT2=$rc2 >> .../test-3-green-cases.log; echo EXIT1=$rc1 EXIT2=$rc2
```
EXIT1=0, EXIT2=0 — `PASS` for all three cases.

### Reverse-patch proof (step 4b)

```sh
git diff -- include/SessionModel.h src/core/SessionClip.cpp src/core/SessionPlayback.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-388-port.r2/logs/fix.patch; echo DIFF=$?
git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-388-port.r2/logs/fix.patch; echo REVERSE_APPLY=$?
```
DIFF=0, REVERSE_APPLY=0 (`fix.patch`, 55 lines; `git diff --stat` on the three files was then empty and only the two test files stayed modified).

```sh
cmake --build build --target zene SessionPlaybackTest SessionMalformedAttributeTest -j4 > .../build-4-reverted.log 2>&1; rc=$?; echo EXIT=$rc >> .../build-4-reverted.log
```
EXIT=0.

```sh
cd build/tests && ./SessionPlaybackTest aHugeCellStartSaturatesInsteadOfWrapping > .../test-8-red-reverted.log 2>&1; rc1=$?; ...; ./SessionMalformedAttributeTest hugeLoopStartIsClampedOnSetAndOnLoad anOrdinaryLoopStartLoadsExactlyAsSaved >> .../test-8-red-reverted.log 2>&1; rc2=$?
```
EXIT1=**1**, EXIT2=**1** (`test-8-red-reverted.log`): the same wrapped `-2147483549` and the same `2147483647` vs `1073741824`.

```sh
git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-388-port.r2/logs/fix.patch; echo REAPPLY=$?
```
REAPPLY=0.

```sh
cmake --build build --target zene SessionPlaybackTest SessionMalformedAttributeTest -j4 > .../build-5-restored.log 2>&1; rc=$?; echo EXIT=$rc >> .../build-5-restored.log
```
EXIT=0.

```sh
cd build/tests && ./SessionPlaybackTest aHugeCellStartSaturatesInsteadOfWrapping > .../test-9-green-restored.log 2>&1; rc1=$?; ...; ./SessionMalformedAttributeTest hugeLoopStartIsClampedOnSetAndOnLoad anOrdinaryLoopStartLoadsExactlyAsSaved >> .../test-9-green-restored.log 2>&1; rc2=$?
```
EXIT1=0, EXIT2=0 — three `PASS` lines (`test-9-green-restored.log`).

### Family tests

```sh
cmake --build build --target SessionModelTest SessionPlaybackRenderTest SessionSchedulerTest SessionSchedulerRenderTest SessionFollowTest SessionSceneFollowTest SessionTransitionsTest SessionAudioCellPlaybackTest ControlSessionRecordLandPlaybackTest ProjectVersionTest ScenesUpconvertTest SessionCheckpointTest -j4 > .../build-3-family.log 2>&1
```
EXIT=0.

```sh
cd build/tests && ctest -R '^(SessionModelTest|SessionPlaybackTest|SessionPlaybackRenderTest|SessionSchedulerTest|SessionSchedulerRenderTest|SessionFollowTest|SessionSceneFollowTest|SessionTransitionsTest|SessionAudioCellPlaybackTest|ControlSessionRecordLandPlaybackTest|ProjectVersionTest|ScenesUpconvertTest|SessionCheckpointTest|SessionMalformedAttributeTest)$' --output-on-failure > .../test-7-family.log 2>&1
```
EXIT=0 — `100% tests passed out of 14`.

```sh
cmake --build build --target SessionCommandArgsTest SessionTuningTest SessionTuningPublicationTest SessionCheckpointBudgetTest SessionPerformTest SessionSubSceneTest SessionSyncActionTest SessionAudioRecorderTest SessionAudioRecordTest SessionArrangementRecordTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest -j4 > .../build-6-family2.log 2>&1
```
EXIT=0.

```sh
cd build/tests && ctest -R '^(SessionCommandArgsTest|SessionTuningTest|SessionTuningPublicationTest|SessionCheckpointBudgetTest|SessionPerformTest|SessionSubSceneTest|SessionSyncActionTest|SessionAudioRecorderTest|SessionAudioRecordTest|SessionArrangementRecordTest|ControlSessionRecordLandTest|ControlSessionRecordLandUndoTest)$' --output-on-failure > .../test-10-family2.log 2>&1
```
EXIT=0 — `100% tests passed out of 12`.

Not run: the eight GUI session test binaries (`SessionGridViewTest`,
`SessionGridRecordTest`, `SessionLibrarySaveTest`, `SessionCellPlaybackMenuTest`,
`SessionTransportBarTest`, `SessionSubSceneGridTest`, `SessionTuningMenuTest`,
`AbletonLinkSessionTest`) are not built in this tree; the earlier broad run
(`test-4-family.log`, EXIT=8) listed them as `Not Run` for exactly that reason.
The change adds no GUI path and no command, so they cannot be reached by it.

### Gates

```sh
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-388-port > /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-388-port.r2/logs/gate-1-feature-check.log 2>&1; echo EXIT=$?
```
EXIT=0 (`gate-1-feature-check.log`, unpiped):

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

Registration: `include/SessionModel.h` (`tests/fork-sources.txt:1439`),
`src/core/SessionClip.cpp` (`:2293`), `src/core/SessionPlayback.cpp` (`:2297`)
and both test files (`tests/src/core/SessionPlaybackTest.cpp:3088`,
`tests/src/core/SessionMalformedAttributeTest.cpp:3657`) were already
registered; no new product file was added, so neither list file changed.

## Self-check

The procedure's ASK items, answered with the evidence above.

1. **Does the regression test fail with the product change reverted, and pass
   restored?** Yes. Reverted: `test-8-red-reverted.log`, EXIT1=1 and EXIT2=1,
   with the wrapped `-2147483549` and the unclamped `2147483647`. Restored:
   `test-9-green-restored.log`, EXIT1=0 and EXIT2=0. The whole cycle ran twice
   (`test-1-red.log` EXIT=8 before any fix; `test-2-green.log` EXIT=0 after).
2. **Is the test deterministic?** Yes. No sleeps, no wall clock, no threads: the
   scheduler takes injected `SessionClockContext` positions
   (`clock(0)`, `clock(100)`) through `processAudio`, and the model test parses a
   fixed XML string. No test was skipped or weakened; no `QSKIP`/`QEXPECT_FAIL`
   was added.
3. **Is the fix at the cause and complete?** It is applied at both ends of the
   value: the model (setter plus `restoreState`, covering the control path at
   `src/core/ControlCommandsSession.cpp:207` and the saved attribute at
   `src/core/SessionClip.cpp:226`) and the audio-thread consumer
   (`src/core/SessionPlayback.cpp:198-201`, the only producer of
   `positionTicks`). Siblings checked: the audio-frame conversion
   (`src/core/ClipAudioLoop.cpp:126`, int64 and already window-checked) and
   `loopLength` (divisor behind a `> 0` guard).
4. **No collateral damage?** `loop_start` still accepts 0..0x7fffffff
   (`src/core/ControlCommandsSession.cpp:497` unchanged): a large request is
   clamped, not refused, and a negative loop start is kept exactly as before
   (asserted in `hugeLoopStartIsClampedOnSetAndOnLoad`). An ordinary project
   loop start round-trips unchanged
   (`anOrdinaryLoopStartLoadsExactlyAsSaved`, and `ProjectVersionTest`,
   `ScenesUpconvertTest`, `SessionModelTest` pass in `test-7-family.log`).
   Behaviour for every value <= 1<<30 is identical: the playback guard only
   triggers when `start > INT_MAX - position`.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)
   or the intended contract that shows it."** Not applicable — the verdict is
   FIXED. The pre-fix code is cited above at the line numbers this branch had
   before the change, and the original fix `cfdb70ee75` is not an ancestor of
   this branch (`git merge-base --is-ancestor cfdb70ee75 HEAD`, exit 1).
6. **Realtime / undo / commands (extra, from the definition of done).** Nothing
   new runs on the audio thread except two integer comparisons and a subtraction
   in `playbackForColumn`; no allocation, free, lock, wait, log or signal was
   added. No undo step was touched (the setter keeps the same single checkpoint
   the caller already takes). No control command was added or changed, so the
   ControlCommandsSnapshot canary does not move.

## Other findings

- `ControlSessionTransitions` fails in this tree, and not because of this
  change: `tests/control-session-transitions.py` fails the two "sounds" checks
  ("the launched MIDI cell sounds", "the landed clip sounds in the arrangement")
  because the project names a missing instrument module —
  `"missing_devices":[{"identity":"tripleoscillator", ... "the instrument
  plug-in module was not found or could not be created"}]` in
  `test-6-transitions-direct.log` (EXIT=1). Pre-existing environment gap; the
  fix does not touch rendering or plugin loading.
- The broad `ctest -R 'Session|ProjectVersion|ScenesUpconvert'` run
  (`test-4-family.log`, EXIT=8) reports 33 `Not Run` entries purely because
  those test binaries were not built in this tree at that point; the ones that
  matter for this change were built and pass (12/12 and 14/14 above).
