FIXED

# Cluster 2268 — MPE capture consumes internal CC74 events

`src/tracks/InstrumentTrack.cpp`, reported at `~:330` (historical). Every line number below is a
file I read in this session, on this branch, after the fix unless it is named as the pre-fix state.

## The finding, restated

With MPE input enabled and the track's MIDI output channel pointed at a member channel, turning the
track's own CC74 knob (the MIDI CC rack in the instrument window) updated the live-note timbre and
the event never reached the instrument. `trackMpeInputEvent()` handled expression events without
looking at `event.source()`, and internal events travel the same `processInEvent()` call.

## Verdict: REAL — code and reproduction

The two halves of the contract are both in the code:

- **The internal event is meant for the instrument.** `InstrumentTrack::processCCEvent()`
  (`src/tracks/InstrumentTrack.cpp:346-359`) turns each CC-rack knob into
  `processInEvent(MidiEvent(MidiControlChange, channel, cc, value, nullptr, MidiEvent::Source::Internal))`.
  Its own comment says why the source is stamped: "so we can know LMMS generated the event, not a
  controller, and can process it during the project export" (`:355-357`).
- **The MPE capture took it.** `MpeExpression::handleExpressionEvent()`
  (`src/core/midi/MpeExpression.cpp:293-313`) returns `true` for pitch bend, channel pressure, and
  CC74 (`MpeTimbreController`, `include/MpeExpression.h:42`) on any channel that is not the master
  channel (`MpeExpression.cpp:189-192`). The pre-fix `trackMpeInputEvent()` checked only
  `MpeExpression::isEnabled()`, so that "true" applied to internal events as well, and
  `processInEvent()`'s consume branch (`src/tracks/InstrumentTrack.cpp:586-592`) forwarded the event
  to the layers and returned — before the switch, and therefore before
  `instrument()->handleMidiEvent()` at `:721`. The CC74 was silently dropped for the instrument and
  for the export, and `publishLiveMpeExpression()` re-stamped every sounding MIDI-input note on that
  channel with the rack's value.

Reproduction is the RED run of the new test, below: `test-1-red.log`, `EXIT=8`, "Actual
(controlChangeCount(probe.probe(), MpeTimbreController)): 0 / Expected (1): 1".

## The fix (at the cause)

`src/tracks/InstrumentTrack.cpp:370-378`:

```cpp
	// Cluster 2268: MPE capture is the controller's own stream. An internal event is this
	// track's MIDI CC rack (processCCEvent), sent on the port's output channel exactly so the
	// instrument - and the project export - receive it; taking its CC74 as the note's timbre
	// swallowed the knob whenever that channel was a member channel. The live-input transform
	// draws the same line (handleInputTransform).
	if( event.source() != MidiEvent::Source::External )
	{
		return false;
	}
```

`MidiEvent` is `Source::External` unless a caller says otherwise (`include/MidiEvent.h:39-46`), and
`MidiPort::processInEvent()` copies the event and keeps the source (`src/core/midi/MidiPort.cpp:167-190`),
so live controller input still enters the capture exactly as before. The same line is already drawn
by the neighbouring live-input path, `InstrumentTrack::handleInputTransform()`
(`src/tracks/InstrumentTrackNotes.cpp:154-161`), which returns `false` for a non-`External` source.

Callers and siblings checked:

- `trackMpeInputEvent()` has exactly one caller, `processInEvent()` at `:586`. With the guard, an
  internal event takes the ordinary path: one `m_layers.forwardInEvent()` (`:595`) instead of the
  consume branch's one (`:590`), then the switch, then the instrument (`:721`). Layer forwarding
  still happens exactly once.
- **Every internal event in product code comes from `processCCEvent`.** `multi_grep
  'MidiEvent::Source::Internal'` over `src/` and `include/` matches only
  `src/tracks/InstrumentTrack.cpp:358`; the other hits are tests (`RackZoneFeedRunTest`,
  `InstrumentSetupUiTest`) which run with MPE off. So the guard cannot change any other product flow.
