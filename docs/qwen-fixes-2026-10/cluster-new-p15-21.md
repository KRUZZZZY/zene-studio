FIXED

# cluster new-p15-21 - slicing a note did not split its pitch curve

## Decision: REAL

The finding points at `src/core/ControlCommandsNoteClipboard.cpp:150-156`; the same code is now at
`src/core/ControlCommandsNoteClipboard.cpp:149-160`. `sliceNotes()` builds the right half with
`Note half = *note;` (`:152`) and only changed its position and length - the pitch curve was never
touched. That curve is not a copy:

- `Note`'s copy constructor shares the helper: `m_detuning(note.m_detuning)` (`src/core/Note.cpp:224`).
- `MidiClip::addNote()` clones the note (`src/tracks/MidiClip.cpp:192`), and `Note::clone()`
  deep-copies the helper verbatim (`src/core/Note.cpp:321-329`, the copy at `:326`), points and all.
- A curve point is a tick from ITS OWN note's start: `src/core/ControlCommandsNoteCurves.cpp:25-29`
  ("Points are ticks from the note's start"), and `src/core/Note.cpp:804-813` (`createDetuning()`)
  makes the detuning clip `Linear`, so the values between points interpolate.

So a note ramping 0 -> +6 semitones over 48 ticks, cut at 24, handed the right half the points
`{0:0, 48:6}` unchanged: the new half restarted at 0 instead of carrying on from +3, and its points even
ran past its own end. The finding's "when" reproduces exactly that (`logs/test-1-red.log` and
`logs/test-7-red.log`, actual `48@6.000` where the cut value `24@3.000` belongs).

Two paths reach a sliced note and both had the defect: `note.slice`
(`src/core/ControlCommandsNoteClipboard.cpp:160` caller) and the piano roll's knife through
`MidiClip::splitNotesAlongLine` (`src/gui/editors/PianoRoll.cpp:2432`). `MidiClip::splitNotes` is the
third, caller-less sibling in the same file.

## The fix

One helper at the cause, `Note::splitDetuning(tick_t cutTick, Note& right)`
(declared `include/Note.h:407-419`, defined `src/core/Note.cpp:841-885`), called from all three paths:

- `src/core/ControlCommandsNoteClipboard.cpp:160` - `note.slice`
- `src/tracks/MidiClip.cpp:370` - `MidiClip::splitNotes`
- `src/tracks/MidiClip.cpp:406` - `MidiClip::splitNotesAlongLine` (the piano roll knife)

It reads the value at the cut with `AutomationClip::valueAt` (`src/core/Note.cpp:849`), gives the right
half a curve of its own - the cut value plus every later point moved back to its own start
(`src/core/Note.cpp:854-865`, through the `putCurvePoint` helper at `:824`, which keeps each point's own
curve type and tangents) - and trims the left half by dropping its points at or after the cut
(`src/core/Note.cpp:867-875`). When the segment that ran past the cut was not flat, it closes the left
curve with the cut value (`src/core/Note.cpp:876-884`), so the left half keeps playing what the whole
note played; a flat or entirely-earlier curve is left byte-identical, adding no point.

Why a helper on `Note` and not in the command: the curve belongs to the note, and the piano roll's knife
and `MidiClip::splitNotes()` would otherwise keep slicing notes without cutting their curves, which is the
same bug down the other path.

Realtime, undo, commands, registration:

- Control thread only (command handler and piano-roll mouse handler); nothing new on the audio thread -
  no allocation, lock, wait or log added to any render path. `Note::splitDetuning` does allocate (a new
  helper, curve points), which is why it is not called from playback code and says so in its comment.
- One undo step, exactly as before: the curve edits happen inside the checkpoint `sliceNotes` already
  took (`src/core/ControlCommandsNoteClipboard.cpp:145`) and inside the checkpoint
  `MidiClip::splitNotes*()` already take. No new control command, no vocabulary change
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched).
- Old projects: a note with no curve is left alone (`m_detuning == nullptr ||
  !hasAutomation()` returns at `src/core/Note.cpp:843`); the load/save format is unchanged, and the
  serializer was not touched.
