FIXED

# cluster new-p11-55 - `ramp` is silently ignored on time-signature-only tempo-map events

Verdict: **REAL**, fixed at the cause: `transport.tempo_map_add` now refuses a `ramp` that
has no `bpm`, with a typed `invalid_args` and nothing written.

## The defect, with the code that shows it

- `src/core/ControlCommandsTransportMap.cpp:182-187` (`eventFromArgs`): the flag is read only
  inside `if (args.contains(QStringLiteral("bpm")))`, so a call naming only
  `numerator`/`denominator` never reads it:
  `event->ramp = args.value(QStringLiteral("ramp")).toBool();  // ED-050`.
- `src/core/TempoMap.cpp:144-150` (`TempoMap::addEvent`): the per-property merge assigns
  `merged.ramp = event.ramp` only `if (event.hasTempo)`, so the flag is dropped for a
  metre-only event even at a tick that already carries a tempo.
- `src/core/ControlCommandsTransportMap.cpp:325-332`: the args schema declares `ramp` on its
  own (`booleanProperty()`) with no dependency on `bpm`, and argument schemas are validated
  before the handler, so nothing upstream catches the shape.
- The intended contract puts `ramp` on the tempo half, not the event:
  `include/TempoMap.h:94-96` (the flag is the tempo event's, and ignored on a last tempo
  event), the map report publishes it only for a tempo event
  (`ControlCommandsTransportMap.cpp:100`, `eventState`), the remove inverse sends `ramp`
  only together with `bpm` (`:429-433`), and the GUI already refuses a ramp on a metre-only
  row (`src/gui/TempoMapPanel.cpp:373-377`, proven by
  `TempoMapPanelTest::theRampButtonIsOffOnAMetreOnlyRow`). Accepting the flag and storing a
  holding event without a word is therefore the defect, not the contract.

Before the fix, `transport.tempo_map_add {tick:0, numerator:3, denominator:4, ramp:true}`
answered `ok` and the stored event had `ramp:false` and `has_time_signature:true` - observed
as the RED run below (`'!metre.ok' returned FALSE`).

## The fix

- `src/core/ControlCommandsTransportMap.cpp:168-176`: `rampWithoutTempo(args)`, true when a
  `ramp` is named with no `bpm`. The schema cannot express that dependency, so it is a
  semantic check in the command's own file.
- `src/core/ControlCommandsTransportMap.cpp:345-353`: the add handler refuses that shape
  first, with `ControlErrorKind::InvalidArgs` and a message naming both keys
  ("`ramp` needs a `bpm`: a time-signature-only event has no tempo to move"). The refusal
  happens before the event is built, before `TempoMap::validEvent`, and before
  `editMapWithUndo`, so it writes no event, does not flip `active`, and records no
  transaction (a refused call cannot shadow the undo of a real edit).

Nothing else changed: no schema, result-shape, undo or realtime code, no new control command.
The check is two `QJsonObject::contains` calls on the control thread; the message string is
built only on the refusal path.

## Regression test

`tests/src/core/ControlTempoMapCommandsTest.cpp:370-423`,
`ControlTempoMapCommandsTest::rampWithoutTempoIsRefused`. Deterministic: it only invokes
commands through `ControlRegistry::instance()->invoke` with literal arguments and reads the
map back through `transport.tempo_map_get` - no wall clock, sleeps, timers or threads.

States it drives, in order:

1. fresh project: `event_count=0`, `active=false`
2. `tempo_map_add {tick:0,bpm:120}` accepted: `event_count=1`, `active=true`
3. `tempo_map_add {tick:0,numerator:5,denominator:4,ramp:true}` refused `invalid_args`
   (message names `ramp` and `bpm`): `event_count=1`, `has_time_signature=false`,
   `ramp=false`, `bpm=120`
4. `tempo_map_add {tick:384,bpm:90,ramp:true}` accepted (control): `event_count=2`,
   `ramp=true` at tick 384
5. `tempo_map_add {tick:768,numerator:7,denominator:8,ramp:false}` refused `invalid_args`:
   `event_count=2`