- **Sibling capture: `captureMpeReleaseVelocity()` (`:419`) / `releaseLiveNote()` (`:519`).** These
  read the same `MpeExpression` state but are reached only from `processInEvent`'s `MidiNoteOff`
  branch, and no product caller produces an internal note-off (the only internal producer makes
  control changes). They are left untouched: there is no internal event to gate, and adding a gate
  would change a value path no caller exercises.
- Master channel (`realOutputChannel() == 0`) is not a member channel, so the rack knob there was
  always delivered; block (d) of the test holds that unchanged.
- The disabled flag and every external gesture are unchanged: the guard sits after
  `MpeExpression::isEnabled()` and returns early only for non-`External` sources.

Realtime: the guard is one member read on the MIDI input path — no allocation, lock, wait, I/O or
log. No header, command, undo or serialisation change: nothing new is saved, so old projects load
and render exactly as before. `docs/MPE.md` §2.1 gained one sentence stating the external-only
scope (`docs/MPE.md:99-102`).

## The regression test

`tests/src/core/MpeInputPathTest.cpp:863` — `internalCc74OnAMemberChannelStillReachesTheInstrument`
(the existing test file for this area). It installs an in-process instrument probe
(`MidiRecordingProbe`, `tests/src/core/MpeInputPathTest.cpp:65-124`, same pattern as
`tests/src/core/InstrumentRoutingTest.cpp`), enables the track's CC rack, and points the port at
member channel 1.

Test matrix:

| Path | Case | Assertion |
|---|---|---|
| normal | external CC74 on a member channel | captured (`timbre == 32`), not forwarded (count 0) |
| failure (the bug) | rack CC74 on the same member channel | instrument receives one CC74 with value 64, channel 1, source `Internal`; capture still 32 |
| normal | rack CC1 on a member channel | delivered (never captured) |
| sounding note | rack CC74 while a MIDI-input note is held, before and after a render period | note timbre stays 32, capture stays 32 |
| unaffected sibling | rack CC74 with the port on master channel 0 | delivered, channel 0 |
| reconfiguration | output channel switched 2 -> 1 between blocks | the two channels behave differently, as before |
| exhaustion | not applicable: no queue, limit or bounded resource is touched | — |
| audio-thread constraints | the guard allocates/locks/logs nothing; the probe lives in the test only | — |
| platform | Qt 6 `QCOMPARE`/`QVERIFY` only, no POSIX path, no timing: values are read after synchronous calls | — |

Determinism: no sleeps, threads or clock reads. The test drives the real control
(`midiCCModel(...)->setValue()` -> `processCCEvent` -> `processInEvent`) and reads the probe after
each synchronous call; the only render step is the existing `renderOnePeriodOf()` helper, called on
the test thread. Control-change counts are measured as deltas, so the note's own expression send
during a render cannot mask the knob's delivery.

## Commands and exit codes (copied from the logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/2268.r1/logs/`.

