FIXED

# Cluster new-p9-447 — a late note release can apply a step after recording stops

Verdict: **FIXED** (REAL on this branch: the defect the finding names is present at
`src/core/StepRecorder.cpp:84` on base `050/m0-train-62` / `8e48d6bd3`, and the fix is in `stop()`).

## What the code did (REAL, with the one correction the finding needed)

- `src/core/StepRecorder.cpp:84-96` was, before this change:

  ```cpp
  void StepRecorder::stop()
  {
  	m_stepRecorderWidget.hide();
  	m_isRecording = false;
  }
  ```

  It hid the ruler and cleared the flag, and left `m_isStepInProgress` (`include/StepRecorder.h:145`)
  and the pending `m_curStepNotes` entries (`include/StepRecorder.h:140`) exactly as they were.
- That pending step is what the piano roll paints as the current step note: `getCurStepNotes()`
  (`src/core/StepRecorder.cpp:200-213`) returns every pending note while `m_isStepInProgress`, and
  `PianoRoll::paintEvent` draws them (`src/gui/editors/PianoRoll.cpp:3944`). After a stop with a held
  note the vector stayed non-empty, so the step note kept being drawn with recording off.
- `noteReleased()` (`src/core/StepRecorder.cpp:121-149`) had no recording check: it found the pending
  note, and with `m_curStepLength > 0` called `applyStep()` (line 141), which writes the note into the
  clip (`applyStep()`, `src/core/StepRecorder.cpp:255-270`, note written at `:261`). Nothing in the recorder refused that after
  `stop()`.

Reachability, stated precisely. From the keyboard the late release does not reach the recorder: both
delivery points are gated on `m_stepRecorder.isRecording()` — `PianoRoll::startRecordNote`
(`src/gui/editors/PianoRoll.cpp:4547`) and `PianoRoll::finishRecordNote` (`src/gui/editors/PianoRoll.cpp:4621`),
and `stop()` clears that flag synchronously. So the finding's "a release is delivered to the recorder"
is only reachable through the recorder's own public API. The un-cancelled step itself is not
conditional: the ghost step note stays painted after every stop with a held note, and the recorder
stays mid-step. `stop()` was the only exit that failed to cancel it — the sibling exit
`setCurrentMidiClip()` (`src/core/StepRecorder.cpp:298-306`) already calls `dismissStep()` (`:302`) on a clip
change, and the destructor (`src/core/StepRecorder.cpp:47-55`) frees what is pending. The fix makes
`stop()` follow the policy the class already uses.

## The fix

`src/core/StepRecorder.cpp:84-96` — `stop()` now cancels the in-progress step and repaints:

```cpp
	m_stepRecorderWidget.hide();
	m_isRecording = false;

	// Stopping abandons the step in progress, exactly as changing the clip does below: its note was
	// never released, so there is no length to apply it with. Left pending, the step would keep being
	// painted as the current step note, and a release arriving after the stop would still apply it to
	// the clip. Cancelling empties m_curStepNotes, so a later noteReleased() finds no step note at all.
	dismissStep();

	m_pianoRoll.update();
```

- `dismissStep()` (`src/core/StepRecorder.cpp:272-280`) is the existing cancel path: it returns at
  once when no step is in progress, otherwise `prepareNewStep()` frees the pending notes, clears
  `m_curStepNotes` and drops `m_isStepInProgress` (`src/core/StepRecorder.cpp:282-296`; clear at `:288`, flag at `:290`).
- `m_isRecording = false` stays before the cancel so `StepRecorderWidget::setEndPosition`'s
  `positionChanged`, which `PianoRoll::updatePositionStepRecording` acts on
  (`src/gui/editors/PianoRoll.cpp:5066-5072`), does not autoscroll the roll on a stop.
- With the step cancelled, `noteReleased()`'s `findCurStepNote()` returns `nullptr`
  (`src/core/StepRecorder.cpp:390`) and `applyStep()` cannot run, so no extra `m_isRecording` check was
  added to `noteReleased()`: it would be dead code in the product (the only caller already gates on
  `isRecording()`), and it would need a matching guard in `notePressed()` to stay coherent, which would
  change `PianoRollBenchmarkTest`'s existing length tests that drive `notePressed()` without `start()`.
- No header change; no control command; nothing added on the audio thread (the recorder is driven from
  the piano roll's key/MIDI slots only — `m_stepRecorder` is constructed and used in
  `src/gui/editors/PianoRoll.cpp` alone).

## Regression tests

`tests/src/gui/PianoRollBenchmarkTest.cpp`, the file that already holds the StepRecorder regressions
(`destructionReleasesPendingStepNotes`, the two step-length tests), gains a small helper and two tests:

