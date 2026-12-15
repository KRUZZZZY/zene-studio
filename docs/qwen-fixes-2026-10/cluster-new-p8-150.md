FIXED

# Cluster new-p8-150 — an MCU LED request for a kind that is no button encoded as strip 0's record LED

Finding (Luna patrol, BUG 9, confidence low): `mcu::ledEvent()` in `src/core/McuProtocol.cpp` left
`note` at `-1` when `kind` matched no button and then passed it through `std::max(note, 0)`, so
`Kind::None` or `Kind::Fader` produced a valid note-on for note 0 — the first strip's record LED —
instead of refusing an LED the surface does not have.

## Verdict: REAL (before the fix, in this worktree)

| Evidence | Where |
|---|---|
| the encoder turned the "no button" sentinel into a real note: `return MidiEvent(MidiNoteOn, 0, static_cast<int16_t>(std::max(note, 0)), ...)` | `src/core/McuProtocol.cpp:135` at base (`git show HEAD:src/core/McuProtocol.cpp`; the removed line is in `fix.patch`) |
| `note` starts at `-1` and only the two button tables raise it, so any kind outside them leaves `-1` | `src/core/McuProtocol.cpp:124-134` |
| note 0 is a button LED, not a neutral value: the first strip button is `{0, Kind::Rec}` | `src/core/McuProtocol.cpp:47` (`StripButtons`) |
| the protocol's other direction already refuses what it does not know (`Kind::None`), so the feedback direction was the odd one out | `src/core/McuProtocol.cpp:67-79` (`decodeNote`), `:94-107` (`decode`) |
| the public contract promises an LED event for a **button**: there is no LED for a kind that is no button | `include/McuProtocol.h:76` (before the fix) |
| `McuSurface::sendLed()` keys its dedupe map on `event.key()`, so the bogus note 0 also entered the surface's sent-LED state | `src/core/McuSurface.cpp:266-273` |

Severity is latent, not user-reachable today: every in-tree caller passes a button kind — `Mute`,
`Solo`, `Rec` in `sendStrip`, `Play` and `Record` in `sendFeedback`
(`src/core/McuSurface.cpp:287-289`, `:308-309`) — and `mcu::ledEvent` has no other caller outside
the tests. The defect is in the exported protocol function's contract, reachable by the caller the
finding names (`Kind::None` / `Kind::Fader`); the function answered such a request with a different
button's LED instead of refusing it.

The test that fails without the fix and passes with it also shows the exact symptom:
`FAIL!  : McuSurfaceTest::aKindWithoutAButtonHasNoLed() 'event.type() != MidiNoteOn' returned FALSE. (kind 0 with lit=1 encoded note 0 instead of no event)` (`file:line` `tests/src/core/McuSurfaceTest.cpp:124`).

## Fix (product code: 3 files, 9 added lines)

1. `src/core/McuProtocol.cpp:135-137` — after the two table lookups, a kind that is no button gets
   **no event**: `if (note < 0) { return MidiEvent(MidiActiveSensing, 0, -1, 0); }`, i.e. a
   non-note type with key `-1`; the note-on path is unchanged for every real button. The check is
   structural (table membership), so it covers `None`, `Fader`, `FaderTouch`, `VPot` and `Jog` and
   any kind added to the enum later, without a per-kind list to keep in sync.
2. `include/McuProtocol.h:77-79` — the contract now says what a kind without a button returns
   (`type() != MidiNoteOn`, `key() == -1`) and that a caller sends nothing.
3. `src/core/McuSurface.cpp:269` — the one caller honours it:
   `if (event.type() != MidiNoteOn) { return; }` before the dedupe map and `send()`, so the
   surface never emits the no-event and never records note `-1` as a sent LED.

No undo step, no control command, no audio-thread code, no saved state: the encoder is a pure
function on the UI-thread feedback timer, and nothing about the project format changed.

## Test matrix