Step 4 is the control that keeps the refusal non-vacuous, and step 3 covers the merge path
(the tick already holds a tempo). Step 5 pins the rule to the key, not to its value: a `ramp`
is the tempo half's property, so both values need the `bpm`.

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-55.r1/logs`)

Run from the worktree or from `build/tests` as stated; every build and test log is a separate
numbered file in that folder.

| # | command | EXIT | log |
|---|---------|------|-----|
| 1 | `cmake --build build --target ControlTempoMapCommandsTest -j4` (worktree) | 0 | `build-1.log`, `build-1.exit` |
| 2 | `ctest -R '^ControlTempoMapCommandsTest$' --output-on-failure` (build/tests) - test added, no fix | 8 | `test-1-red.log`, `test-1-red.exit` |
| 3 | `cmake --build build --target zene ControlTempoMapCommandsTest -j4` (worktree) - with the fix | 0 | `build-2.log`, `build-2.exit` |
| 4 | `ctest -R '^ControlTempoMapCommandsTest$' --output-on-failure` (build/tests) - with the fix | 0 | `test-2-green.log`, `test-2-green.exit` |
| 5 | `cmake --build build --target TempoMapTest TempoMapPanelTest -j4` (worktree) | 0 | `build-3.log`, `build-3.exit` |
| 6 | `ctest -R '^(ControlTempoMapCommandsTest\|ControlTempoMapPersistence\|TempoMapTest\|TempoMapPanelTest)$' --output-on-failure` (build/tests) - 4/4 passed | 0 | `test-3-family.log`, `test-3-family.exit` |
| 7 | `git diff -- src/core/ControlCommandsTransportMap.cpp > .../logs/fix.patch` (worktree) | 0 | `fix.patch`, `fix-patch.exit` |
| 8 | `git apply -R .../logs/fix.patch` (worktree) | 0 | `fix-apply-reverse.exit` |
| 9 | `cmake --build build --target zene ControlTempoMapCommandsTest -j4` (worktree) - product change reverted | 0 | `build-4-reverted.log`, `build-4-reverted.exit` |
| 10 | `ctest -R '^ControlTempoMapCommandsTest$' --output-on-failure` (build/tests) - product change reverted | 8 | `test-4-red-after-revert.log`, `test-4-red-after-revert.exit` |
| 11 | `git apply .../logs/fix.patch` (worktree) | 0 | `fix-apply-forward.exit` |
| 12 | `cmake --build build --target zene ControlTempoMapCommandsTest -j4` (worktree) - restored | 0 | `build-5-reapplied.log`, `build-5-reapplied.exit` |
| 13 | `ctest -R '^ControlTempoMapCommandsTest$' --output-on-failure` (build/tests) - restored | 0 | `test-5-green-after-reapply.log`, `test-5-green-after-reapply.exit` |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-feature-check.log`, `gate-feature-check.exit` |

Each build/test row was invoked as `<command> > <log> 2>&1; echo EXIT=$? > <log>.exit`, so the
recorded code is the command's own, unpiped.

RED without the fix (runs 2 and 10), verbatim from `test-4-red-after-revert.log`:

```
FAIL!  : ControlTempoMapCommandsTest::rampWithoutTempoIsRefused() '!metre.ok' returned FALSE. (a ramp on a time-signature-only event was accepted and dropped)
   Loc: [../../tests/src/core/ControlTempoMapCommandsTest.cpp(383)]
Totals: 13 passed, 1 failed, 0 skipped, 0 blacklisted, 560ms
0% tests passed, 1 tests failed out of 1
```

GREEN with the fix (runs 4 and 13): `1/1 Test #113: ControlTempoMapCommandsTest ... Passed`,
`100% tests passed out of 1`, EXIT=0.

Gate (run 14):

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

## Self-check

Answers to the pre-submit ASK items, each with the evidence seen this session.

1. **The regression test FAILS with the product change reverted and PASSES with it (exit
   codes).** Reverted (`git apply -R logs/fix.patch`, EXIT=0; rebuild EXIT=0):
   `ctest -R '^ControlTempoMapCommandsTest$'` EXIT=8, failing on
   `rampWithoutTempoIsRefused` at `ControlTempoMapCommandsTest.cpp(383)`. Restored
   (`git apply logs/fix.patch`, EXIT=0; rebuild EXIT=0): same command EXIT=0, 1/1 passed.
   Rows 7-13 of the table above; logs `test-4-red-after-revert.log` and
   `test-5-green-after-reapply.log`.
2. **The test is deterministic.** It invokes registered commands through
   `ControlRegistry::instance()->invoke` with literal arguments and reads state back through
   `transport.tempo_map_get`; there is no sleep, timer, wall-clock read, file I/O or thread in
   it, and no audio device is opened (`QTEST_GUILESS_MAIN`, `Engine::init(true)` in
   `initTestCase`). Timing cannot change its verdict; it failed/passed identically across
   four separate runs (2, 4, 10, 13).
3. **The fix is at the cause and complete; every caller and sibling checked.**
   - The only reader of the `ramp` argument is `eventFromArgs`
     (`ControlCommandsTransportMap.cpp:182-187`), used only by `tempo_map_add`; the refusal is
     placed before it, so no path can still drop the flag.
   - `tempo_map_remove`'s advertised inverse passes `ramp` only inside `if (removed.hasTempo)`
     (`:429-433`), which is exactly the rule the new check enforces; the inverse still
     re-issues cleanly (`removeInverseRebuildsRampAndInactiveState`, PASS in runs 4 and 13).
   - `tempo_map_from_clip` (`:538-559`, `:586-595`) builds `TempoMapEvent`s itself with
     `hasTempo = true` and never sets `ramp`; `tempo_map_clear`, `tempo_map_set_active` and
     `tempo_map_get` take no event args. None is affected.
   - The other writers of `TempoMapEvent` (`SmfInterchange.cpp:501`,
     `DawProjectSession.cpp:513,559`, `ControlCommandsDetectApply.cpp:160`) assign the map
     through `TempoMap::set`/`addEvent` directly and never go through `eventFromArgs`, so
     imported files and restored sessions cannot be refused by this check.
   - GUI callers always send `bpm` with `ramp`: `TempoMapPanel::toggleRamp`
     (`src/gui/TempoMapPanel.cpp:386-387`) and `addEvent` (`:357-361`); `TempoMapPanelTest`
     passes (run 6).
