FIXED

Cluster `new-p20-69-port`: "Port: Cloning steps drops their chance settings"

## Verdict: REAL, fixed

A step's chance is `Note::probability()` (`include/Note.h:164-165`; the step
view's own header names it: "chance Note::probability() / setProbability()
0..1, 1 = always", `src/core/ControlCommandsNoteStep.cpp:12`, and the beat
clip's "Step % Chance" menu writes it, `src/gui/ClipEditsMenu.cpp:319-328`).
Before this fix `MidiClip::cloneSteps()` (`src/tracks/MidiClip.cpp`, was
638-657) created a fresh step note via `setStep()`/`addStepNote()` and copied
only key, length, panning and volume. The chance was never copied, so every
cloned step reset to 1 (always plays). The same cherry-picked list also
dropped the velocity jitter, the ratchet (`NoteConditions::repeats`), mute,
slide and every other per-note setting added after that list was written.

## Fix

`src/tracks/MidiClip.cpp:638-664` (`cloneSteps()`): clone the whole note
instead of enumerating fields — `Note copy = *toCopy;`, clear the transient
state that belongs to the source's position/edit session
(`forgetTiming()` — the copy-at-a-new-position idiom of
`src/core/ControlCommandsNoteTools.cpp:322-327` — plus `setSelected(false)`
and `setIsPlaying(false)`, matching the fresh note the old code created),
set the cloned step's position, and `addNote(copy, false)`. A target step
that already carries a note (only reachable from a malformed load whose step
count is below its highest step note) is left alone rather than duplicated.

Siblings checked, all already whole-note copies and left unchanged:
`MidiClip::splitNotes()` (`src/tracks/MidiClip.cpp:376-380`),
`splitNotesAlongLine()` (`:406-424`), the note-repeat tool
(`src/core/ControlCommandsNoteTools.cpp:322-327`), `Note`'s copy
constructor/assignment (carry probability and velocity jitter,
`src/core/Note.cpp:227-228,258-259`) and the `MidiClip` copy constructor's
`Note::clone()` loop (`src/tracks/MidiClip.cpp:78-81`). Both entry points —
the `MidiClipView` "Clone Steps" action (`src/gui/clips/MidiClipView.cpp:359-360`)
and `PatternEditor::cloneSteps()` → `makeSteps(true)`
(`src/gui/editors/PatternEditor.cpp:87-90,298-309`) — call the one fixed
function. The remaining `setStep(true)` creation path (`addStepNote`) makes
brand-new steps, where defaults are correct.

No header changed, no serialisation change (a cloned note now saves the same
optional `prob`/`veljit`/`rep` attributes its source saves), no new control
command, and no journal/undo behaviour change (`cloneSteps()` took no
checkpoint before and takes none now; it reaches notes through the same
`addNote()` it used via `setStep()`). `cloneSteps()` runs on the editing
thread from menu slots, never the audio thread; nothing realtime-palatable
was added to any per-period path. TSan was not run (not available on this
box); the copy happens under the same instrument-track lock `addNote()`
already took for the old path.

## Regression test

`tests/src/core/ClipSerialisationTest.cpp:546`
(`cloningStepsPreservesChanceAndTheOtherStepSettings`): a step carrying
probability 0.5, velocity jitter 0.25, ratchet x2, mute, slide, a
pre-quantise timing, selected and playing state is cloned; the clone must
carry the chance/jitter/ratchet/mute/slide/key/length/volume/panning at the
doubled step position with a fresh id, must not carry the source's transient
selection/playing/pre-quantise state, a default step's clone must stay at
chance 1, the source must be untouched, and a second `cloneSteps()` must
carry the chance into the next copy too. Deterministic: no timing, sleeps or
races; exact float values (0.5/0.25).

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-69-port.r2/logs`

RED (test written before the fix, product untouched):
- `cmake --build build --target ClipSerialisationTest -j4 > .../build-01.log 2>&1` — EXIT=0
- `ctest -R ClipSerialisationTest --output-on-failure > .../test-01-red.log 2>&1` (from `build/tests`) — EXIT=8
  FAIL: `cloned->probability()` actual 1, expected 0.5,
  `tests/src/core/ClipSerialisationTest.cpp:586`.

GREEN:
- `cmake --build build --target zene ClipSerialisationTest -j4 > .../build-02-green.log 2>&1` — EXIT=0
- `ctest -R ClipSerialisationTest --output-on-failure > .../test-02-green.log 2>&1` — EXIT=0 (1/1 passed)
- Neighbouring families: `cmake --build build --target MidiProbabilityPersistenceTest NoteRandomTest MidiClipStepMenuTest -j4 > .../build-03-family.log 2>&1` — EXIT=0;
  `ctest -R "MidiProbabilityPersistenceTest|MidiClipStepMenuTest|NoteRandomTest" --output-on-failure > .../test-04-family.log 2>&1` — EXIT=0 (3/3 passed).
  (`test-03-family.log`, EXIT=8, was those three binaries not yet built —
  "Not Run"; rebuilt above and re-run as test-04.)

4b proof (test catches the bug):
- `git diff -- src/tracks/MidiClip.cpp > .../logs/fix.patch` — EXIT=0
- `git apply -R .../logs/fix.patch` — EXIT=0; rebuild `ClipSerialisationTest` (`build-04-reverted.log`) — EXIT=0;
  `ctest -R ClipSerialisationTest ... > .../test-05-red-reverted.log 2>&1` — EXIT=8 (1 failed)
- `git apply .../logs/fix.patch` — EXIT=0; rebuild (`build-05-reapplied.log`) — EXIT=0;
  `ctest -R ClipSerialisationTest ... > .../test-06-green-reapplied.log 2>&1` — EXIT=0 (1/1 passed)
- `cmake --build build --target zene -j4 > .../build-06-zene.log 2>&1` — EXIT=0 (final tree)

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-69-port > .../logs/gates-01.log 2>&1` — EXIT=0.
  Table: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression
  PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS,
  complexity PASS (no new item in your files), file-length PASS — RESULT: PASS.
  (`src/tracks/MidiClip.cpp` is already registered in
  `tests/upstream-modifications.txt:1045`; the test file is already a fork
  source. No registration file changed.)