| Path | Case | Covered by |
|---|---|---|
| normal | every button kind keeps its note: `Rec` 0→0, `Select` 7→31, `VPotPush` 2→34, `Mute` 3→19, `Play` 94, `Record` 95, lit vs unlit velocity 127 / 0 | `theButtonsKeepTheirLedNotes`, `theFeedbackIsTheSameNotesAndTheFaders` |
| failure | a kind with no button: `None`, `Fader`, `FaderTouch`, `VPot`, `Jog`, each with `lit` true and false, yields no note and key `-1` | `aKindWithoutAButtonHasNoLed` (fails on the base code) |
| exhaustion | not applicable: the encoder is two fixed tables and three scalars — no queue, limit or allocation to exhaust | — |
| reconfiguration | a global button ignores the strip (`Record` with `-1` and with `3` → 95); a strip button still clamps into 0..7 (`Mute` with `9` → 23), so the existing clamping behaviour is pinned | `theButtonsKeepTheirLedNotes` |
| audio thread | `ledEvent` is called only from `McuSurface::sendFeedback` / `sendStrip` on the UI-thread `QTimer` (`src/core/McuSurface.cpp:292-310`); the fix adds a comparison and an early return — no allocation, lock, logging or I/O | code read; no audio path touched |
| platforms | pure C++ (`<algorithm>`, `MidiEvent`), no Qt, no POSIX, no platform API; nothing Qt-6-only | compiles in this build; unchanged signatures |

The surface-side guard (`sendLed`) has no caller that reaches it today, because `sendStrip` and
`sendFeedback` pass button kinds only; it is the required handling of the new result and the tests
above pin the behaviour of every path that does reach `sendLed`.

## Commands and their EXIT codes (all logs in `state/runs/new-p8-150.r1/logs`)

`WT` = the worktree, `BT` = `$WT/build/tests`, `LOG` = the log folder.

RED, before the fix (the new test alone, code unchanged):

```
cd $BT && ctest -R McuSurfaceTest --output-on-failure > $LOG/test-1-red.log 2>&1; echo EXIT=$? >> $LOG/test-1-red.log
  EXIT=8   (test-1-red.log: FAIL! aKindWithoutAButtonHasNoLed, kind 0 with lit=1 encoded note 0)
cd $WT && cmake --build build --target McuSurfaceTest -j4 > $LOG/build-1-red.log 2>&1; echo EXIT=$? >> $LOG/build-1-red.log
  EXIT=0   (the test builds against the unfixed code)
```

GREEN, with the fix:

```
cd $WT && cmake --build build --target zene McuSurfaceTest McuSurfaceFeedbackTest -j4 > $LOG/build-2-green.log 2>&1; echo EXIT=$? >> $LOG/build-2-green.log
  EXIT=0
cd $BT && ctest -R McuSurface --output-on-failure > $LOG/test-2-green.log 2>&1; echo EXIT=$? >> $LOG/test-2-green.log
  EXIT=8   (McuSurfaceTest passed; McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute failed - see Other findings)
```

Step 4b, the same command both ways (patch = `git diff -- src/core/McuProtocol.cpp include/McuProtocol.h src/core/McuSurface.cpp`):

```
cd $WT && git apply -R $LOG/fix.patch                      EXIT=0   (product change reverted)
cd $WT && cmake --build build --target McuSurfaceTest -j4 > $LOG/build-5-red.log 2>&1; echo BUILD_EXIT=$? >> $LOG/build-5-red.log
  BUILD_EXIT=0
cd $BT && ctest -R 'McuSurfaceTest$' --output-on-failure > $LOG/test-5-red.log 2>&1; echo TEST_EXIT=$? >> $LOG/test-5-red.log
  TEST_EXIT=8   (FAIL! aKindWithoutAButtonHasNoLed, note 0 instead of no event)
cd $WT && git apply $LOG/fix.patch                         EXIT=0   (fix restored)
cd $WT && cmake --build build --target zene McuSurfaceTest McuSurfaceFeedbackTest -j4 > $LOG/build-6-green.log 2>&1; echo BUILD_EXIT=$? >> $LOG/build-6-green.log
  BUILD_EXIT=0
cd $BT && ctest -R 'McuSurfaceTest$' --output-on-failure > $LOG/test-6-green.log 2>&1; echo TEST_EXIT=$? >> $LOG/test-6-green.log
  TEST_EXIT=0   (100% tests passed out of 1)
```

