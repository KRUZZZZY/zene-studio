FIXED

# Cluster 5200-port - "Port: MPE pressure and timbre leak into later notes"

5200-port: FIXED

## Verdict and cause (REAL on this branch)

Channel pressure and CC74 are per-channel receiver state. A note carrying MPE expression sends them after
its note-on (`src/core/NotePlayHandle.cpp:244,252` scalar sends in `sendMpeExpressionMidi`, and the stream
points at `src/core/MpeExpressionStreamPlayback.cpp:195,200`). On this branch before the fix nothing took
them back: `HEAD:src/core/NotePlayHandle.cpp:218-224` returned early for a note without expression ("no
reset of whatever the instrument's own channel state already is"), so a later expressionless note on the
same receiver channel inherited the earlier note's pressure and timbre.

The fix was designed, reviewed and accepted on `bugs/qwen-5200` (commits `2b20761c19`, `2e2fe9ec00`; the
round-3 review in run `5200.review.r2` returned ACCEPT-NOTE). Neither commit is an ancestor of this branch
(`git merge-base --is-ancestor <c> HEAD` -> not in HEAD for both), and none of its symbols existed here
(fff search for `processMpeExpressionOutEvent`/`MpeTimbreController` senders found only the old
`processOutEvent` calls). This job ports that fix to the train-76 base.

## Fix (ported, same design)

Product diff = `git diff aa880033c2 2e2fe9ec00` minus the old report, applied with `git apply --3way`.
All product files applied cleanly except one header conflict (both sides added private members beside
`m_mpeExpression`; resolved by keeping this branch's cluster-3192 `m_mpeLive` atomics AND the 5200 owner tables).

- `InstrumentTrack` keeps lock-free per-axis owner state (`MpeAxisOwner { Neutral, NoteExpression, Other }`,
  `std::atomic<std::uint8_t>[16][2]`) keyed by the receiver channel the instrument got the event on
  (`m_mpeInstrumentOwner`) and by the event channel for the external MIDI port (`m_mpePortOwner`),
  `include/InstrumentTrack.h`.
- Note-expression sends go through `InstrumentTrack::processMpeExpressionOutEvent`
  (`src/tracks/InstrumentTrack.cpp:852`); every other pressure/CC74 (articulation, CC models, automation via
  `sendChannelEvent`, live input via `forwardLiveEventToInstrument` at `:716`/`:779`) marks `Other`.
- `NotePlayHandle::play()` passes `!hasMpeExpression()` as `clearStaleExpression`
  (`src/core/NotePlayHandle.cpp:358`); `sendNoteOn` calls `clearStaleInstrumentExpression` BEFORE the
  note-on on the channel the note-on actually takes (`src/tracks/InstrumentTrackNotes.cpp:401`), and
  `processOutEventImpl` does the same for the port (`src/tracks/InstrumentTrack.cpp:903`). Each axis is
  taken back by a CAS `NoteExpression -> Neutral` (`:797`) and only then is the neutral value sent.
- Unchanged: an expressive note's own send order, note-off (sends nothing; release tails keep expression),
  pitch bend, saved data, control commands (none added).

Realtime: the new audio-thread work is relaxed atomic loads/stores/CAS on fixed arrays and `MidiEvent`
POD sends that the note-on path already makes - no allocation, lock, wait, logging or signal. Concurrency:
the owner slots are written from the audio thread and the MIDI-input thread without a lock; a live write
racing the CAS can reach the receiver in either order, which is what two unsynchronised writers to one MIDI
channel already do. TSan does not run on this box; this is reasoned from the design, not measured.

Test fixture: `tests/src/plugins/MpeTestConsumer.cpp` gained a `retainstate` mode (a receiver that keeps
channel state, as real MPE instruments do) and `ConsumerProbe::stateAtNoteOn`
(`tests/src/plugins/MpeConsumerProbe.h`); conflict with this branch's atomic `m_loggedEvents`/`m_held` was
resolved by keeping this branch's `clearlog` code and adding the `retainstate` block.

Regression tests (`tests/src/core/MpePlaybackTest.cpp`):
- `anExpressionlessNoteDoesNotInheritThePreviousNotesExpression` (:1007) - the reported bug.
- `aLiveControllerWrittenAfterAnExpressiveNoteIsKept` (:1071), `aCc74ArticulationOnAnExpressionlessNoteIsKept`
  (:1096), `aPartChannelSharedByTwoInputChannelsIsReset` (:1122) - the three round-2 review points.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5200-port.r3/logs)

`$L` = that log folder. (`build-1..3`, `test-1..4` and `fix.patch.prev-session` there are leftovers from an
earlier, uncommitted session and are not evidence for this report.)

| step | command | EXIT |
|---|---|---|
| port | `git apply --3way $L/port-source.patch > $L/apply-1.log` | 1 (3 conflicted files, resolved by hand as above) |
| green build | `cmake --build build --target zene MpePlaybackTest ArticulationPlaybackTest InstrumentRoutingTest -j4 > $L/build-4.log 2>&1` | 0 |
| green test | `ctest -R '^(MpePlaybackTest\|ArticulationPlaybackTest\|InstrumentRoutingTest)$' --output-on-failure > $L/test-5.log 2>&1` | 0 ("100% tests passed out of 3") |
| 4b reverse | `git diff -- <6 product files> > $L/fix.patch && git apply -R $L/fix.patch` | 0 |
| red build | `cmake --build build --target zene MpePlaybackTest -j4 > $L/build-5.log 2>&1` | 0 |
| red test | `ctest -R '^MpePlaybackTest$' --output-on-failure > $L/test-6.log 2>&1` | 8 |
| 4b restore | `git apply $L/fix.patch` | 0 |
| green build | `cmake --build build --target zene MpePlaybackTest -j4 > $L/build-6.log 2>&1` | 0 |
| green test | `ctest -R '^MpePlaybackTest$' --output-on-failure > $L/test-7.log 2>&1` | 0 ("100% tests passed out of 1") |

Red run (test-6.log), the four new cases fail on their behavioural assertions:
```
FAIL!  : MpePlaybackTest::anExpressionlessNoteDoesNotInheritThePreviousNotesExpression() 'std::fabs( second - plain ) < 1e-6f' returned FALSE. (an expressionless note rendered at 0.47072 after an expr...
FAIL!  : MpePlaybackTest::aLiveControllerWrittenAfterAnExpressiveNoteIsKept() Compared values are not the same
FAIL!  : MpePlaybackTest::aCc74ArticulationOnAnExpressionlessNoteIsKept() Compared values are not the same
FAIL!  : MpePlaybackTest::aPartChannelSharedByTwoInputChannelsIsReset() Compared values are not the same
Totals: 16 passed, 4 failed, 0 skipped, 0 blacklisted, 487ms
```
(The plain note is expected at 0.25; without the fix it rendered at 0.47072 - the inherited pressure.)

Wider family (the changed header `include/InstrumentTrack.h` reaches every track test). These were run with the fix applied:

| command | EXIT |
|---|---|
| `cmake --build build --target zene <19 Mpe/Layer/Articulation/InstrumentRouting/InstrumentTrack tests> -j4 > $L/build-7.log 2>&1` | 2 (`No rule to make target 'LayerZoneEditFormTest'`: ctest lists it, but it has no build target) |
| same command without LayerZoneEditFormTest `> $L/build-7b.log 2>&1` | 0 |
| `ctest -R '^(MpeExpressionTest\|MpeInputPathTest\|MpeNoteStorageTest\|MpeSameKeyChannelsTest\|MpeStreamSnapshotTest\|MpePlaybackTest\|MpeSynthExpressionTest\|MpeInputActionTest\|ModulationLayerValueTest\|ModulationLayerTest\|ModulationLayerProjectRoundTripTest\|InstrumentLayersCommandsTest\|InstrumentLayerZonePublishTest\|LayerRoutedBusMixTest\|InstrumentRoutingTest\|ArticulationPlaybackTest\|ArticulationMapEditorTest\|InstrumentTrackRenderPathTest)$' --output-on-failure > $L/test-8.log 2>&1` | 8 ("94% tests passed, 1 tests failed out of 18") |
| `cmake --build build --target audiofileprocessor InstrumentLayerZonePublishTest -j4 > $L/build-8.log 2>&1` | 0 |
| `ctest -R '^InstrumentLayerZonePublishTest$' --output-on-failure > $L/test-9.log 2>&1` | 0 ("100% tests passed out of 1") |

The one test-8 failure was environmental. `InstrumentLayerZonePublishTest` failed its precondition
`'!m_device.isEmpty()' ... (no loadable instrument: build the instrument plugins (e.g. the audiofileprocessor target))`
(InstrumentLayerZonePublishTest.cpp:391/432/500). After the plugin was built it passed (test-9).

Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-1.log 2>&1` -> EXIT=0:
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
Registration: the four inherited files changed (`include/InstrumentTrack.h`, `include/NotePlayHandle.h`,
`src/core/NotePlayHandle.cpp`, `src/tracks/InstrumentTrack.cpp`) got a cluster 5200-port reason line in
`tests/upstream-modifications.txt`. The other changed files are already listed in `tests/fork-sources.txt`.

## Self-check

- **RED fails / GREEN passes:** With the product fix reverted (`git apply -R $L/fix.patch` EXIT 0, build-5 EXIT 0),
  `ctest -R '^MpePlaybackTest$'` EXIT 8. All four new cases fail on their behavioural assertions; the
  reported one fails because an expressionless note rendered at 0.47072 against the plain 0.25. With the fix re-applied
  (`git apply $L/fix.patch` EXIT 0, build-6 EXIT 0), it is EXIT 0.
- **Deterministic:** The tests render blocks synchronously through `renderBlock()` on the test thread and
  read the in-process `MpeTestConsumer` probe (`value`, `eventCount`, `stateAtNoteOn`). Expression values,
  channels and offsets are injected (for example `MpeNoteExpression{ 0, 64, 32 }`, and the live pressure is sent straight to
  `handleMidiEvent`). A scan of MpePlaybackTest.cpp lines 1000 and up found no sleep, chrono, qWait, QTimer, thread, QSKIP or
  QEXPECT_FAIL.
- **At the cause and complete:** Every pressure/CC74 path into the instrument or port records an owner.
  The note scalar sends (`NotePlayHandle.cpp:244,252`) and the stream sends (`MpeExpressionStreamPlayback.cpp:195,200`)
  record NoteExpression. `sendChannelEvent` and `sendToParts` (articulation, CC models, automation) and live
  `processInEvent` -> `forwardLiveEventToInstrument` (`InstrumentTrack.cpp:716,779`) record Other. The
  cluster-3192 live MPE path on this branch (`applyLiveMpeExpression` -> `sendMpeExpressionMidi`) also goes
  through the NoteExpression entry point. A fff search of `handleMidiEvent(` found the other direct callers
  only in `InstrumentTrackNotes.cpp`, and those calls send note-on/off events, not pressure or CC74. Both receivers
  (instrument and external MIDI port) are cleared, and so are MIDI-part channels. The family tests and ArticulationPlaybackTest pass.
- **No collateral damage:** Nothing is saved or loaded differently. The owner tables are runtime-only and
  value-initialised Neutral, so a project that never captured expression sends nothing new. A neutral value
  is sent only where the engine's own expression is still standing. No limit or check was added, and no control
  command was added.
- **ALREADY-FIXED / FALSE-POSITIVE:** Not applicable (the verdict is FIXED). This branch lacked the fix
  (`HEAD:src/core/NotePlayHandle.cpp:218-224`, and `2e2fe9ec00` is not an ancestor of HEAD).

Delegation: Haiku (1) ran the green build and test, the 4b reverse/red and the re-apply/green runs (build-4..6,
test-5..7). Haiku (2) ran the 18-test family and the feature_check gate (build-7/7b, test-8, gates-1). Haiku (3)
built audiofileprocessor and reran InstrumentLayerZonePublishTest (build-8, test-9). I did the port, the
conflict resolution, the review and this report myself. Sonnet was not used: the fix was an accepted
design ported with `git apply --3way`, and the three conflicts were small enough to resolve faster than to
specify.

## Prevent recurrence

Root cause: an entry point (`processOutEvent`) that cannot tell the engine's own per-note expression from
any other channel-state write. The port routes every note-expression pressure/CC74 through
`processMpeExpressionOutEvent`; the sibling paths into the instrument (`sendChannelEvent`, `sendToParts`,
live `processInEvent`) all record ownership. Pitch bend is not channel state the engine leaves behind for a
built-in synth (applied as the note's frequency ratio), so it is out of scope, as in the accepted fix.
Follow-up proposal (not done here): a unit check that any new `MidiChannelPressure`/CC74 send from
`src/core/NotePlayHandle*`/`MpeExpression*` uses `processMpeExpressionOutEvent`.

## Other findings

None.