- Inherited files changed (`include/Note.h`, `src/core/Note.cpp`, `src/tracks/MidiClip.cpp`) are declared
  with reasons in `tests/upstream-modifications.txt:6415-6417`.

## Test

`tests/src/core/NoteSlicePitchCurveTest.h`, slots of the existing `NoteEditingCommandsTest` target
(declared at `tests/src/core/NoteEditingCommandsTest.cpp`, included there before `QTEST_MAIN`), and
registered in `tests/fork-sources.txt` and `tests/all-sources.txt`. It is a companion header rather than
inline slots because `NoteEditingCommandsTest.cpp` was already at 497 of the 500-code-line file-length
ratchet (Gate 7) - `logs/gate-1.log` measured 551/502 and FAILed while the slots were inline. A separate
test target was tried first and is impossible in this lane: configuring is refused
(`logs/configure-2.log`, EXIT=97) and the build tree has no rule for a new target
(`logs/build-8-newtest.log`, EXIT=2, "No rule to make target"). Same reason and shape as cluster
new-p12-223.

Two slots, no clock, no sleep, no thread:

| Slot | Drives | Asserts |
|---|---|---|
| `sliceCutsThePitchCurveAtTheCut` | `note.slice` at tick 24 of a 48-tick note whose curve is `{0:0, 48:+6}`, then `control.undo`; then a second note cut at 36, past its last point | left curve `{0@0, 24@3}`, right curve `{0@3, 24@6}`, the cut value ends one and starts the other, the left half keeps the note id, one undo restores `{0@0, 48@6}`; a cut past the last point gives the right half `{0@6}` and leaves the left `{0@0, 24@6}` |
| `theKnifeCutSplitsThePitchCurveToo` | `MidiClip::splitNotesAlongLine` (line key 60 at tick 0 -> key 61 at tick 48, which crosses key 61 at tick 24) | left `{0@0, 24@2}`, right `{0@2, 72@8}` |

Matrix walked: normal path (both slots), the command's refusal path (`note.slice` at a tick inside no
note) and the no-curve path are covered by the pre-existing `sliceCutsTheCrossedNotesAsOneEdit`, which
still passes; exhaustion/reconfiguration do not apply (no buffer, pool or setting in this path); the audio
thread is untouched; the code is Qt 5/6-safe (`QMap`, `AutomationClip::valueAt/putValues/removeNode`, no
Qt-6-only API), and the configured Linux tree built it.

## Commands and exit codes (this session)

All from the worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-21`
unless the row says `build/tests`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-21.r1/logs`. EXIT codes are the unpiped ones
(`echo EXIT=$?` appended to each log).

| Step | Command | EXIT | Log |
|---|---|---:|---|
| RED build (slots inline, before any product change) | `cmake --build build --target NoteEditingCommandsTest -j4` | 0 | `build-1-red.log` |
| RED run | `ctest -R '^NoteEditingCommandsTest$' --output-on-failure` (build/tests) | 8 | `test-1-red.log` (20 passed, 2 failed: actual `48@6.000` vs expected `24@3.000`; `96@8.000` vs `24@2.000`) |
| first fix build | `cmake --build build --target zene NoteEditingCommandsTest -j4` | 2 | `build-2-green.log` (compile error: `getTicks()` on an `int`; fixed) |
| fix build | same | 0 | `build-3-green.log` |
| GREEN run | `ctest -R '^NoteEditingCommandsTest$' --output-on-failure` | 0 | `test-2-green.log` |
| family build (22 targets) | `cmake --build build --target zene NoteEditingCommandsTest NoteCurvesAcrossTest NoteNoOpEditUndoStepTest NoteCommandTransactionsTest NoteTransformTest NoteShapeValidationTest NoteSelectionIdentityTest NoteToolsTest NoteToolsValidationTest SlideNotesTest ControlNoteNoOpUndoTest ControlNoteScaleVerbsTest ControlNoteExpressionCommandsTest NotePlaybackTest UndoHonestyTest ClipLinkTest NoteEditorTest MidiClipControllersLoadTest MidiClipLinkedEditTest PianoRollUndoKeyTest NoteStartAllocationTest NoteGridTest -j4` | 0 | `build-5-family.log` |
| family run | `ctest -R '^(NoteEditingCommandsTest\|NoteCurvesAcrossTest\|…\|NoteGridTest)$' --output-on-failure` | 0 (22/22) | `test-3-family.log` |
| full build attempt (refused by the build guard) | `cmake --build build -j4` | 97 | `build-4-all.log` ("build a named target") |
| configure attempt for a separate test target (refused) | `cmake -S . -B build` | 97 | `configure-2.log` |
| separate target build (no such rule) | `cmake --build build --target NoteSlicePitchCurveTest -j4` | 2 | `build-8-newtest.log` |
| gates, first run (slots inline, file over the line ratchet) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 | `gate-1.log` (`FAIL file-length tests/src/core/NoteEditingCommandsTest.cpp (551)`) |
| registration check, all-sources | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-1.log` (`REPRODUCES`) |
| registration check, fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources-1.log` (`PASS: every tracked source in scope is registered`) |
| final layout build | `cmake --build build --target NoteEditingCommandsTest -j4` | 0 | `build-8-test.log` |
| final layout run | `ctest -R '^NoteEditingCommandsTest$' --output-on-failure` | 0 | `test-6-green.log` |