The earlier full reversal on the same patch (`build-3-reverted.log`, `test-3-reverted.log`) gave
`BUILD_EXIT=0` / `TEST_EXIT=8` with both `McuSurfaceTest::aKindWithoutAButtonHasNoLed` and the
pre-existing `McuSurfaceFeedbackTest` failure, and the restore (`build-4-restored.log`,
`test-4-restored.log`) gave `BUILD_EXIT=0` / `TEST_EXIT=0`.

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $LOG/gates-2.log 2>&1; echo GATES_EXIT=$? >> $LOG/gates-2.log
  GATES_EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures; complexity and file-length: no new item in your files)
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `test-5-red.log`, `TEST_EXIT=8`, `FAIL! : McuSurfaceTest::aKindWithoutAButtonHasNoLed()`.
  Restored: `test-6-green.log`, `TEST_EXIT=0`, 1 of 1 test passed. Both used the same command,
  `ctest -R 'McuSurfaceTest$' --output-on-failure`, from `build/tests`, after a rebuild in each
  state (`build-5-red.log` / `build-6-green.log`, both `BUILD_EXIT=0`). The patch reversed is
  `logs/fix.patch`, which contains the three product files and no test.
- **The test is deterministic.** It calls the pure encoder with literal kinds, strips and booleans;
  no clock, no sleep, no thread, no engine timer, no audio device, no file. The only state is the
  engine `McuSurfaceTest` already starts in `initTestCase` for the rest of the file; the test
  touches no model, so it cannot depend on test order.
- **The fix is at the cause and complete.** The cause is `std::max(note, 0)` in `ledEvent`
  (`src/core/McuProtocol.cpp:135` at base); the guard replaces it at the same place. Callers:
  `mcu::ledEvent` is called only from `McuSurface::sendLed` (`src/core/McuSurface.cpp:268`, now
  guarded at `:269`) and from `tests/src/core/McuSurfaceTest.cpp`; a repository-wide search for
  `ledEvent` and `sendLed` returns no other caller. Siblings: `faderEvent`
  (`src/core/McuProtocol.cpp:118-122`) encodes a fader, has no unsupported-kind concept and is
  unchanged; `decodeNote`/`decode` (`src/core/McuProtocol.cpp:67-83`, `:94-106`) already refuse unknown input, so the feedback
  direction now matches the input direction. The three call sites of `sendLed` in `sendStrip` /
  `sendFeedback` (`src/core/McuSurface.cpp:287-289`, `:308-309`) all pass button kinds and their
  notes are pinned unchanged by `theButtonsKeepTheirLedNotes`.
- **No collateral damage.** The note-on path is byte-identical for every button kind (same note,
  same velocity, same clamping of `strip` into 0..7 for strip buttons and ignoring it for global
  ones), proven by `theButtonsKeepTheirLedNotes` and the pre-existing
  `theFeedbackIsTheSameNotesAndTheFaders`, which still pass. Nothing about save files, project
  loading or the surface's command set changed; no limit was added that could reject a caller —
  the rejection applies only to kinds that never had an LED.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable, the verdict is FIXED.
- **Realtime, undo and commands:** the changed code runs on the UI-thread feedback timer
  (`McuSurface::sendFeedback`), not on the audio thread; it allocates nothing, takes no lock, logs
  nothing and emits nothing. No undo step exists or is added; no control command was added, so
  `ControlCommandsSnapshot` is untouched.

## Other findings

- `McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute` fails in this worktree **with and without**
  this change: `FAIL! 'recorder.track(route).isArmed()' returned FALSE.` in `test-3-reverted.log`
  (product fix reverted, `TEST_EXIT=8`), `test-7-family.log` (fixed tree, `TEST_EXIT=8`) and
  `test-2-green.log`. It lives in the arm-route resolution (`track.set_arm` →
  `ControlCommandsArrangementState.cpp` `resolveArmRoute`), which this cluster does not touch. Left
  alone.
- `ledEvent` still clamps a strip button's `strip` into 0..7, so `ledEvent(Kind::Mute, -1, true)`
  is strip 0's mute LED. That is the behaviour the surface relies on (`sendStrip` passes 0..7) and
  outside this finding; changing it would move a documented clamp for every caller. Noted, not
  changed.
