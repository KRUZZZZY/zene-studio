FIXED

`Note::loadSettings()` now drops a note's pitch curve when the note element it loads carries no
detuning child, so a saved state restored into a note that has a curve comes back identical to a
fresh note loaded from that same element. Before the change the curve (helper and points) stayed
attached and the restored note disagreed with its element.

## Evidence: the defect was real

- **The load path had no reset on absence.** `src/core/Note.cpp:780-784` (before the fix) was
  `if( _this.hasChildNodes() ) { createDetuning(); m_detuning->loadSettings( _this ); }` with no
  `else`. `m_detuning` is only ever non-null after `createDetuning()` or a copy
  (`src/core/Note.cpp:199,224,260`; `include/Note.h:403,405`), and `InlineAutomation::loadSettings`
  does nothing when the `<automationclip><detuning>` child is absent
  (`src/core/InlineAutomation.cpp:47-60`). A curve is written only when it has points
  (`src/core/InlineAutomation.cpp:33-41`, called from `src/core/Note.cpp:657-660`), so an element
  saved before the curve has no children at all - and loading it left the live curve in place.
- **`restoreState()` is `loadSettings()`.** `src/core/SerializingObject.cpp:70-77` (public API);
  the repo's own note-curve test uses exactly that pair as the model of a note-state restore
  (`tests/src/core/NoteCurvesAcrossTest.cpp:133-136`).
- **The intended contract is reset-on-absence, stated in this repo's code.**
  `src/core/ControlCommandsClipTrim.cpp:12-15` says of `SampleClip::loadSettings`:
  "there is NO reset-on-absence for the window (compare `Note::loadSettings`, which reads
  `attribute("prob", "1")` and therefore DOES reset on absence)". Every other optional field of a
  note is read that way (`key`/`vol`/`pan`/`len`/`pos`/`type`/`slide`/`id`/`prob`/`veljit`/`mute`/
  `relvel`/`qpos`/`qlen`/`conditions`/`mpe*`, `src/core/Note.cpp:641-778`); detuning was the single
  exception. Sibling loaders clear before they read: `AutomationClip::loadSettings`
  (`src/core/AutomationClip.cpp:1267-1281`, `clearObjects()`/`clear()`), `ChordTrack::loadSettings`
  (`tests/src/core/ChordTrackTest.cpp:329-345`, `loadSettingsClearsFirst`).
- **Which callers are affected, and which are not.** Project load is *not* affected: every live
  loader constructs a fresh `Note` per element (`src/tracks/MidiClip.cpp:526-535` clears the note
  list then `new Note` + `restoreState`; `src/gui/editors/PianoRoll.cpp:646-648` ghost notes;
  `src/gui/editors/PianoRoll.cpp:4931-4934` paste). The disagreement was reachable through the
  public `Note::restoreState` state-load contract - the same element-restore the repo uses to model
  checkpoints - and it would have kept an old curve for any restore into a live note. The fixed
  behaviour is also what a fresh note already did, so nothing that worked before changes.

## The fix

`src/core/Note.cpp:780-792`:

```cpp
	if( _this.hasChildNodes() )
	{
		createDetuning();
		m_detuning->loadSettings( _this );
	}
	else
	{
		// Reset on absence, like every attribute above: an element with no
		// detuning child describes a note without a pitch curve, so loading it
		// into a note that has one must drop the curve. ...
		clearDetuning();
	}
```

`clearDetuning()` is `m_detuning.reset()` (`include/Note.h:405`), the API the curve command itself
already uses (`src/core/ControlCommandsNoteCurves.cpp:135`). It drops only this note's reference: a
copy that shares the helper keeps its own (`src/core/Note.cpp:224`), which is the rule `Note.h:405`
documents. No header changed, no new command, no undo change; `loadSettings` runs on the editing
thread only (project load, restore), and the change allocates and locks nothing.

## Test matrix