4. **No collateral damage.** Saved projects do not store command arguments, and neither the
   tempo-map serialization (`TempoMap`/`TempoMapPublisher`, untouched) nor the result shape of
   `tempo_map_get` changed, so old projects load exactly as before; the real binary round trip
   (`ControlTempoMapPersistence`, save with `project.save`, reload with `project.open`,
   READS the events back) passes in run 6 with the fix in `build/zene`. The new check only
   refuses a call that names a tempo property and no tempo; it runs before the capacity check,
   so a full map still answers `refused` for a well-formed event and nothing else in the edit
   path changed. Behaviour outside the bug is unchanged: `addRemoveClearEditTheMap`,
   `addReplyReportsTheMergedEvent`, `everyMapEditUndoesToItsPreCommandState` and the other
   eleven cases in the file all pass (runs 4 and 13).
5. **Not an ALREADY-FIXED or FALSE-POSITIVE verdict.** At the base commit the flag was
   accepted and dropped, as the RED runs show (`'!metre.ok' returned FALSE`); the verdict is
   FIXED, so no code-reference-only closure applies.
6. **Siblings in the command files changed** (`transport.*`, 27 ids in
   `tools/mcp-zene-control/zene_control/commands_snapshot.json`). A search of `src/**` for
   `QStringLiteral("ramp")` shows the only command-argument reader of that key is
   `ControlCommandsTransportMap.cpp` (the two `wasm` hits are a `stimulus` enum value, not a
   tempo map). The ones the check names:
   - `transport.tempo_map_add` - the changed handler; refuses the flag without `bpm`.
   - `transport.tempo_map_get` - read-only; reports `ramp` from the stored event
     (`eventState`, `:100`), which is only ever set on a tempo half.
   - `transport.tempo_map_remove` - its recorded inverse already inserts `ramp` only inside
     `if (removed.hasTempo)` (`:429-433`), i.e. always with `bpm`; re-issuing it is covered by
     `removeInverseRebuildsRampAndInactiveState` (PASS in runs 4 and 13).
   - `transport.tempo_map_clear`, `transport.tempo_map_set_active`,
     `transport.tempo_map_from_clip` - no `ramp` argument; `from_clip` builds its
     `TempoMapEvent`s itself (`:538-559`, `:586-595`).
   - `transport.play`, `transport.stop`, `transport.record`, `transport.record_options`,
     `transport.get_state` (`ControlCommandsTransport.cpp`, no `ramp` match),
     `transport.punch_set`, `transport.punch_clear`, `transport.punch_get_state`,
     `transport.punch_here` (`ControlCommandsPunch.cpp`, `ControlCommandsRecordTools.cpp`, no
     `ramp` match), `transport.groove` (`ControlCommandsNotePlayback.cpp`),
     `transport.audition_start`, `transport.audition_stop` (`ControlCommandsRange.cpp`),
     `transport.low_latency` (`ControlCommandsLowLatency.cpp`),
     `transport.metronome_options`, `transport.set_metronome`, `transport.midi_options`,
     `transport.panic`, `transport.seek`, `transport.set_tempo`, `transport.time_format` -
     none of them takes a tempo-map event argument, so the new check never sees their calls
     and their behaviour is unchanged.
   Undo stays one honest step: no transaction is recorded for a refusal, and the accepted
   path still records exactly one action checkpoint (`contractRowsClassifyTheGroup`, PASS).
7. **Realtime.** Nothing added runs on the audio thread: the changed function is a
   `ControlRegistry` command handler, and the new code is two `QJsonObject::contains` calls
   plus a `QStringLiteral` message built only when the call is refused. No allocation, lock,
   wait, log or signal was added to any process/render path; `Song`, `AudioEngine` and
   `TempoMap`'s render-side code are untouched.
8. **Portability.** Only `QJsonObject::contains` and `QStringLiteral` were used - both Qt 5.6+
   API already used throughout the file; no Qt-6-only call, no platform header, no
   `std::filesystem`. The test uses `QCOMPARE`/`QVERIFY2` only.

## Other findings

- `docs/TEMPO-MAP.md:164-165` still says "No tempo *curves*. ... Ramping tempo ... is not in
  scope", although ED-050 added `TempoMapEvent::ramp`; the doc predates the feature. Not
  changed here (outside this finding's scope).
- `transport.tempo_map_add` accepts `ramp:true` on the LAST tempo event, where the engine
  documents the flag as ignored (`include/TempoMap.h:94-96`) and the GUI refuses it with a
  message (`TempoMapPanel.cpp:379-384`). That is a second silently-ignored-ramp path, but it
  is not the reported one and the "ignored on the last tempo event" rule is documented as
  intended, so it is left as is.
