FALSE-POSITIVE

# Cluster new-p20-82 — "Streamed notes drop scalar expression on axes without points"

The finding says that `scheduleMpeStreamAxis()` returns early for an axis with no
points (`src/core/MpeExpressionStreamPlayback.cpp:229-232`), so a note that has a
stream on one axis never delivers its captured scalar on the others — its
example being a note with captured pressure 64 and a pitch stream. That early
return is real, but the conclusion drawn from it is not: an axis with no points
is **not** "skipped", it is the note's scalar path, and the scalar is sent by the
note-on that precedes the stream (`NotePlayHandle::sendMpeExpressionMidi`,
`src/core/NotePlayHandle.cpp:219-234`). The early return is precisely what keeps
the stream from *repeating* that scalar.

A probe written for the finding's exact scenario, run against the branch's
**unmodified** product code, shows the captured values arriving:

```
MPE_EVIDENCE empty axis channel=0 pressure=64@0(count 1) timbre=32@0(count 1) pitch=1200
MPE_EVIDENCE empty pitch axis plain=261.6255 bent=523.2511 ratio=2.0000
```

Pressure 64 and timbre 32 each arrive exactly once, at offset 0 (the note-on's
offset), while the pitch axis that does carry a point is the stream's. The second
line is the other direction: a captured pitch bend beside a pressure stream still
reaches the note's frequency (2× for 1200 cents).

To show the probe is not vacuous, the finding's proposed fix was applied locally
(an empty axis sends its scalar on the first period). The probe then fails, and
what it measures is a **duplicate**:

```
MPE_EVIDENCE empty axis channel=0 pressure=64@0(count 2) timbre=32@0(count 2) pitch=1200
FAIL!  : MpePlaybackTest::anEmptyStreamAxisKeepsTheCapturedScalar() Compared values are not the same
   Actual   (probe->eventCount( lmms::testmpe::Axis::Pressure, channel )): 2
   Expected (1)                                                          : 1
```

So the finding's `fix` would double-send channel pressure and CC74 per note.
Nothing in the product was changed by this session; the branch already composes
the axes. The one commit adds the regression probe (and this report), because a
later lane applying the finding as written would otherwise introduce the
duplicate unnoticed.

## Evidence (file:line)