| Test | Line | Proves |
|---|---:|---|
| `beginHeldStep()` (helper) | 151 | the state a step is in while its note is held: step length 192, one key down (`notePressed` advances the step and gives it that length) |
| `PianoRollBenchmarkTest::stoppingWithAHeldNoteDiscardsTheStep` | 205 | after `stop()` the step is not recording and `getCurStepNotes()` — the paint source — is empty; changing the step length afterwards does not revive it |
| `PianoRollBenchmarkTest::aReleaseAfterStoppingAddsNoNote` | 223 | a release delivered after `stop()` adds no note to the clip, and a second `stop()` with nothing in progress changes nothing |

Test matrix:

- **normal**: stop while a 192-tick step is held → pending step gone, no clip note (test 1).
- **failure**: the late release itself → `clip->notes()` stays empty (test 2, assertion message
  "the step abandoned by stop() was written to the clip").
- **exhaustion / edge**: a second `stop()` with no step in progress → `dismissStep()`'s early return,
  still no clip note (test 2); `setStepsLength` after the stop → no resurrected step (test 1).
- **reconfiguration**: the step length changed after the stop, and the clear-then-repress path, are the
  two ways back into `m_isStepInProgress`; `start()` re-enters through `prepareNewStep()`
  (`src/core/StepRecorder.cpp:81`), which the existing tests cover.
- **audio thread**: none touched; `stop()` runs on the GUI thread from `PianoRoll::toggleStepRecording`
  (`src/gui/editors/PianoRoll.cpp:4462`) and `PianoRoll::setCurrentMidiClip`
  (`src/gui/editors/PianoRoll.cpp:866`); it allocates nothing (it frees the pending notes the class
  already owned) and takes no lock.
- **platforms**: no new file, no header change, no Qt-6-only API — `dismissStep()`, `update()` and the
  test's `QVERIFY`/`QCOMPARE` are the same calls the file already uses.

## Commands and exit codes (copied from the logs in `…/new-p9-447.r1/logs`)

`CCACHE_TEMPDIR` was not needed: the session's `TMPDIR` is set to the run's own `tmp` directory.

| Stage | Command | Log | Exit |
|---|---|---|---:|
| build, tests added, no fix | `cmake --build build --target zene PianoRollBenchmarkTest -j4` | `build-1.log` | 0 |
| **RED** | `ctest -R '^PianoRollBenchmarkTest$' --output-on-failure` (from `build/tests`) | `test-1.log` | **8** |
| build, fix | `cmake --build build --target zene PianoRollBenchmarkTest -j4` | `build-2.log` | 0 |
| build, fix + matrix assertions | same | `build-3.log` | 0 |
| GREEN | `ctest -R '^PianoRollBenchmarkTest$' --output-on-failure` | `test-2.log` | 0 |
| GREEN, named tests | `ctest -R '^PianoRollBenchmarkTest$' -V` | `test-3.log` | 0 |
| reverse the product fix | `git diff -- src/core/StepRecorder.cpp > …/fix.patch && git apply -R …/fix.patch` | — | 0 (`REVERSE_EXIT=0`) |
| build, fix reversed | `cmake --build build --target zene PianoRollBenchmarkTest -j4` | `build-4.log` | 0 |
| **RED again** | `ctest -R '^PianoRollBenchmarkTest$' --output-on-failure` | `test-4.log` | **8** |
| restore the fix | `git apply …/fix.patch` | — | 0 (`REAPPLY_EXIT=0`) |
| build, fix restored + family | `cmake --build build --target zene PianoRollBenchmarkTest PianoRollRecordTest StepRecorderWidgetTest -j4` | `build-5.log` | 0 |
| GREEN again | `ctest -R '^PianoRollBenchmarkTest$' -V` | `test-5.log` | 0 |
| family | `ctest -R '^(PianoRollBenchmarkTest\|PianoRollRecordTest\|StepRecorderWidgetTest)$' -V` | `test-6.log` | 0 |
| gates | `python3 …/qwen/feature_check.py <worktree>` | `gate-feature-check.log` | 0 |

The failure the RED runs printed, identical before the fix and with the fix reversed:

```
FAIL!  : PianoRollBenchmarkTest::stoppingWithAHeldNoteDiscardsTheStep() 'recorder.getCurStepNotes().empty()' returned FALSE. ()
   Loc: [../../tests/src/gui/PianoRollBenchmarkTest.cpp(215)]
FAIL!  : PianoRollBenchmarkTest::aReleaseAfterStoppingAddsNoNote() 'clip->notes().empty()' returned FALSE. (the step abandoned by stop() was written to the clip)
   Loc: [../../tests/src/gui/PianoRollBenchmarkTest.cpp(238)]
0% tests passed, 1 tests failed out of 1
```

