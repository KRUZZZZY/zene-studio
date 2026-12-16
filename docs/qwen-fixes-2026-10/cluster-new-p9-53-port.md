FIXED

## Verdict

REAL, fixed. `note.rotate`'s MIDI path formed its span, wrap and split point in `tick_t`
(int32) at `src/core/ControlCommandsNoteTools.cpp:376-394` (pre-fix lines). A clip's length and
start offset are unbounded `tick_t` values — `Clip::changeLength` and
`Clip::setStartTimeOffset` validate nothing (`src/core/Clip.cpp:318-325`, `:404-407`), and
`MidiClip::loadSettings` reads `len`/`off` with `toInt()` (`src/tracks/MidiClip.cpp:564,576`) —
so with `span = length - offset` near `INT_MAX`, or `offset` negative enough that
`length - offset` exceeds `INT_MAX`, each of `length - offset`, `relative + amount`, the
`+ span` of the double-modulo, and `offset + span - rotated` overflowed signed `tick_t`
(undefined behaviour), parking notes at wrapped-wrong ticks for a schema-legal `amount`
(±192*256, `ControlCommandsNoteTools.cpp:506`).

## Evidence

- Reachability: `include/LmmsTypes.h:35` — `using tick_t = std::int32_t;`. `Clip::changeLength`
  (`src/core/Clip.cpp:318-325`) stores any `TimePos` unchecked; an existing test already drives
  a clip to `tick_t::max()` in `tests/src/core/RecordToolsTestParts1.h:355`. Note positions are
  bounded by `Note::loadSettings`' clamp to `[0, MaxSongLength-1]` with
  `pos + len <= MaxSongLength` (`src/core/Note.cpp:677-681`), so the regression keeps every
  note loadable while the span arithmetic still overflows.
- Siblings checked: the audio path (`audioloop::rotated`, `src/core/ClipAudioLoop.cpp:174-195`)
  already does everything in `int64`; `note.repeat` already widens its sum to `qint64`
  (`ControlCommandsNoteTools.cpp:311-313`, citing `checkNewEndPosition()`). The MIDI rotate was
  the outlier.
- Fix (`src/core/ControlCommandsNoteTools.cpp:359-405` post-fix): the span, wrap and split are
  formed in `qint64` (values are differences/sums of two `tick_t`s plus `amount`, needing one
  more bit than `tick_t` holds), and narrowed to `tick_t` only where the result is provably a
  tick inside the span (or a duration). No behaviour changes for in-range spans: the modulo is
  the same expression, widened. No handle/schema change, no control command added, no audio-thread
  code touched (this is a control-thread command handler).

## Commands (EXIT codes; logs in `.../new-p9-53-port.r2/logs`)

| Log | Command | EXIT |
|---|---|---|
| `build-red-1.log` / `test-red-1.log` | `cmake --build build --target NoteToolsValidationTest -j4`; `ctest -R '^NoteToolsValidationTest$' --output-on-failure` (from `build/tests`) | 0 / 8 (2 new cases FAIL on unfixed code) |
| `build-green-1..4.log` / `test-green-1..4.log` | rebuild + same ctest after the fix (intermediate failures were test-expectation errors on unreachable states, corrected) | 0 / 0 (`test-green-4.log`: 11 passed) |
| `fix.patch` | `git diff -- src/core/ControlCommandsNoteTools.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| `build-red-final.log` / `test-red-final.log` | rebuild + ctest with the fix reverted | 0 / 8 (both new cases FAIL: spurious split / wrong tick) |
| `build-green-final.log` / `test-green-final.log` | `git apply logs/fix.patch`; rebuild `NoteToolsValidationTest zene`; ctest | 0 / 0 |
| `build-family.log` / `test-family-2.log` | `ctest -R '^(NoteToolsTest\|NoteToolsValidationTest\|NoteToolsTimingTest\|NoteCommandTransactionsTest\|ArrangeToolsTest\|AudioClipLoopTest)$'` | 0 (6/6 pass) |
| `feature-check.log` | `python3 .../feature_check.py <worktree>` | 0 (all PASS, no new complexity/file-length items) |

The regression test (`tests/src/core/NoteToolsValidationTest.cpp`, slots
`rotatingInsideAHugeSpanStaysInRange` and `undoingAHugeSpanRotationRestoresTheNote`) covers:
double-modulo `+span` overflow at `span = INT_MAX`; span overflow (`length - offset > INT_MAX`)
with a negative offset; `pos - offset` overflow at `offset = INT_MIN`; a negative-remainder
control that the old code accidentally got right; a small-span control; and one-step undo
restoring the note exactly. All amounts are schema-legal (±30000 ≤ 49152); no timing, sleeps or
races — positions are set directly.

## Self-check

- **Regression test fails without the fix, passes with it.** `git diff -- src/core/ControlCommandsNoteTools.cpp > logs/fix.patch` (EXIT 0), `git apply -R logs/fix.patch` (EXIT 0), rebuild (EXIT 0), `ctest -R '^NoteToolsValidationTest$'` (EXIT 8: both new slots FAIL — `test-red-final.log`, spurious second note / wrong tick). `git apply logs/fix.patch` (EXIT 0), rebuild `NoteToolsValidationTest zene` (EXIT 0), same ctest (EXIT 0 — `test-green-final.log`).
- **Deterministic, no timing.** The test drives `note.rotate` through `ControlRegistry::invoke` with fixed clip length/offset/note positions set directly via the public setters (`changeLength`, `setStartTimeOffset`, `addNote`) and a fixed `amount`; no wall clock, sleeps, threads or races. The seam is the same command-invoke path the GUI menus use.
- **Fix at the cause, siblings checked.** The overflow was in `rotate()`'s MIDI path only: the audio sibling (`rotateAudio` → `audioloop::rotated`, `src/core/ClipAudioLoop.cpp:174-195`) already computes in `int64`, and `note.repeat` already widens its sum (`ControlCommandsNoteTools.cpp:311-313`). The fix widens exactly the four overflowing expressions in `rotate()` and narrows only results that are ticks inside the span; the command's schema, handler signature and the audio path are unchanged. Callers of `note.rotate` (GUI menus, `ShellCommandMenus.cpp:226`, tests) see identical results for every in-range span.
- **No collateral damage.** No file format, serialiser or schema changed; nothing new is refused — the handler now computes the mathematically correct wrapped position for spans the loader already admits (`MidiClip::loadSettings` reads `len`/`off` unbounded, `src/tracks/MidiClip.cpp:564,576`). In-range behaviour is bit-identical (same double-modulo expression, widened), pinned by the existing `NoteToolsTest` rotate cases and the small-span control in the new test, all passing in the family run (EXIT 0).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable — verdict is FIXED (REAL), evidenced above.

## Other findings

None. (The `MidiClip::updateLength` rounding in `src/tracks/MidiClip.cpp:161-162` and
`Clip::endPosition()` in `include/Clip.h:131-135` also multiply/add in `tick_t`; they are
pre-existing, outside this finding, and were not changed here.)