- `include/MpeExpression.h:114-117` — the stream's own vocabulary: `empty()` is
  "all three axes empty", `hasPressure()`/`hasTimbre()` are `!points.empty()`.
  An axis with no points is not in the stream at all ("An axis with no points is
  not in the stream at all", `include/MpeExpression.h:95-96`).
- `src/core/NotePlayHandle.cpp:219-220` — the skip predicate is
  `hasMpeStream() && mpeStream().hasPressure()` (and the timbre twin). For the
  finding's note the axis is empty, so the predicate is **false**.
- `src/core/NotePlayHandle.cpp:222-234` — with the predicate false, the captured
  `mpePressure()` is sent as `MidiChannelPressure` and `mpeTimbre()` as CC74 (controller 74)
  at the note-on's own `TimePos`/offset. The comment above it states the
  contract: "an axis the note carries a stream for is scheduled by
  scheduleMpeExpressionStream() ... so this scalar send skips it to avoid
  sending the snapshot first" (`src/core/NotePlayHandle.cpp:216-218`).
- `src/core/NotePlayHandle.cpp:334` — `sendMpeExpressionMidi()` runs with the
  note-on; `src/core/NotePlayHandle.cpp:350` — `scheduleMpeExpressionStream()`
  runs after it in the same period. The two are siblings by design.
- `src/core/MpeExpressionStreamPlayback.cpp:229-232` — the early return the
  finding quotes. Its sibling, the non-empty fallback
  (`:237-240`), sends the scalar only when the first point is later than 0, and
  the comment there ("no duplicate is emitted") plus the note-on send at
  `NotePlayHandle.cpp:222-234` are why an empty axis must not add a second send for that axis.
- `src/core/MpeExpressionStreamPlayback.cpp:128-137`, `:142-149`, `:154-161` —
  `effectiveMpePitchCents()`, `effectiveMpePressure()`, `effectiveMpeTimbre()`
  fall back to the scalar when the axis has no points, so a frequency-driven
  instrument composes too; `src/core/MpeSynthExpression.cpp:147-151` reads
  exactly those for the built-in synthesisers, and
  `src/core/NotePlayHandle.cpp:728-732` applies the pitch as a frequency ratio.
- `docs/MPE.md:13-29` (stream update, "The value a stream axis holds BEFORE its
  first point is the note's scalar snapshot", reproduced at
  `src/core/MpeExpressionStreamPlayback.cpp:38-41`) and `docs/MPE.md:164-175`
  (a captured *bend* is deliberately inaudible on integer-key MIDI paths — the
  declared limit, not a stream regression).
- `tests/src/core/MpePlaybackTest.cpp:531-622` — the probe added by this session,
  `anEmptyStreamAxisKeepsTheCapturedScalar`.

## Reproduction and proof (this session; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-82.r1/logs`)

Test matrix this covers: the normal path (a note with a stream on one axis and
captured scalars on the others, rendered through the real
`NotePlayHandle::play()` → `InstrumentTrack::processOutEvent()` →
`Instrument::handleMidiEvent()` route into the in-tree MPE consumer fixture); the
failure path (an axis whose points exist but whose scalar must not be repeated —
measured as the event count); the exhaustion/reconfiguration paths (an axis with
**no** points, an axis with points, and the reference note with no expression at
all); the audio-thread constraint (the probe adds no product code, so nothing new
runs per period; the two calls it observes are the pre-existing ones and the
fixture records with fixed arrays and plain int writes,
`tests/src/plugins/MpeTestConsumer.cpp:182-250`); and the supported-platform
constraint (the fixture is a plugin MODULE, which a Windows test host cannot
load — the pre-existing `QSKIP` at
`tests/src/core/MpePlaybackTest.cpp:177-185`; on this Linux host the log shows
`0 skipped`). Every log named below ends with the exit code of its own command,
appended as `# command exit code (recorded from this run): N`.

1. `cmake --build build --target MpePlaybackTest -j4 > logs/build-1-warm.log 2>&1`
   — EXIT=0.
2. `cd build/tests && ./MpePlaybackTest anEmptyStreamAxisKeepsTheCapturedScalar >
   logs/test-2-probe-slot.log 2>&1` — **EXIT=1**, but for an ordering reason, not
   the subject: the binary predated the new slot (`Unknown test function`), the
   moc list having been generated before the edit. Rebuilt (next step) and rerun.
3. `cmake --build build --target MpePlaybackTest -j4 > logs/build-2.log 2>&1` —
   EXIT=0.
4. `cd build/tests && ./MpePlaybackTest anEmptyStreamAxisKeepsTheCapturedScalar >
   logs/test-3-probe-slot.log 2>&1` — EXIT=0
   (`MPE_EVIDENCE empty axis channel=0 pressure=64@0(count 1) timbre=32@0(count 1) pitch=1200`).
5. Probe extended with the pitch direction;
   `cmake --build build --target MpePlaybackTest -j4 > logs/build-3.log 2>&1` —
   EXIT=0; `./MpePlaybackTest anEmptyStreamAxisKeepsTheCapturedScalar >
   logs/test-4-probe-slot.log 2>&1` — EXIT=0, `Totals: 3 passed, 0 failed,
   0 skipped` (the second evidence line, ratio 2.0000).
6. `cmake --build build --target MpeExpressionTest MpeInputActionTest
   MpeInputPathTest MpeNoteStorageTest MpeStreamSnapshotTest
   MpeSynthExpressionTest -j4 > logs/build-4-family.log 2>&1` — EXIT=0.
7. `cd build/tests && ctest -R Mpe --output-on-failure > logs/test-5-family.log
   2>&1` — EXIT=0, `100% tests passed out of 7` (MpeExpressionTest,
   MpeInputPathTest, MpeNoteStorageTest, MpeStreamSnapshotTest, MpePlaybackTest,
   MpeSynthExpressionTest, MpeInputActionTest).

Control experiment — the finding's proposed fix applied locally (this is the
"product change reverted" half of the usual red/green, inverted because there is
no product change to make):