## Self-check

Answers to the submit-check ASK items, each with its evidence above:

- "The regression test FAILS with your product change reverted and PASSES
  with it (exit codes)": RED EXIT=8 (test-01-red.log; also the 4b revert
  run, test-05-red-reverted.log) and GREEN EXIT=0 (test-02-green.log; also
  the 4b re-apply run, test-06-green-reapplied.log).
- "The test is deterministic: no wall-clock timing, sleeps or races (name
  the seam or injected values it uses)": it drives `MidiClip::cloneSteps()`
  directly on a headless clip and asserts on the resulting notes — no
  playback, clock, sleep or thread involved. The injected values are the
  source step's settings themselves (probability 0.5, velocity jitter 0.25,
  ratchet repeats 2), read back exactly.
- "The fix is at the cause and complete: every caller and sibling of what
  you changed was checked and stays consistent": both callers reach the one
  fixed function (`src/gui/clips/MidiClipView.cpp:359-360`,
  `src/gui/editors/PatternEditor.cpp:87-90,298-309`); the sibling whole-note
  copy paths (`splitNotes`, `splitNotesAlongLine`, the note-repeat tool,
  `Note`'s copy constructor, the `MidiClip` copy constructor) are listed
  with file:line in "Fix" above and were left unchanged because they already
  copy the whole note — `cloneSteps()` was the only cherry-picking path.
- "No collateral damage: old projects and saved data still load as before,
  and any limit or check you added does not hit other callers that
  legitimately exceed it": no format change and no numeric limit added; the
  one guard added (skip an already-occupied target step,
  `src/tracks/MidiClip.cpp:648`) only fires on a malformed load and rejects
  no legitimate caller. MidiProbabilityPersistenceTest PASSes (test-04).
- "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)
  or the intended contract that shows it": not applicable — verdict is
  FIXED, with the pre-fix evidence at the top of this report.

- Test fails without the fix and passes with it: yes — RED EXIT=8
  (test-01-red.log, probability 1 vs 0.5), GREEN EXIT=0 (test-02-green.log),
  and the 4b revert/re-apply cycle EXIT=8 → EXIT=0
  (test-05-red-reverted.log / test-06-green-reapplied.log).
- No skip added: the new slot uses only QVERIFY/QCOMPARE; no QSKIP,
  QEXPECT_FAIL or equivalent anywhere in the change.
- Complexity/file-length: gates PASS with no new item (`gates-01.log` EXIT=0);
  `cloneSteps()` remains a single loop with one branch.
- Registration: no new product or test file; both changed files were already
  registered and feature_check's fork-sources gate PASSes.
- Realtime/undo/commands: `cloneSteps()` is an editing-thread menu slot; the
  fix adds no audio-thread allocation/lock/log, no control command, and no
  journal checkpoint change. Local TSan does not run on this box.
- Old projects: no format change; probability/velocity-jitter/repeats remain
  optional attributes written only when set, and
  MidiProbabilityPersistenceTest PASSes in the family run (EXIT=0).
- GUI evidence: the change is in `src/tracks/MidiClip.cpp`, not `src/gui`, so
  no screenshot applies; the GUI step-menu family test
  (MidiClipStepMenuTest, which drives the chance menu) PASSes (EXIT=0).
- Collateral: cloned notes keep their fresh ids, sources are untouched, and
  transient selected/playing/pre-quantise state is explicitly not carried —
  all pinned by the regression slot.

## Other findings

None. (The one sibling the patrol did not name — the ratchet disappearing on
clone — is fixed by the same whole-note copy and pinned in the test.)