### Step 4b - the test catches the bug (final layout)

Product files only (`include/Note.h`, `src/core/Note.cpp`,
`src/core/ControlCommandsNoteClipboard.cpp`, `src/tracks/MidiClip.cpp`):

```
git diff -- include/Note.h src/core/Note.cpp src/core/ControlCommandsNoteClipboard.cpp \
  src/tracks/MidiClip.cpp > $LOG/fix.patch                                        DIFF_EXIT=0   (146 lines)
git apply -R $LOG/fix.patch                                                       REVERT_EXIT=0
cmake --build build --target zene NoteEditingCommandsTest -j4 > build-9-red.log    BUILD_EXIT=0
cd build/tests && ctest -R '^NoteEditingCommandsTest$' --output-on-failure \
  > $LOG/test-7-red.log                                                           TEST_EXIT=8
git apply $LOG/fix.patch                                                          REAPPLY_EXIT=0
cmake --build build --target zene NoteEditingCommandsTest -j4 > build-10-green.log BUILD_EXIT=0
cd build/tests && ctest -R '^NoteEditingCommandsTest$' --output-on-failure \
  > $LOG/test-8-green.log                                                         TEST_EXIT=0
```

`test-7-red.log` without the product change:

```
FAIL!  : NoteEditingCommandsTest::sliceCutsThePitchCurveAtTheCut() Compared lists differ at index 1.
FAIL!  : NoteEditingCommandsTest::theKnifeCutSplitsThePitchCurveToo() Compared lists differ at index 1.
Totals: 20 passed, 2 failed, 0 skipped, 0 blacklisted, 609ms
0% tests passed, 1 tests failed out of 1
```

`test-8-green.log` with it: `100% tests passed out of 1`, EXIT=0. The family was rebuilt against the
re-applied fix and re-run afterwards (`build-11-family.log` EXIT=0, `test-9-family.log` `100% tests passed
out of 22`, EXIT=0), so the 22 binaries ctest ran are the ones linked with the fix.

## Gates (final)

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-2.log 2>&1
EXIT=0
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

**The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes, both
directions were run in this session with the final test layout: `git apply -R logs/fix.patch` (EXIT=0),
rebuild (`build-9-red.log` EXIT=0), `ctest` EXIT=8 with the two slots failing (`test-7-red.log`);
`git apply logs/fix.patch` (EXIT=0), rebuild (`build-10-green.log` EXIT=0), `ctest` EXIT=0
(`test-8-green.log`). It also failed before any product change existed (`test-1-red.log`, EXIT=8).

