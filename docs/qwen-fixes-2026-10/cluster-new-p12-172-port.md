FIXED

# cluster new-p12-172-port — slide draw mode marked every tone of a generated chord as a slide

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-172-port`
Branch: `bugs/qwen-new-p12-172-port-port`
Base: `6eb5ab5b31` (contains `050/m0-train-79` and `050/m0-train-83`)
Logs for this port run: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-172-port.r3/logs`

## Port checkpoint

The accepted original stack (`new-p12-172`, tip `4d4198af8b`) was reapplied on top of the
current target HEAD `6eb5ab5b31`. The only conflict was `tests/CMakeLists.txt`:
the target branch already carried the `SampleEditorUndoKeyTest` entry, so that entry is retained
unchanged (`tests/CMakeLists.txt:1594` and `:5146`) and `PianoRollSlideChordTest` is registered
alongside it:

* `tests/CMakeLists.txt:2065` — `src/gui/PianoRollSlideChordTest.cpp`, directly after
  `src/gui/PianoRollUndoKeyTest.cpp` (`:2063`).
* `tests/CMakeLists.txt:5145` — `set_tests_properties(PianoRollSlideChordTest PROPERTIES
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen")`, between `PianoRollUndoKeyTest` (`:5144`) and
  `SampleEditorUndoKeyTest` (`:5146`).

The `PianoRoll.cpp` fix, the test file, and the `tests/all-sources.txt`,
`tests/fork-sources.txt` and `tests/upstream-modifications.txt` entries were carried unchanged
from the accepted stack.

## Verdict: REAL — what the code did and what it does now

Before the fix, the draw tool wrote the same flag on every tone it generated
(`src/gui/editors/PianoRoll.cpp:1865-1886` at the original base): the tone under the cursor and
every note of the chord loop both called `new_note.setSlide( m_slideDrawMode )`.

The play-time contract is not "any earlier note in the file" but the note immediately before the
slide in playback order:

* `include/Note.h:152-158` — a slide "glides from the nearest preceding note in the same clip".
* `src/tracks/InstrumentTrackNotes.cpp:149-154` — the engine stamps the source as
  `( *( note - 1 ) )->key()`.
* `include/Note.h:304-316` — `Note::lessThan` orders by position, and on one tick by **descending
  key**. The chord table's offsets are all >= 0 (`src/core/InstrumentFunctions.cpp:45-46`), so a
  drawn chord's lowest tone sorts last among its simultaneous siblings; its `*( note - 1 )` is a
  tone that starts on the same tick. Every chord tone therefore glided from a simultaneous sibling,
  which is the reported bug.

The rule fixed at the cause (`src/gui/editors/PianoRoll.cpp:1887-1923`):

```
1901  const bool slides = m_slideDrawMode && ( chord.size() <= 1 || arpeggio );
1907  new_note.setSlide( slides );      // the tone under the cursor
1922  new_note.setSlide( slides );      // each generated tone
```

A chord of two or more simultaneous tones is regular notes. A single draw (no chord) stays a
slide. An arpeggio (Shift; every tone starts after the tone before it) stays a chain of slides.
The round-2 correction is preserved: the chord table's **octave** entry is one tone
(`src/core/InstrumentFunctions.cpp:45`, `{ 0, -1 }`, with `Chord::size()` counting tones up to the
`-1` terminator at `:152-164`), so `chord.size() <= 1` keeps the slide the tool gives a one-tone
selection. The draw still adds one `addJournalCheckPoint()` before the whole chord
(`src/gui/editors/PianoRoll.cpp:1874`), so undo stays one honest step. No audio-thread code was
touched.

## Test matrix

`tests/src/gui/PianoRollSlideChordTest.cpp` (438 lines, new) drives the person's own controls in
the real `PianoRollWindow`: the note-tools menu's **Slide notes** item (`QAction::trigger`),
the toolbar's **Chord** box (`ComboBoxModel::setValue`), and a press/release in the roll's note
area (`QTest::mousePress`/`mouseRelease`). It reads the flags the clip received and checks the
play-time contract that every slide's predecessor starts strictly earlier.

