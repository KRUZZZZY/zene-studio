ALREADY-FIXED

# Cluster new-p8-118: negative DAWproject timeline times

## Verdict evidence

The finding (clip `time="-1"` reads successfully, placed before the origin) is
already fixed on this branch by commit `4ff68987d2` "Fix cluster new-p10-97
negative DAWproject times" (`git merge-base --is-ancestor 4ff68987d2 HEAD`
EXIT=0, seen this session). That commit's report is
`docs/qwen-fixes-2026-10/cluster-new-p10-97.md`.

Current code paths, all rejecting negative values with `state.error` set
(which fails `parseDocument`, `src/core/DawProjectRead.cpp:385`):

- `src/core/DawProjectReadShared.h:238-248` — `ticksFromBeats()` refuses
  `beats < 0.0` ("the document contains a negative timeline value %1, which
  this engine cannot read back") and returns 0. Every timeline field below
  converts through it.
- `src/core/DawProjectReadTracks.cpp:137-140` — note start/duration convert
  through `ticksFromBeats()`; `:132-135` additionally refuses a negative note
  duration directly.
- `src/core/DawProjectReadTracks.cpp:192-201` — clip `time`, `duration` and
  `playStart` all convert through `ticksFromBeats()`.
- `src/core/DawProjectRead.cpp:113-126` — `pointTime()` (tempo and metre map
  points) converts through `ticksFromBeats()` and returns false immediately
  when it set an error (`:123`); `parseAutomationPoints` propagates the
  refusal (`:190-193`).
- Writer contract the finding cites: `src/core/DawProjectWrite.cpp:124-132`
  `isSupportedTime()` requires finite, non-negative beats, applied to clip
  time/duration/playStart, note time/duration and map-point times
  (`:153-187`), so a negative value the reader accepted could not be written
  back — exactly the inconsistency the finding names, now closed by the
  reader refusing it too.

No product change was needed. The only change in this commit is expanded
test coverage (below); the product tree is byte-identical to the branch tip
for `src/core/DawProjectReadShared.h` after the temporary revert was
re-applied (see Commands).

## Test matrix and regression test

Existing test `negativeTimelinePositionsAreRefusedByReader`
(`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:2204`, from
new-p10-97) covered negative clip time, note time and tempo map-point time.
This commit extends its fixture list with the remaining siblings of the same
conversion, all deterministic XML fixtures through the real reader
`dawProjectModelFromXml`, no timers/sleeps/races:

- negative clip duration (`duration="-1"`)
- negative clip playStart (`playStart="-1"`)
- negative note duration (`duration="-1"`)
- negative metre map-point time (`TimeSignaturePoint time="-1"`)
- tiny negative clip time (`time="-0.001"`, rounds to tick 0 but is still
  `< 0.0`, so it must refuse rather than silently become 0)

Normal path is covered by the same test binary's other tests (valid models
still read/write/apply; the whole `DawProjectInterchangeRoundTripTest`
family passes, below). No audio-thread code is touched (reader/test only),
so no realtime, undo or command-surface change; no new control commands.

## Commands (copied from this session's logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-118.r1/logs`

- Baseline (unmodified product, original test):
  `cmake --build build --target DawProjectInterchangeRoundTripTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` EXIT=0;
  `ctest -R DawProjectInterchangeRoundTripTest --output-on-failure > .../test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) EXIT=0.
- Expanded test on unmodified product code:
  build-2.log EXIT=0; test-2.log EXIT=0 — i.e. all five new sibling fixtures
  are already refused by the current reader.
- RED proof that the test catches the bug (4b analogue for an
  already-fixed verdict): the new-p10-97 negative check in
  `ticksFromBeats()` was temporarily removed
  (`git diff -- src/core/DawProjectReadShared.h > .../remove-negative-check.patch` EXIT=0),
  then build-3.log EXIT=0 and test-3.log EXIT=8 with
  `FAIL! : DawProjectInterchangeRoundTripTest::negativeTimelinePositionsAreRefusedByReader() '!dawProjectModelFromXml(xml, &model, &report, &error)' returned FALSE. (negative clip time was accepted: )`,
  Totals: 69 passed, 1 failed. Restored with
  `git apply -R .../remove-negative-check.patch` EXIT=0.
- GREEN (restored product): build-4.log
  (`cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4`) EXIT=0;
  test-4.log EXIT=0 (1/1 ctest passed).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1; echo EXIT=$?` EXIT=0, RESULT: PASS (8/8 PASS, "no new item in your files" for complexity/file-length).

## Self-check

- Verdict is ALREADY-FIXED with proof: ancestor commit `4ff68987d2`
  (new-p10-97) plus the current refusal at
  `src/core/DawProjectReadShared.h:240-248`; not a claim from memory.
- Regression test fails without the fix and passes with it: removing the
  `ticksFromBeats()` negative check makes
  `negativeTimelinePositionsAreRefusedByReader` FAIL (test-3.log EXIT=8);
  with it present the full family passes (test-4.log EXIT=0). The temporary
  removal was fully re-applied, so the committed product code is unchanged.
- Complete / siblings checked: clip time, clip duration, clip playStart,
  note time, note duration, tempo map-point time, metre map-point time —
  every reader path that converts a timeline attribute goes through
  `ticksFromBeats()` (searched `doubleAttribute` in
  `src/core/DawProjectRead*.cpp`: the only other uses are volume/pan
  values, bounds-checked separately, and tempo values, range-checked in
  `tempoAccepted`). The apply layer is also safe for a hand-built model:
  clip/note starts and durations clamp into `[0, LastTick]`
  (`src/core/DawProjectSession.cpp:191-192,215-216,303`) and map points
  with a negative tick are refused by `TempoMap::validEvent`
  (`src/core/TempoMap.cpp:100`) via `addTempoPoints`/`addMeterPoints`.
- No collateral damage: no product code changed; old projects load exactly
  as before (valid documents unaffected — whole test family passes);
  `-0.0` is not `< 0.0` and still reads as 0, as before.
- Realtime/undo/commands: nothing on the audio thread; no undo or command
  change; no control commands added. Test is deterministic (inline XML
  fixtures, no wall-clock, sleeps or races) and has no skip markers.

## Other findings

- `src/core/DawProjectSession.cpp:301` applies a hand-built model's
  `playStart` via `dawProjectTicksFromBeats()` without the `[0, LastTick]`
  clamp its sibling clip/note starts use (`:215-216,303`), so a
  programmatic model with `playStart < 0` would set a negative clip start
  offset. This is not reachable from a file — the reader refuses negative
  `playStart` (covered above) and the only product caller of
  `applyDawProjectModel` feeds it reader-produced models — so it is left
  for the owner as defence-in-depth, not changed here.