| # | Command | Log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target MpeInputPathTest -j4` (test added, fix not yet) | `build-1-red.log` | 0 |
| 2 | `cd build/tests && ctest -R MpeInputPathTest --output-on-failure` | `test-1-red.log` | **8** (FAIL: 0 delivered, expected 1) |
| 3 | `cmake --build build --target MpeInputPathTest -j4` (with the fix) | `build-2-green.log` | 0 |
| 4 | `ctest -R MpeInputPathTest` — first green attempt | `test-2-green.log` | 8 (test-side count too strict: 4 vs 3, a note's own CC74 during render; test changed to deltas) |
| 5 | `cmake --build build --target MpeInputPathTest -j4` | `build-3-green2.log` | 0 |
| 6 | `ctest -R MpeInputPathTest` | `test-3-green2.log` | **0** |
| 7 | `cmake --build build --target MpeExpressionTest MpeNoteStorageTest MpePlaybackTest MpeStreamSnapshotTest MpeSynthExpressionTest InstrumentRoutingTest MidiInputTransformTest InstrumentLayersCommandsTest -j4` | `build-4-family.log` | 0 |
| 8 | `ctest -R 'Mpe\|InstrumentRoutingTest\|MidiInputTransformTest\|InstrumentLayersCommandsTest'` — `MpeInputActionTest` binary not yet built | `test-5-family.log` | 8 (`MpeInputActionTest` Not Run) |
| 9 | `cmake --build build --target MpeInputActionTest -j4` | `build-6-action.log` | 0 |
| 10 | same `ctest -R 'Mpe\|...'` as #8, 10/10 | `test-7-family.log` | **0** |
| 11 | `git diff -- src/tracks/InstrumentTrack.cpp > logs/fix.patch` | `4b-exits.log` | 0 |
| 12 | `git apply -R logs/fix.patch` (product change reverted; tests/docs kept) | `4b-exits.log` | 0 |
| 13 | `cmake --build build --target MpeInputPathTest -j4` | `build-8-reverted.log` | 0 |
| 14 | `ctest -R MpeInputPathTest` — must fail without the fix | `test-9-reverted.log` | **8** (FAIL: 0 delivered, expected `beforeRackKnob + 1` = 1) |
| 15 | `git apply logs/fix.patch` | `4b-exits.log` | 0 |
| 16 | `cmake --build build --target MpeInputPathTest -j4` | `build-10-restored.log` | 0 |
| 17 | `ctest -R MpeInputPathTest` — must pass again | `test-11-restored.log` | **0** |
| 18 | `cmake --build build --target zene -j4` | `build-12-zene.log` | 0 |
| 19 | `python3 .../qwen/feature_check.py <worktree>` (unpiped) | `gates-13-feature-check.log` | **0** |

Gate table (#19): fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS,
check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item in your
files), file-length PASS (no new item in your files), `RESULT: PASS`.

Registration: `src/tracks/InstrumentTrack.cpp` and `tests/src/core/MpeInputPathTest.cpp` are both
named in `tests/upstream-modifications.txt` with their cluster-2268 reason (appended, file still ends
with a newline).

## Self-check

Answering every ASK item of `submit_check.py` for unit 2268:

- **The regression test FAILS with the product change reverted and PASSES with it.** Rows 11-17
  above: reverted -> `test-9-reverted.log` `EXIT=8` (instrument got 0 of the 1 rack CC74);
  restored -> `test-11-restored.log` `EXIT=0`. Both builds `EXIT=0`; the patch is
  `logs/fix.patch` (product file only, 20 lines), applied and reversed with `git apply` and
  `git apply -R`.
- **The test is deterministic.** No sleep, clock or thread. It uses the real seam the bug lives on:
  `midiCCModel()->setValue()` (Qt `dataChanged`, `DirectConnection` to `processCCEvent`,
  `InstrumentTrack.cpp:107-108`), then reads the probe and the track's `mpeExpression()` after the
  call returns; the one render step is the existing single-threaded `renderOnePeriodOf()` helper.
  Counts are deltas, not absolute totals.
- **The fix is at the cause and complete.** One caller (`processInEvent:586`); the only product
  producer of internal events is `processCCEvent` (`:358`, found with `multi_grep
  'MidiEvent::Source::Internal'` over `src/` and `include/`); the sibling release-velocity capture
  is unreachable with a non-`External` source because no product path makes an internal note-off;
  master channel, external input and the disabled flag keep their behaviour, each held by a block
  of the test. The same source test is already the rule in `handleInputTransform`
  (`InstrumentTrackNotes.cpp:158`), so the two live-input paths now agree.
- **No collateral damage.** Nothing new is serialised (no note, project or setting attribute), so
  old projects load and render exactly as before; no limit or rejection was added — the guard only
  skips a capture for events this track generated itself, and the instrument path they were always
  meant for is the path they now take. `InstrumentRoutingTest`, `InstrumentLayersCommandsTest`,
  `MidiInputTransformTest` and the five other MPE tests pass (row 10). No undo step, command,
  snapshot or header changed.
- **ALREADY-FIXED / FALSE-POSITIVE evidence**: not applicable — the verdict is FIXED, and the
  pre-fix code (`trackMpeInputEvent` checking only `isEnabled()`, reproduced by row 2) is the
  evidence for REAL.

## Other findings

- `docs/MPE.md` still names `loadMpeExpressionOntoChannelNotes()` in §2.1, §4 and §7 although
  cluster 3192 replaced it with `publishLiveMpeExpression()` / `NotePlayHandle::play()`; the
  document is a design record of what landed then, so this was left alone.