| path | what the test does | result |
| --- | --- | --- |
| normal | an element **with** a `<detuning>` curve still loads its points into a fresh note and into a note that had none | covered by the existing `aNoteCarriesItsOwnPitchCurve` (`tests/src/core/NoteCurvesAcrossTest.cpp:119-144`), still passes |
| removal (the bug) | save the element before the curve, add the curve through `note.pitch_curve_set`, restore the saved element into the same note | new `restoringACurveFreeElementDropsTheCurve`, fails before, passes after |
| failure / absence | the element has no children at all (no attribute and no child describes a curve) | same case: `detuning() == nullptr`, `!hasDetuningInfo()` |
| reconfiguration | a note that already has a curve is re-loaded from a curve-free element (the "different state into the same object" case) | same case; `AutomationClip::loadSettings` replaces points for the curve-present direction |
| exhaustion | not applicable - a load is one pass over one element; no queue, budget or buffer to exhaust | - |
| audio thread | `Note::loadSettings` is not on the render path (project load, restore); the fix adds no allocation, lock, I/O or log | - |
| platforms | `std::shared_ptr::reset()` and `QDomElement` only; no POSIX path, no Qt-6-only call | - |

## Regression test

`tests/src/core/NoteCurvesAcrossTest.cpp:150` - `restoringACurveFreeElementDropsTheCurve()`.
It saves the note's element before the curve (`QVERIFY2(!saved.hasChildNodes(), ...)`), drives the
product command that adds the curve (`note.pitch_curve_set`), asserts the note now has one, then
restores the saved element into the same note and asserts `!hasDetuningInfo()`,
`detuning() == nullptr`, and the same answer as a fresh `Note` loaded from that element.
Deterministic: no timing, sleeps, threads or wall clock; the saved `QDomDocument` element is the
injected state.

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-92.r1/logs`.
Builds and tests were run with the worktree at
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-92`.

| step | command | EXIT | log |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target NoteCurvesAcrossTest -j4` | 0 | `build-1-red.log` |
| RED run | `cd build/tests && ctest -R NoteCurvesAcrossTest --output-on-failure` | **8** | `test-1-red.log`: `FAIL! : NoteCurvesAcrossTest::restoringACurveFreeElementDropsTheCurve() '!note->hasDetuningInfo()' returned FALSE.` at `NoteCurvesAcrossTest.cpp(169)` |
| GREEN build | `cmake --build build --target zene NoteCurvesAcrossTest -j4` | 0 | `build-2-green.log` |
| GREEN run | `cd build/tests && ctest -R NoteCurvesAcrossTest --output-on-failure` | 0 | `test-2-green.log` |
| GREEN function | `cd build/tests && ./NoteCurvesAcrossTest` | 0 | `test-3-green-fn.log`: `Totals: 14 passed, 0 failed` |
| 4b patch out | `git diff -- src/core/Note.cpp > <logs>/fix.patch` | 0 | `fix.patch` (9 added lines) |
| 4b revert | `git apply -R <logs>/fix.patch` | 0 | - |
| 4b RED build | `cmake --build build --target zene NoteCurvesAcrossTest -j4` | 0 | `build-3-proof-red.log` |
| 4b RED run | `cd build/tests && ctest -R NoteCurvesAcrossTest --output-on-failure` | **8** | `test-4-proof-red.log`, same assertion at `NoteCurvesAcrossTest.cpp(169)` |
| 4b re-apply | `git apply <logs>/fix.patch` | 0 | - |
| 4b GREEN build | `cmake --build build --target zene NoteCurvesAcrossTest -j4` | 0 | `build-4-proof-green.log` |
| 4b GREEN run | `cd build/tests && ctest -R NoteCurvesAcrossTest --output-on-failure` | 0 | `test-5-proof-green.log` |
| 4b GREEN function | `cd build/tests && ./NoteCurvesAcrossTest` | 0 | `test-6-proof-green-fn.log`: `Totals: 14 passed, 0 failed` |
| family build | `cmake --build build --target MidiProbabilityPersistenceTest SlideNotesTest MpeNoteStorageTest ClipSerialisationTest AutomationTrackTest NotePlaybackTest NoteEditingCommandsTest -j4` | 0 | `build-5-family.log` |
| family run | `cd build/tests && ctest -R '^(NoteCurvesAcrossTest\|MidiProbabilityPersistenceTest\|SlideNotesTest\|MpeNoteStorageTest\|ClipSerialisationTest\|AutomationTrackTest\|NotePlaybackTest\|NoteEditingCommandsTest)$' --output-on-failure` | 0 | `test-7-family.log`: `100% tests passed out of 8` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |
| pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p20-92` | 0 | `submit-1.log`: `RESULT: PASS - submit`; every ASK item is answered in the Self-check below |

Gate table (from `gates-1.log`, `RESULT: PASS`, unpiped `EXIT=0`):