**The test is deterministic: no wall-clock timing, sleeps or races.** No clock, no sleep, no second
thread. The fixture is `Engine::init(true)` plus one track and clip; the curve is injected through
`note.pitch_curve_set` with fixed literals (`{0:0, 48:6}`, `{0:0, 24:6}`, `{0:0, 96:8}`), the cut ticks are
fixed (24, 36, and the knife's 24), and every assertion reads the state straight back through
`note.pitch_curve_get` on the ids the commands returned. Nothing plays audio, so no render period or
timer is involved.

**The fix is at the cause and complete: every caller and sibling checked and consistent.** Cause: the
right half was a copy of the note whose curve points were never rebased (copy ctor sharing at
`src/core/Note.cpp:224`, deep copy at `:326`). Callers/siblings: `note.slice`
(`src/core/ControlCommandsNoteClipboard.cpp:160`), `MidiClip::splitNotes` (`src/tracks/MidiClip.cpp:370`,
the same family, kept consistent) and `MidiClip::splitNotesAlongLine` (`src/tracks/MidiClip.cpp:406`, the
piano roll knife at `src/gui/editors/PianoRoll.cpp:2432`) - all three now go through
`Note::splitDetuning`, and the knife has its own assertion. `MidiClip::splitNotesAlongLine` gained no
branch (one call), so its baseline CCN 11 is unchanged, and the complexity gate reports no new item.
Not split on purpose, listed below: `note.ratchet`, whose repeats are the same note rather than a cut.

**No collateral damage: old projects and saved data load as before; no new limit or check.** The
serializer, loader and file format are untouched; `Note::splitDetuning` returns before touching anything
when the note has no curve (`src/core/Note.cpp:843`), so slicing a curve-less note produces exactly the
notes and the one undo step it produced before (the pre-existing `sliceCutsTheCrossedNotesAsOneEdit`
still passes). A curve whose points all lie before the cut is not rewritten at all (no closing point is
added when the value at the cut already equals the last point's out value,
`src/core/Note.cpp:876-884`), so the saved bytes of an unaffected half do not change. No gate limit,
allowlist or baseline was edited.

**Undo, commands, realtime.** No control command was added or renamed and the commands snapshot is
untouched. The curve edits ride the checkpoint each path already took, so a slice is still one undo step
(asserted in `sliceCutsThePitchCurveAtTheCut`, which restores both halves and the whole curve with one
`control.undo`). `splitDetuning` allocates, so it is called only from the command handler and the piano
roll's mouse handler - nothing on the audio thread was changed, and no logging or locking was added to a
render path.

**If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it.** Not applicable:
the verdict is FIXED, with the RED output quoted above (`test-7-red.log`, EXIT=8) and the cause cited at
`src/core/ControlCommandsNoteClipboard.cpp:152` / `src/core/Note.cpp:224,326`.

**Sibling commands in the command file I changed.** `src/core/ControlCommandsNoteClipboard.cpp` registers
`note.remove_many`, `note.slice`, `note.copy`, `note.cut`, `note.paste` and `note.duplicate`. Only
`note.slice` changes a note's timing in place, so only it cuts a curve: `note.remove_many`/`note.cut`
delete notes (their curves leave with them), `note.copy` copies whole notes into the process clipboard
(unchanged curve, correct - a paste places the whole note), and `note.paste`/`note.duplicate` place
copies of whole notes, which get a fresh deep-copied curve via `Note::clone()`. `note.ratchet` (a
different file, `src/core/ControlCommandsNoteShape.cpp`) repeats a note as shorter copies and would
deserve the same trim; it is not this finding's path and is listed under Other findings rather than
changed here.

## Other findings

- `note.ratchet` (`src/core/ControlCommandsNoteShape.cpp`) and `note.repeat`/`note.flam` shorten or
  repeat notes without trimming the pitch curve, exactly as `note.slice` did. Same class of defect,
  different verb family; not touched here.
- MidiClip split siblings now cut the curve, but the piano roll's own *resize* gestures leave a note's
  points past its new end in place (harmless for playback, visible in the detuning lane). Pre-existing,
  not changed.
- The lane build tree cannot take a new test target: configuring is refused by the build guard
  (`configure-2.log`, EXIT=97) and the generated Makefiles have no rule for one
  (`build-8-newtest.log`, EXIT=2). New tests in this lane have to live in an existing target, which is
  why Gate 7 headroom decides where they go.