The GREEN runs, verbatim from `test-5.log`:

```
679: PASS   : PianoRollBenchmarkTest::stoppingWithAHeldNoteDiscardsTheStep()
679: PASS   : PianoRollBenchmarkTest::aReleaseAfterStoppingAddsNoNote()
100% tests passed out of 1
```

Family (`test-6.log`): `100% tests passed out of 3`, `Totals: 10 passed, 0 failed, 0 skipped` /
`9 passed` / `4 passed`.

Gates (`gate-feature-check.log`):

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

## Registration

`tests/upstream-modifications.txt` gains one line each for `src/core/StepRecorder.cpp` and
`tests/src/gui/PianoRollBenchmarkTest.cpp`, both naming cluster new-p9-447 and its regressions. No new
file, so `tests/fork-sources.txt` is unchanged.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Fails: `test-1.log`
   (fix never applied) exit **8**, and `test-4.log` (fix reversed with `git apply -R …/fix.patch`) exit
   **8**, both printing the same two `FAIL!` lines quoted above. Passes: `test-2.log`, `test-3.log` and
   `test-5.log` (fix restored) exit **0**, with `PASS` lines for both tests. The build between each pair
   exited 0 (`build-3.log`, `build-4.log`, `build-5.log`), so the runs are not stale.
2. **The test is deterministic.** It uses no timer, no `QTest::qWait`, no sleep and no thread: the seam is
   the recorder's public API (`setStepsLength`, `notePressed`, `stop`, `noteReleased`) plus the piano
   roll's own `m_stepRecorder` and a real `MidiClip`. The recorder's only asynchronous part,
   `m_updateReleasedTimer`, is not involved — both tests assert immediately after the calls, and the
   "released too long" pruning (`removeNotesReleasedForTooLong`) never runs (nothing waits 70 ms).
3. **Fix at the cause, callers and siblings checked.** Callers of `StepRecorder::stop()`:
   `PianoRoll::toggleStepRecording` (`src/gui/editors/PianoRoll.cpp:4466`, the toolbar button and the
   window teardown at `:6030`) and `PianoRoll::setCurrentMidiClip` (`:868`, which cancels anyway on the
   next line through `StepRecorder::setCurrentMidiClip`, so its result is unchanged). Sibling exits of a
   step: `setCurrentMidiClip` → `dismissStep()` (`src/core/StepRecorder.cpp:298-306`, `:302`), the destructor
   (`:47-55`), `prepareNewStep()` at the start of a new step (`:81`), and `noteReleased()`'s zero-length
   `dismissStep()` (`:143-146`). All still cancel; none now sees a step left behind by `stop()`.
   `notePressed()` is unchanged, deliberately (see "The fix").
4. **No collateral damage.** Nothing serialises the recorder (it is not a `SerializingObject`; the
   project file is untouched), no save or load path changed, and no limit or check was added that could
   reject another caller. The only behaviour that changes is the stop path itself: the abandoned step is
   cancelled instead of lingering — which is the reported behaviour. `m_isRecording`, `start()`,
   `notePressed()`, `noteReleased()`, `setStepsLength()` and the paint of a live step are byte-for-byte
   what they were, and the file's pre-existing tests (`destructionReleasesPendingStepNotes`, both length
   tests, the piano/key tests, the frame benchmark) still pass in `test-3.log` / `test-5.log`.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the code at `src/core/StepRecorder.cpp:84` on the
   base commit had no cancel, and the two new tests fail on that code (`test-1.log`, `test-4.log`).

## Other findings

- Same pattern, one path away: when a zero-length step is dismissed by `noteReleased()`
  (`src/core/StepRecorder.cpp:143-146` → `dismissStep()`), nothing schedules a piano roll repaint, so
  the ghost note can stay on screen until the next unrelated repaint. `PianoRoll::applyStep` is covered
  by `MidiClip::dataChanged()`, a dismissal is not. A follow-up could put `m_pianoRoll.update()` in
  `dismissStep()` instead of in `stop()`; it is left out here because that path is outside this finding
  and this fix does not touch it (`stop()` repaints its own cancellation).
- `notePressed()` accepts a press while `!m_isRecording`; unreachable from the product because both
  delivery points gate on `isRecording()` (`src/gui/editors/PianoRoll.cpp:4547`, `:4621`), but it is why
  a later `noteReleased()` would still apply a step if a new delivery path ever forgot the gate. A guard
  in both would need the existing length tests to set the recording flag first; not done here.
