FIXED

# Cluster new-p10-243-port — Port: The reported MTC “nibble” is the whole quarter-frame byte

**Verdict: FIXED (REAL, ported)** — the fix for `new-p10-243` exists on branch
`bugs/qwen-new-p10-243` (commit `2ade4e040b`) but is not an ancestor of this
worktree's HEAD (`7c6da9819`, train-71): `git merge-base --is-ancestor
2ade4e040b HEAD` exited 1 this session. This branch still had the defect, so
the fix is ported here.

## Evidence (file:line, this tree, pre-fix)

- Contract: `include/MidiClock.h:172-173` documents `lastTimeCode()` as
  "The last MTC quarter-frame nibble received; -1 when none", while
  `include/MidiClock.h:145-146` documented `received()`'s payload as an "MTC
  quarter-frame nibble".
- Defect: `src/core/MidiClockTracker.cpp:202` (pre-fix) stored the whole
  payload: `m_timeCode.store(static_cast<int>(value))` — no decode.
- Both input paths hand `received()` the raw F1 data byte, not a nibble:
  - Raw clients: `src/core/midi/MidiClient.cpp:368` stores `data & 0x7F` for
    the one-byte F1 message, `:381` reads `m_commonBuffer[0]`.
  - ALSA sequencer: `src/core/midi/MidiAlsaSeq.cpp:909-914`
    (`sequencerClockValue()`) returns `ev->data.control.value & 0x3FFF` for
    `SND_SEQ_EVENT_QFRAME` (`:902`), passed on at `:1019`.
  - Both funnel through `MidiClock::handleInputMessage`
    (`src/core/MidiClock.cpp:638-650`), which forwards to
    `m_tracker.received(...)` after its source gate — so the decode belongs
    in the tracker, the one choke point.
- Consumer: `src/core/MidiClockState.cpp:112` publishes it as
  `slave.time_code`; schema at `src/core/ControlCommandsClock.cpp:358`.
  `time_code` is not persisted to any project file, so saved projects are
  unaffected.
- Mechanism (RED below): F1 data byte `0x25` (frame part 2 in bits 4-6,
  value 5 in bits 0-3) was reported as `37`.

## Fix (the cause, one place)

- `src/core/MidiClockTracker.cpp:201-206` — `value & 0x0F` with a comment
  stating the F1 bit layout. Masking is idempotent for callers that already
  send a nibble (0-15 reported exactly as before).
- `include/MidiClock.h:145-147` — `received()` doc now says what callers
  actually send: an F1 data byte whose low nibble is the value and whose
  bits 4-6 name the frame part. `lastTimeCode()` (`:172-173`) keeps its
  wording, which the fix now makes true. Comment-only header change.
- Siblings checked, unchanged: `SongPosition` in the same switch still
  stores its full 14-bit beat count (asserted 97 by the existing
  `MidiClockTest` slot). The output side (`clockEventOf`,
  `src/core/MidiClock.cpp:501-502`) never emits a TimeCode (no
  `emitMessage(TimeCode,...)` caller exists) and is untouched. No schema,
  snapshot, command or persistence change, so
  `tools/mcp-zene-control/.../commands_snapshot.json` does not move.

## Test matrix

- Normal path: F1 `0x25` through the real byte assembler
  (`NamingRawClient::feed` → `parseData()`) → tracker and the
  `clock.get_state` reply (`slaveJson().time_code`) both report 5.
- Range ends: `0x0F` → 15; `0x70` (frame part 7, value 0) → 0.
- No message yet: a fresh tracker reports the `-1` sentinel.
- Overwrite/direct path: `received(TimeCode, 0x3A, 1000)` → 10.
- Sibling: `SongPosition` 97 still stored whole (`MidiClockTest` existing
  slot, retargeted only for its TimeCode expectation `0x12`→`0x02`).
- Reconfiguration/source gate: unchanged in `MidiClock::handleInputMessage`
  (`src/core/MidiClock.cpp:644-649`); covered by the existing
  `MidiClockSourceTest` source slots in the family run.
- Audio-thread/realtime: `received()` runs on the MIDI reader thread; the
  change is one `& 0x0F` plus the existing atomic store — no allocation,
  lock, wait, log or Qt call added. The header change is a comment.
- Platforms: plain integer arithmetic; no platform or Qt-version API.

## Commands run and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-243-port.r2/logs`.
EXIT is the unpiped status of each command.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| RED build (test added, product untouched) | `cmake --build build --target MidiClockSourceTest -j4` | `build-1-red.log` | 0 |
| **RED** | `./MidiClockSourceTest theReportedTimeCodeIsTheQuarterFrameNibble` (from `build/tests`) | `test-1-red.log` | **1** (`Actual 37`, `Expected 5`, `Loc: MidiClockSourceTest.cpp(558)`) |
| GREEN build | `cmake --build build --target zene MidiClockTest MidiClockSourceTest MidiClockCaptureOutputTest MidiClockMenuTest -j4` | `build-2-green.log` | 0 |
| **GREEN** slot | `./MidiClockSourceTest theReportedTimeCodeIsTheQuarterFrameNibble` | `test-2-green-slot.log` | **0** |
| family | `ctest -R MidiClock --output-on-failure` (from `build/tests`) | `test-3-family-green.log` | **0** (`100% tests passed out of 6`) |
| step 4b patch | `git diff -- src/core/MidiClockTracker.cpp include/MidiClock.h > <logs>/fix.patch` | `fix.patch` | 0 |
| step 4b revert | `git apply -R <logs>/fix.patch` | — | 0 |
| step 4b build, unfixed | `cmake --build build --target zene MidiClockTest MidiClockSourceTest MidiClockCaptureOutputTest MidiClockMenuTest -j4` | `build-3-4b-unfixed.log` | 0 |
| **step 4b RED** | `./MidiClockSourceTest theReportedTimeCodeIsTheQuarterFrameNibble` | `test-4-4b-red.log` | **1** (`Actual 37`, `Expected 5`) |
| step 4b restore | `git apply <logs>/fix.patch` | — | 0 |
| step 4b build, fixed | `cmake --build build --target zene MidiClockTest MidiClockSourceTest MidiClockCaptureOutputTest MidiClockMenuTest -j4` | `build-4-4b-refixed.log` | 0 |
| **step 4b GREEN** | `./MidiClockSourceTest theReportedTimeCodeIsTheQuarterFrameNibble` | `test-5-4b-green.log` | **0** |
| family, final | `ctest -R MidiClock --output-on-failure` | `test-6-family-final.log` | **0** (`100% tests passed out of 6`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-feature-check.log` | **0** (`RESULT: PASS`) |

Build commands above were run from the worktree root with output redirected
to the named log in the log folder; test failures/successes quoted are from
the logs named.

The two `MidiClockTest` assertions that encoded the raw byte were
retargeted to the documented nibble with no assertion removed
(`trackerReportsSongPositionAndTimeCode`: `0x12`→`0x02`;
`systemCommonPayloadsLandInTheSlotsCompletionReads`: `0x25`→`0x05`,
`0x3A`→`0x0A`). `MidiClockTest.cpp` gained no lines (in-place value/comment
edits only, 830 lines total as before).

## Gates

`feature_check.py` (`gate-feature-check.log`, EXIT 0): fork-sources,
all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures all `exit 0`; complexity and file-length "no new
item in your files"; `RESULT: PASS`.

Registration: `src/core/MidiClockTracker.cpp`, `include/MidiClock.h`,
`tests/src/core/MidiClockTest.cpp` and `tests/src/core/MidiClockSourceTest.cpp`
are already entries in `tests/fork-sources.txt` (verified this session), so
no list file changed. No header declaration changed (comment only); every
target including `include/MidiClock.h` in the family (`zene`,
`MidiClockTest`, `MidiClockSourceTest`, `MidiClockCaptureOutputTest`,
`MidiClockMenuTest`) was rebuilt.

## Self-check

- **Regression test fails without the fix, passes with it**: step 4b above —
  `test-4-4b-red.log` EXIT 1 (`Actual 37`, `Expected 5`) with only the two
  product files reverted via `git apply -R fix.patch` (EXIT 0);
  `test-5-4b-green.log` EXIT 0 after `git apply fix.patch` (EXIT 0). The
  earlier RED (`test-1-red.log`, EXIT 1) was written test-first against the
  untouched product.
- **Deterministic**: no wall clock, sleeps, threads or `QSKIP`/`QEXPECT_FAIL`
  (none added — the slot is a plain `QCOMPARE` slot). Bytes are injected
  through the real assembler and a literal timestamp `1000`; `initTestCase`
  stops the audio device (`MidiClockSourceTest.cpp:162`), as sibling slots
  do, so no device period can interleave.
- **Fix at the cause and complete**: decode in `MidiClockTracker::received()`,
  the single function both input paths call (raw assembler and ALSA
  `SND_SEQ_EVENT_QFRAME`, through `MidiClock::handleInputMessage`). Sibling
  `SongPosition` untouched and still asserted; no other `lastTimeCode()`
  expectation exists in the tree (searched `received(...TimeCode...)` /
  `lastTimeCode()` / `time_code` — only the retargeted slots, the new slot,
  the consumer and its schema).
- **No collateral damage**: `value & 0x0F` is idempotent for nibble-only
  values 0-15; no limit/check added; `time_code` is not persisted (only the
  live `clock.get_state` reply names it), so old projects load as before;
  behaviour outside the TimeCode payload is unchanged.
- **Realtime/undo/commands**: no new allocation/free/lock/wait/log on any
  thread; no undo path touched; no control command added or changed
  (schema and snapshot untouched, `git status` shows only the four source/
  test files plus this report).
- **ALREADY-FIXED/FALSE-POSITIVE**: not applicable — verdict FIXED; the
  pre-fix contract/defect pair is quoted above (`include/MidiClock.h:172`
  vs `src/core/MidiClockTracker.cpp:202` pre-fix), and the ancestor check
  above proves the original fix was absent from this branch.

## Other findings

1. The ALSA-sequencer hardware path (`SND_SEQ_EVENT_QFRAME`) could not be
   exercised on this machine (no sequencer client for the tests to send to).
   Its payload reaches the same `received()` call where the decode now
   sits, but the live hardware path itself is unverified here.
2. The original `new-p10-243` run reported a pre-existing
   `ControlClockCommands` failure unrelated to MTC; it was not re-run in
   this port lane, so its state on this branch is unverified here. This
   change does not touch the session-capture/`clock_sync` path.
