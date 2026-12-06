FIXED

# Cluster new-p16-149: NaN probability makes a note fail every playback roll

Finding: `src/core/NoteRandom.cpp:72-78` (BUG 8). `passesProbability()` returned false for a
non-finite probability, so a note carrying one was silent in every playback pass. Current lines:
the function is at `src/core/NoteRandom.cpp:73-85`.

## Decision

The function defect is real and is fixed. The reach the finding describes ("malformed project
data") is not: every writer of `Note::m_probability` already refuses or maps a non-finite value,
so the function's only in-tree caller cannot pass NaN today. The fix is a hardening of the
function's own contract, matching what the same file already does for velocity jitter
(cluster new-p16-150) and what the setter documents.

Code that shows the defect, before the fix:

```
bool passesProbability( float probability, uint32_t seed, int key, int pos, int length )
{
	if( probability >= 1.f ) { return true; }   // false for NaN
	if( probability <= 0.f ) { return false; }  // false for NaN
	return rollUnit( seed, key, pos, length, 0 ) < probability;  // false for NaN
}
```

NaN falls through all three tests and returns false = "never plays", while the sibling
`velocityFactor()` in the same file already guards (`src/core/NoteRandom.cpp:92`). `-inf` also
returned false (`<= 0` is true for `-inf`), i.e. the same "silently mute" direction.

Evidence that the data path is closed on this branch (`8e48d6bd35`):

| Boundary | Code | What it does with a non-finite probability |
| --- | --- | --- |
| Project load | `src/core/Note.cpp:100-105` (`loadMidiDepthValue`) | Non-finite `prob` text ("nan", "inf") is replaced by the fallback 1 before the setter |
| Note setter | `src/core/Note.cpp:394-401` (`Note::setProbability`) | `std::isfinite(probability) ? clamp(probability,0,1) : 1.f` |
| `note.probability_set` | `src/core/ControlCommandsNoteProbability.cpp:87-102` (`checkProbability`) | Refuses non-finite with `InvalidArgs` before the setter |
| `note.step_edit` | `src/core/ControlCommandsNoteStep.cpp:263-276` (`readChance`) | Refuses non-finite with `InvalidArgs` before `setProbability` at line 505 |
| `note.edit` | `src/core/ControlCommandsNoteEdit.cpp:336` | Goes through `Note::setProbability` above |
| Playback caller | `src/tracks/InstrumentTrackNotes.cpp:230` | Passes `note.probability()`, which is finite after every path above |

So NaN cannot reach the roll from data or commands; only a direct call to the free function can.
The fix makes the function total over its input, in the direction the setter and the header's
default already choose: a value this engine cannot mean is "no probability filter", so the note
plays.

## Change

- `src/core/NoteRandom.cpp:82`: the first fast path is now
  `if( !std::isfinite( probability ) || probability >= 1.f ) { return true; }`, with the policy
  documented at lines 77-81. `<cmath>` and `std::isfinite` were already in the file
  (`velocityFactor`, line 92).
- Finite inputs are untouched: `>= 1` still returns before the hash, `<= 0` still never plays, and
  the roll is unchanged for `0 < p < 1`. The only changed answers are for NaN and `-inf`, which no
  reachable path produces (the twin job made the same call for `+inf` jitter).
- No header change (`include/NoteRandom.h:68-71` only documents `>= 1` and `<= 0`, which stays
  true), so no includer was rebuilt beyond the ones the `.cpp` already affects. No new control
  command, no undo step, no audio-thread work: the added check is a branch on a float.

## Regression test

`tests/src/core/NoteRandomTest.cpp`: new slot `probabilityNonFiniteAlwaysPlays()` (comment lines
160-163, slot lines 164-178). For NaN, `+inf` and `-inf` it asserts all 32 fixture notes pass the
roll (`maskCount(...) == NoteCount`), and it re-asserts that the finite bounds still decide
(probability 0 keeps none, 0.5 keeps some). Deterministic: fixed seed 9, fixed fixture, no clock,
no sleep, no thread, no I/O. QTest discovers the slot; no CMake change was needed because
`tests/CMakeLists.txt:718` already builds the file.

## Commands and exit codes

All logs are under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-149.r1/logs`. Builds were
run from the worktree, tests from `build/tests`.

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (test only, fix not yet applied) | `cmake --build build --target NoteRandomTest -j4 > <logs>/build-1-red.log 2>&1` | 0 |
| **RED run** | `ctest -R '^NoteRandomTest$' --output-on-failure > <logs>/test-1-red.log 2>&1` | **8** |
| RED assertion | `logs/test-1-red.log`: `FAIL!  : NoteRandomTest::probabilityNonFiniteAlwaysPlays() Compared values are not the same`, `Actual (maskCount(...)): 0`, `Expected (NoteCount): 32`, `Loc: [../../tests/src/core/NoteRandomTest.cpp(172)]`; `Totals: 10 passed, 1 failed` | |
| GREEN build (zene + test) | `cmake --build build --target zene NoteRandomTest -j4 > <logs>/build-2-green.log 2>&1` | 0 |
| GREEN run | `ctest -R '^NoteRandomTest$' --output-on-failure > <logs>/test-2-green.log 2>&1` | 0 |
| Family build | `cmake --build build --target MidiProbabilityPersistenceTest NoteToolsValidationTest ControlVerbInverseTest -j4 > <logs>/build-3-family.log 2>&1` | 0 |
| Family run | `ctest -R '^(NoteRandomTest\|MidiProbabilityPersistenceTest\|NoteToolsValidationTest\|ControlVerbInverseTest)$' -V > <logs>/test-3-family.log 2>&1` | 0 (`100% tests passed out of 4`) |
| **4b: save product diff** | `git diff -- src/core/NoteRandom.cpp > <logs>/fix.patch` | 0 (18 lines) |
| **4b: revert product change** | `git apply -R <logs>/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target zene NoteRandomTest -j4 > <logs>/build-4-revert.log 2>&1` | 0 |
| **4b: RED with fix reverted** | `ctest -R '^NoteRandomTest$' --output-on-failure > <logs>/test-4-proof-red.log 2>&1` | **8** (`FAIL!  : NoteRandomTest::probabilityNonFiniteAlwaysPlays() Compared values are not the same`; `Totals: 10 passed, 1 failed`) |
| 4b: re-apply fix | `git apply <logs>/fix.patch` | 0 |
| 4b: rebuild with fix | `cmake --build build --target zene NoteRandomTest -j4 > <logs>/build-5-reapply.log 2>&1` | 0 |
| **4b: GREEN with fix restored** | `ctest -R '^NoteRandomTest$' -V > <logs>/test-5-proof-green.log 2>&1` | **0** (`PASS   : NoteRandomTest::probabilityNonFiniteAlwaysPlays()`, `Totals: 11 passed, 0 failed`) |
| 4b: restored diff is identical | `git diff -- src/core/NoteRandom.cpp \| diff - <logs>/fix.patch` | 0 (`IDENTICAL`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gates-1-feature-check.log 2>&1` | 0 (`RESULT: PASS`, 8/8 rows PASS) |

The gate table, verbatim (`gates-1-feature-check.log`):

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

## Requirements check

1. Decision with evidence: FIXED, with the reach table above; the defect is the missing non-finite
   branch at `src/core/NoteRandom.cpp:82`, the fix follows `Note::setProbability`
   (`src/core/Note.cpp:394-401`).
2. Regression test: `probabilityNonFiniteAlwaysPlays` FAILS with the product change reverted
   (EXIT=8, assertion `Actual 0 / Expected 32`) and PASSES with it (EXIT=0).
3. Fix at the cause, complete: the roll is the one place that decides; checked its only caller
   (`src/tracks/InstrumentTrackNotes.cpp:230`), the setter (`Note.cpp:394-401`), the loader
   (`Note.cpp:100-105`, `Note.cpp:729`), and all three command writers
   (`ControlCommandsNoteProbability.cpp:87-102`, `ControlCommandsNoteStep.cpp:263-276`,
   `ControlCommandsNoteEdit.cpp:336`). All agree: non-finite probability means "no filter".
4. No collateral damage: `passesProbability(2.f)`, `(1.f)`, `(0.f)`, `(-1.f)` and the 50% roll are
   unchanged, asserted by the existing slots `probabilityExtremesAreExact` and
   `probabilityDistribution`, which still pass. Projects load exactly as before
   (`MidiProbabilityPersistenceTest`, 10 slots, PASS).
5. Realtime, undo, commands: `passesProbability` is called at scheduling time from
   `InstrumentTrack::notePlaysNow` (`src/tracks/InstrumentTrackNotes.cpp:218-231`); the change adds
   one `std::isfinite` bit test before the existing comparison. No allocation, free, lock, wait,
   I/O or log. No undo step, no control command.
6. Registration and gates: `src/core/NoteRandom.cpp` is already in `tests/fork-sources.txt:2209`;
   the modified test file is already registered in `tests/upstream-modifications.txt:5949`. No new
   files, so no list change. `feature_check.py` RESULT: PASS, 8/8.

## Self-check

1. **The regression test FAILS without the product change and PASSES with it.** With the fix
   reverted from `logs/fix.patch` (`git apply -R`, EXIT=0) and rebuilt
   (`build-4-revert.log`, EXIT=0), `ctest -R '^NoteRandomTest$'` from `build/tests` gives EXIT=8
   with `FAIL!  : NoteRandomTest::probabilityNonFiniteAlwaysPlays() Compared values are not the
   same / Actual 0 / Expected 32` at `NoteRandomTest.cpp(172)` (`logs/test-4-proof-red.log`). With
   the patch re-applied (`git apply`, EXIT=0), rebuilt (`build-5-reapply.log`, EXIT=0), the same
   test gives EXIT=0, `Totals: 11 passed, 0 failed`, and the verbose log names
   `PASS   : NoteRandomTest::probabilityNonFiniteAlwaysPlays()`
   (`logs/test-5-proof-green.log`). The first RED run, before any fix, is the same
   (`logs/test-1-red.log`, EXIT=8). No build failure precedes either assertion: both logs show a
   completed `Linking CXX executable NoteRandomTest`.
2. **Deterministic, no skip.** The slot uses the fixed `s_notes` fixture and the fixed seed 9 and
   calls only the pure `passesProbability`. No clock, sleep, thread, random source or file. There is
   no `QSKIP`/`QEXPECT_FAIL` anywhere in the file (the case runs on this platform, so none is
   needed).
3. **No new control command, no undo change.** `git diff --stat` is
   `src/core/NoteRandom.cpp | 7 ++++++-` and `tests/src/core/NoteRandomTest.cpp | 20 ++++++++++`
   only. Nothing under `src/gui`, so no screenshot is required and none is claimed.
4. **State-sequence artifact not applicable.** Neither changed file matches `src/core/Song*`,
   `*Record*`, `*Undo*`, `*Transport*`, `Take*` or `AudioEngine*`; transport, recording and undo
   state are untouched.
5. **Gates.** `feature_check.py` on the final tree: `RESULT: PASS`, 8/8 rows PASS, EXIT=0
   (`logs/gates-1-feature-check.log`). No gate limit, baseline or test was edited.
6. **Registration.** No file was added; both changed files were already registered
   (`tests/fork-sources.txt:2209`, `tests/upstream-modifications.txt:5949`), and
   `fork-sources` PASSes.

## Other findings

- `include/NoteRandom.h:68-71` documents only `>= 1` and `<= 0`; the non-finite policy is now in
  the `.cpp` comment. Editing the header to repeat it would rebuild every includer for a comment,
  so it was left alone, matching cluster new-p16-150.
- `docs/MIDI-DEPTH.md:77` lists `passesProbability()` without the non-finite rule; the doc is a
  design note, not a contract, and changing it is outside this bug.
- Sibling paths verified as already hardened and not changed: `readChance`
  (`ControlCommandsNoteStep.cpp:263-276`), `checkProbability`
  (`ControlCommandsNoteProbability.cpp:87-102`), `readJitter`
  (`ControlCommandsNoteRandom.cpp:196-231`). The pattern that produced this bug is a "two bound
  comparisons" fast path; both functions in `NoteRandom.cpp` now test `std::isfinite` first, so a
  shared guard is not needed and no broader static rule is proposed.