8. Edit `src/core/MpeExpressionStreamPlayback.cpp`: in `scheduleMpeStreamAxis`,
   inside `if( points->empty() )`, send the scalar on the first period before
   returning (the finding's `fix`, exactly).
9. `git diff -- src/core/MpeExpressionStreamPlayback.cpp > logs/mutant.patch` —
   EXIT=0 (17-line patch).
10. `cmake --build build --target MpePlaybackTest -j4 > logs/build-5-mutant.log
    2>&1` — EXIT=0.
11. `cd build/tests && ./MpePlaybackTest anEmptyStreamAxisKeepsTheCapturedScalar >
    logs/test-6-mutant-slot.log 2>&1` — **EXIT=1** (`pressure=64@0(count 2)`,
    `Actual: 2 / Expected: 1`).
12. `cd build/tests && ./MpePlaybackTest > logs/test-7-mutant-all.log 2>&1` —
    **EXIT=1**, `Totals: 12 passed, 1 failed`: only the new slot catches it, so
    the mutant is narrow and the probe is the thing that sees it.
13. `git apply -R logs/mutant.patch` — EXIT=0; `git status --short` showed only
    `M tests/src/core/MpePlaybackTest.cpp` (the product file restored).
14. `cmake --build build --target MpePlaybackTest zene -j4 >
    logs/build-6-restore.log 2>&1` — EXIT=0.
15. `cd build/tests && ctest -R Mpe --output-on-failure >
    logs/test-8-family-green.log 2>&1` — EXIT=0, `100% tests passed out of 7`.
16. `cd build/tests && ./MpePlaybackTest anEmptyStreamAxisKeepsTheCapturedScalar >
    logs/test-9-green-slot.log 2>&1` — EXIT=0 (both evidence lines).
17. `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3
    /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> >
    logs/feature-check-1.log 2>&1` — EXIT=0:
    `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression,
    check-namespace, no-tautology, doc-figures all `exit 0`; complexity and
    file-length "no new item in your files").

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it.** There is no product change in this session, so the pair is recorded the
  other way round and both halves were run: with the finding's own fix applied
  the probe fails (`test-6-mutant-slot.log`, EXIT=1, `Actual: 2 / Expected: 1`;
  and `test-7-mutant-all.log`, EXIT=1, only that slot), and on the branch's
  unmodified product it passes (`test-9-green-slot.log`, EXIT=0; quiet ctest
  `test-5-family.log` / `test-8-family-green.log`, EXIT=0). The probe therefore
  detects exactly the code change the finding proposes.
- **The test is deterministic.** No timing, sleeps, threads or wall clock: it
  renders one period through the real playback path, with the tempo set to a
  fixed value (999) and `Engine::updateFramesPerTick()` called explicitly, so the
  frame offsets are computed from injected state; it reads the fixture's own
  fixed-array counters (`value`/`lastOffset`/`eventCount`) rather than an audio
  level, and the frequency assertion compares two handles rendered in the same
  slot (261.6255 Hz against 523.2511 Hz, ratio 2.0000), never a measured duration.
- **The fix is at the cause and complete.** No product code is changed, so nothing
  can be inconsistent. Both consumers of a captured axis were walked: the MIDI
  route (`NotePlayHandle::sendMpeExpressionMidi` from `play()` at
  `src/core/NotePlayHandle.cpp:334`, and the live-MPE re-send from
  `InstrumentTrack::loadMpeExpressionOntoChannelNotes`,
  `src/tracks/InstrumentTrack.cpp:480-483`) and the frequency-driven route
  (`effectiveMpePitchCents/Pressure/Timbre` →
  `MpeSynthExpression::applyToNote` / `updateFrequency`). Layer notes and
  arpeggio sub-notes are handles of their own, each with its own note-on and its
  own copy of the stream, so each sends its own scalars; nothing in that path
  depends on the axis being empty or non-empty.
- **No collateral damage.** No product file, header, model, command or
  serialization changed; old projects load and render exactly as before (the
  composition contract is unchanged, and the test's reference notes pin the
  unchanged scalar path). The guard the probe adds is not a product limit, so no
  caller can trip it. The one new assertion that constrains behaviour is
  `eventCount == 1`, which forbids the duplicate the finding's fix would create —
  it cannot reject any legitimate caller, because a note sends the scalar once
  by construction (`NotePlayHandle.cpp:222-234` runs once, in the note-on
  period).
- **Why FALSE-POSITIVE.** `src/core/NotePlayHandle.cpp:219` makes the skip
  conditional on the axis actually carrying points; with an empty axis the
  predicate is false and the captured `mpePressure()`/`mpeTimbre()` are sent at
  the note-on (`:222-234`). `src/core/MpeExpressionStreamPlayback.cpp:229-232`
  returns for the same axis because the value is already on the wire, and
  `:142-161` (with `MpeSynthExpression.cpp:147-151`) keeps the scalar for the
  synthesisers. The measured result — 64 and 32 arriving once each at offset 0,
  and a 2× frequency for a captured bend beside a pressure stream — is the
  composition the finding reports as missing.
- **Sibling commands.** This commit touches no `ControlCommands*`,
  `ControlReversibilityTable*` or `ControlRegistry*` file, adds no command and
  no handler, so no sibling command's behaviour or reversibility class moves and
  the `ControlCommandsSnapshot` canary is untouched.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-82
new-p20-82 > logs/submit-check-1.log 2>&1` — EXIT=0:

```
PRE-SUBMIT CHECK for new-p20-82
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p20-82.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

No FAIL row is left, and the five ASK items are the ones answered in the Self-check
above.

## Other findings

- `docs/MPE.md:164-175` records that a captured scalar *bend* is inaudible on
  integer-key (MIDI-forwarding) paths — it rides the engine's frequency only.
  Sending it as a bend for an empty pitch axis (the shape of the finding's `fix`)
  would change behaviour that the docs declare on purpose, and would make a
  streamed note behave differently from an identically captured note without a
  stream. Left alone deliberately.
- `src/core/MpeExpressionStreamPlayback.cpp:280-284` returns before the
  first-period scalar fallback when `Engine::framesPerTick() <= 0`, while
  `sendMpeExpressionMidi` skips a streamed axis — so in that degenerate state a
  streamed axis's scalar would not be sent. I did not find a way to reach a
  zero/negative frames-per-tick from a project (every test runs with
  `QVERIFY( framesPerTick > 0.f )`), so this is unverified and untouched.