```
feature-check kads-new-p20-92 (base 34b5e30a2, 3 changed files; logs in .../logs/gates)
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

Re-run after this report was committed (`gates-2.log`, 4 changed files): `RESULT: PASS`, unpiped `EXIT=0`, same eight PASS rows.

`gates/complexity.log` says `complexity-gate: lizard is not installed — run: pip install lizard`,
so the CCN ratchet could not measure in this environment: it reported no new item and the row
passed, which is what this gate's output allows, but it is not a positive CCN measurement. The only
new function is the test itself (no branches), and the product change adds an `else` to an existing
`if`, so it adds no decision point.

## Registration

- `src/core/Note.cpp` is inherited from upstream: one line was appended to
  `tests/upstream-modifications.txt` with this change's reason (the file still ends with a newline).
  `git diff --numstat` for it is `1 0`.
- No product file was added, so `tests/fork-sources.txt` is unchanged.
  `tests/src/core/NoteCurvesAcrossTest.cpp` was already registered there (line 2978) and in
  `tests/CMakeLists.txt` (line 1064).
- `gates/fork-sources.log` and `gates/no-upstream-regression.log` both exit 0.

## Self-check

1. **Does the regression test fail with the product change reverted, then pass restored?**
   Yes, measured this session. Reverted: build `EXIT=0` (`build-3-proof-red.log`), run `EXIT=8`
   with `FAIL! : ...restoringACurveFreeElementDropsTheCurve() '!note->hasDetuningInfo()' returned
   FALSE.` at `NoteCurvesAcrossTest.cpp(169)` (`test-4-proof-red.log`). Restored: build `EXIT=0`,
   run `EXIT=0`, `Totals: 14 passed, 0 failed` (`test-5-proof-green.log`,
   `test-6-proof-green-fn.log`).
2. **Is the test deterministic?** Yes: no clock, sleep, thread or race. It injects state with a
   `QDomDocument` element saved by the note itself and calls the product command that creates the
   curve; `initTestCase` initialises the engine and `ControlRegistry::setReady(true)` once, as the
   rest of the file already does.
3. **Is the fix at the cause and complete?** The cause is the missing reset-on-absence in
   `Note::loadSettings` (`src/core/Note.cpp:780-792`); the one `else` restores the contract for the
   only member that broke it. Callers checked: `MidiClip::loadSettings` and the piano-roll paste and
   ghost-note loaders all build a fresh `Note` (`src/tracks/MidiClip.cpp:517-527`,
   `src/gui/editors/PianoRoll.cpp:646-648,4931-4934`) and are unchanged; `Note::saveSettings`
   (`src/core/Note.cpp:657-660`) still writes the curve only when it has points; `Note::clone` and
   the copy paths still share/deep-copy the helper as before (`src/core/Note.cpp:224,260,321-326`);
   `ControlCommandsNoteCurves::putCurve` already used `clearDetuning()` + `createDetuning()`
   (`src/core/ControlCommandsNoteCurves.cpp:135-137`). `DetuningHelper` is the only
   `InlineAutomation` subclass (`include/DetuningHelper.h:34`), so no sibling type has the same
   absence hole.
4. **Any collateral damage?** None: an element with a detuning child takes exactly the old path; an
   element without one now clears a helper that a fresh `Note` never has, so a loaded project is
   unchanged (`shared_ptr::reset()` on an empty pointer is a no-op). The family run above
   (`test-7-family.log`, 8/8 including `ClipSerialisationTest`, `SlideNotesTest`,
   `MpeNoteStorageTest`, `MidiProbabilityPersistenceTest`) is the old-data evidence. No limit or
   check was added.
5. **ALREADY-FIXED / FALSE-POSITIVE code reference:** not applicable - the verdict is FIXED, and
   the pre-fix code (`if (hasChildNodes())` with no `else`) was read in this worktree before the
   edit.

## Other findings

- `Note::loadSettings` still treats *any* child element as detuning information
  (`_this.hasChildNodes()`, documented at `src/core/Note.cpp:579-583`). An element whose only child
  is formatting whitespace would therefore create an empty helper instead of clearing a stale
  curve. That is the codebase's existing definition of "carries detuning info" and is outside this
  finding's scope, so it was left alone; a stricter predicate would change behaviour for elements
  with unrelated children.
- `Note::parameterCurve()` (`src/core/Note.cpp:797-809`) falls through to `return nullptr` for the
  detuning case with no curve; harmless, not touched.