| case | path covered | what it pins |
|---|---|---|
| `aChordDrawnWithTheSlideToolIsRegularNotes` (`:333`, assertions at `:353`) | normal path + the finding | note before, Major chord, slide tool on: 4 notes, 3 chord tones on one tick, **none** a slide; no slide follows a simultaneous note |
| `aNoteDrawnWithTheSlideToolWithoutAChordIsASlide` (`:360`) | single note / no chord | one note, one slide, contract holds |
| `aSingleToneChordDrawnWithTheSlideToolIsASlide` (`:378`) | edge/reconfiguration: one-tone octave selection | earlier note stays regular; one octave tone is a slide; contract holds; connector visible in the screenshot |
| `anArpeggioDrawnWithTheSlideToolKeepsItsChainOfSlides` (`:407`) | sibling path: Shift arpeggio | three sequential tones, all three slides, contract holds |
| `aChordDrawnWithoutTheSlideToolHasNoSlides` (`:422`) | tool off | chord unchanged, zero slides |

Platform/build: the test uses only Qt widgets, `QtTest` and the in-tree test harness
(`GuiTestApplication`), with `NotePlayHandleManager::init()` in `initTestCase` and
`ControlRegistry::setReady(true)` as required; no Qt-6-only API is introduced. No wall-clock
timing, sleeps, timers or races: fixed widget points, `QTest::qWaitForWindowExposed` only for
window exposure, and no elapsed-time assertions. The screenshot is taken after the case asserts
and only when `ZENE_PROOF_SCREENSHOT` / `ZENE_PROOF_SCREENSHOT_OCTAVE` name a file.

## Commands and EXIT codes (this port run)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-172-port.r3/logs`.

| step | command | EXIT / result |
|---|---|---|
| build/reconfigure target | `cmake --build build --target zene -j4` → `build-1-zene.log` | **0** |
| **4b** write product patch | `git diff -- src/gui/editors/PianoRoll.cpp > …/logs/fix.patch` | **0** |
| **4b** revert product fix | `git apply -R …/logs/fix.patch` | **0** |
| **4b** build reverted | `cmake --build build --target zene PianoRollSlideChordTest -j4` → `build-2-red.log` | **0** |
| **4b RED run** | `cd build/tests && ctest -R '^PianoRollSlideChordTest$' --output-on-failure` → `test-1-red.log` | **8** — `FAIL! … 'chordTonesThatAreSlidesProblem(notes).isEmpty()' returned FALSE. (3 of the 4 drawn notes are slides; … (72:61:0 456:72:1 456:69:1 456:65:1))` |
| **4b** restore product fix | `git apply …/logs/fix.patch` | **0** |
| **4b** build restored | `cmake --build build --target zene PianoRollSlideChordTest -j4` → `build-3-green.log` | **0** |
| **4b GREEN run** | `cd build/tests && ctest -R '^PianoRollSlideChordTest$' --output-on-failure` → `test-2-green.log` | **0** — `1/1 Test #752: PianoRollSlideChordTest … Passed` |
| family build | `cmake --build build --target PianoRollRecordTest PianoRollUndoKeyTest SlideNotesTest NoteNoOpEditUndoStepTest NoteEditingCommandsTest NotePlaybackTest -j4` → `build-4-family.log` | **0** |
| family run | `cd build/tests && ctest -R '^(PianoRollSlideChordTest|PianoRollRecordTest|PianoRollUndoKeyTest|SlideNotesTest|NoteNoOpEditUndoStepTest|NoteEditingCommandsTest|NotePlaybackTest)$' --output-on-failure` → `test-3-family.log` | **0** — `100% tests passed out of 7` |
| GUI artifact run | `cd build/tests && ZENE_PROOF_SCREENSHOT=…/logs/proof-chord-drawn.png ZENE_PROOF_SCREENSHOT_OCTAVE=…/logs/proof-octave-slide.png QT_QPA_PLATFORM=offscreen ./PianoRollSlideChordTest` → `test-4-screenshot.log` | **0** — `Totals: 7 passed, 0 failed, 0 skipped`; both `window.screenshot` captures logged |
| gates, before staging new test | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → `gates-1.log` | **1** — `fork-sources` and `all-sources-reproduce` fail because the new test file is still untracked |
| gates, after `git add` of the new test | same command → `gates-2.log` | **0** — all eight rows PASS, `RESULT: PASS` |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-172-port new-p12-172-port` → `submit-1.log` | **0** — `RESULT: PASS - submit`: commits, `working tree clean`, report, tests, registration and gates all PASS; the five ASK items are answered below |

## GUI artifact

Both images were captured by the product's own `window.screenshot` (`window=active`) in the
`test-4-screenshot.log` run above, after the corresponding case asserted. Both were opened and
inspected in this session.

* `proof-chord-drawn.png`, sha256
  `8bfaa12057062843724f1876469bdd9e88d03eadce29b6cadc1efde17c794de6`: the real `PianoRollWindow`
  with the chord box on **Major**. One plain note is drawn before; the three simultaneous chord
  tones at bar 2.4 have **no slide connectors**; an arpeggio drawn afterwards with the same tool
  and chord has the sequential tones joined by **slide connectors**. The connectors prove the
  slide tool was on when the chord was drawn.
* `proof-octave-slide.png`, sha256
  `97eabd45183050a6f302d53b70729e0c7f7198acaa637f13e82aa3bf43e74515`: the chord box on
  **octave**, a note drawn before at C4, and the one tone the octave selection generated joined to
  it by the slide connector — the round-2 state (`chord.size() <= 1` keeps the slide for a
  one-tone chord; `chord.isEmpty()` would have failed the test with `the tone drawn with the
  one-tone octave chord is a regular note`).

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
With `fix.patch` reversed (`git apply -R`, EXIT 0), build `build-2-red.log` EXIT 0 and
`test-1-red.log` EXIT **8**: `FAIL! … 'chordTonesThatAreSlidesProblem(notes).isEmpty()' returned
FALSE. (3 of the 4 drawn notes are slides; a chord's tones all start on one tick, so none of them
has a note before it (72:61:0 456:72:1 456:69:1 456:65:1))`. After restoring the patch
(`git apply`, EXIT 0), build `build-3-green.log` EXIT 0 and `test-2-green.log` EXIT **0**:
`1/1 Test #752: PianoRollSlideChordTest … Passed`. The suite also holds the round-2 one-tone
octave case, which fails if the rule regresses to `chord.isEmpty()`.

**ASK: The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values).**
The test injects the interaction through the real widgets: `QAction::trigger()` on the
"Slide notes" item, `ComboBoxModel::setValue` on the chord box, and synthetic
`QTest::mousePress`/`mouseRelease` at fixed points inside the roll. There is no timer,
no `QTest::qWait`, no sleep and no elapsed-time assertion; notes and positions are read from the
clip, never measured. `QTest::qWaitForWindowExposed` waits only for window exposure. The artifact
capture is gated by an environment variable and happens after the assertions.

**ASK: The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
The only product change is the two draw sites in `src/gui/editors/PianoRoll.cpp:1901-1922`. The
note command family writes the flag from an explicit argument
(`ControlCommandsNoteSlide.cpp`, `ControlCommandsNoteEdit.cpp`) and does not generate chords, so
nothing there changes. Siblings covered by the suite: single note without a chord (still a slide),
one-tone octave selection (still a slide), Shift arpeggio (still a full chain of slides), chord
with the tool off (unchanged). The other GUI path that generates notes (`NoteEditor`/`NoteCanvas`)
has no chord or slide drawing. Playback and connector painting are untouched: the fix only stops
setting the flag on simultaneous chord tones, it never adds one. The whole draw remains one clip
journal checkpoint (`src/gui/editors/PianoRoll.cpp:1874`); `PianoRollUndoKeyTest` passes.

**ASK: No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
No serialization change: `Note::saveSettings`/`loadSettings` and the optional `slide` attribute
are untouched; nothing was added that could refuse data. The only behaviour that changes is what
the slide tool marks: two or more simultaneous tones drawn as a chord are regular notes; a single
draw, an arpeggio and the one-tone octave selection keep their slides. `SlideNotesTest` (attribute
round-trip) and `NoteNoOpEditUndoStepTest` pass in the family run (`test-3-family.log`, 7/7).

**ASK: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it.**
Not applicable — the verdict is FIXED.

## Other findings (not fixed here)

1. `src/tracks/InstrumentTrackNotes.cpp:151-154` resolves a slide's source as `*( note - 1 )`
   without requiring that note to start strictly earlier. Projects saved before this fix that
   contain a chord drawn with the slide tool keep gliding from a simultaneous sibling when played.
   Changing the play-time rule would also change how existing projects sound and is outside this
   finding.
2. `src/gui/editors/PianoRoll.cpp` draws the slide connector from `notes()[i-1]` whatever its
   tick, so such an old project also shows a connector between simultaneous notes.
3. The note-tools tooltip ("Draw slide (portamento) notes that glide from the previous note")
   does not say that a chord draw ignores the tool; `data/manual/index.html` has no word on it
   either.
