FIXED

# gui-1129-session-a-project-new-open-save-b17: untouched new project gets a false unsaved prompt

## Verdict: REAL

`MainWindow::mayChangeProject` prompts only on `Song::isModified()` (`src/gui/MainWindow.cpp:791`).
`Song::createNewProject` / `loadProject` clear that flag (`src/core/Song.cpp:1988`, `:2413`), but a
deferred GUI step sets it again afterwards.

## Cause (traced, not guessed)

I added a temporary `backtrace()` print in `Song::setModified()` (removed again; `git diff` shows no
`Song.cpp` change) and ran the real `zene` through `project.new`. The late `setModified` calls came
from `QCoreApplication::sendPostedEvents` -> `SampleTrackView::SampleTrackView` ->
`SampleTrackWindow::SampleTrackWindow` -> `SampleTrackWindow::modelChanged()` ->
`QLineEdit::setText` -> `QLineEdit::textChanged` -> `SampleTrackWindow::textChanged`
(`src/gui/SampleTrackWindow.cpp:219-223`), which calls `track->setName()` and
`Song::setModified()`. The view is built from a posted event, after the project loader has already
cleared the flag, so `m_loadingProject` is false and the call goes through.

`textChanged` fires for programmatic `setText` as well as for typing. `textEdited` fires only for
user edits.

## Fix

Connect the track-name line edit to `textEdited` instead of `textChanged`:
- `src/gui/SampleTrackWindow.cpp:73`
- `src/gui/instrument/InstrumentTrackWindow.cpp:107` (sibling with the identical pattern and slot,
  `InstrumentTrackWindow::textChanged`, `:514`)

Typing a new name still renames the track and marks the project modified. The model-to-widget
direction (`modelChanged`, `updateName`) no longer writes back into the model. No audio-thread code,
no control command, no file format change.

Other `Song::setModified` callers seen in the traces were genuine edits (`track.add`) or Engine start-up
before the first `createNewProject`. I did not audit every other widget for the same pattern.

## Regression test

`tests/control-new-project-clean.py`, registered as ctest `ControlNewProjectClean`
(`tests/CMakeLists.txt`, after `ControlDevices`). It starts the real windowed `zene` (offscreen), runs
`project.new` twice with no edit, and reads `project.get_state.modified`. It also checks that
`track.add` still sets modified, then captures `window.screenshot`. No timing or sleeps.
The headless `Song` unit-test route could not reproduce it: the dirtying signal needs the GUI widget.

## Commands and EXIT codes (logs in the run's logs folder)

- Original binary, driver run directly (before any edit): `gui-1.log`, `EXIT=1`
  (`first project.new ... modified=True`, `second project.new ... modified=True`).
- Diagnosis builds: `build-2.log`, `build-3.log` EXIT=0 (temporary instrumentation, since removed).
- GREEN, fix applied: `cmake --build build --target zene -j4 > build-4.log` EXIT=0;
  `cd build/tests && ctest -R ControlNewProjectClean --output-on-failure > test-4.log` EXIT=0
  (`1/1 Test #942: ControlNewProjectClean Passed`).
- 4b RED, product change reversed: `git diff -- src/gui/SampleTrackWindow.cpp src/gui/instrument/InstrumentTrackWindow.cpp > fix.patch && git apply -R fix.patch` EXIT=0;
  `cmake --build build --target zene -j4 > build-5.log` EXIT=0;
  `ctest -R ControlNewProjectClean --output-on-failure > test-5.log` **EXIT=8** (Failed:
  `first project.new: ... (modified=True)`, `second project.new: ... (modified=True)`).
- 4b GREEN, `git apply fix.patch` EXIT=0, rebuild of `zene` (run by the DeepSeek delegate; its log was
  written outside the log folder because that folder is read-only for it and was not kept, so there is no
  `build-6.log`); then my own `ctest -R ControlNewProjectClean --output-on-failure > test-6.log` EXIT=0
  (`Passed`, `100% tests passed out of 1`). Driver run directly after that: `gui-green.log` EXIT=0
  (`PASS: new-project clean-flag driver (every check held)`).
- Related existing tests: `ctest -R 'ControlDevices|ControlShell|ControlNoteEditor|ControlProject'`
  (`test-4b.log`, EXIT=8): `ControlShell` and `ControlProjectEvents` Passed; `ControlDevices` and
  `ControlNoteEditor` Failed with an empty instrument/effect list (the engine log reports the
  `tripleoscillator` module is not found on this box); three `ControlProject*Test` executables were
  not built (`Not Run`). With the fix reversed, `ctest -R 'ControlDevices|ControlNoteEditor'`
  (`test-5b.log`, EXIT=8) fails the same way, so those two failures are not caused by this change.
  I did not build those three unit tests.
- Gates: `python3 .../feature_check.py <worktree> > gates-1.log` EXIT=0, `RESULT: PASS`
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length all PASS).
- Screenshot: `logs/shots/new-project-clean.png`, sha256
  `5ff7398aea0ab40cc06afc0b7a3504d2548767d53676d0656a173213691c5a10`
  (Arranger after `project.new`, driver `tests/control-new-project-clean.py`).

## Registration

`tests/upstream-modifications.txt` gains entries for the two inherited GUI files. The new `.py` driver
is a test script; `fork-sources`/`all-sources` gates pass.

## Self-check

- Verdict ALREADY-FIXED/FALSE-POSITIVE? Neither; the verdict is FIXED. Not-real verdict needed? No: reproduced on the unmodified binary and traced to a call stack.
- Test fails without the fix, passes with it: yes (test-5.log EXIT=8, test-4.log / test-6.log EXIT=0).
- Test uses only code on the base: yes, it drives existing control commands on the built `zene`.
- Deterministic: the driver has no sleeps or timing; it reads `project.get_state` after the control socket
  round trip (the posted events run before the reply), the same ordering the user sees. Seam: the control socket.
- Collateral: no file format or load path touched; renaming a track by typing still renames it and sets
  modified (the driver's `track.add` check covers the flag; the typing path is unchanged except for the signal name
  and was not driven by a test, so that is unverified by test). Nothing was added that limits other callers.
- No new skips (`QSKIP`/xfail): none.
- Audio thread / undo / commands: untouched; no control command added.
- Siblings: instrument and sample track name edits both changed; the Inspector name field
  (`src/gui/shell/InspectorPanel.cpp:327`) was not part of the trace and was not changed.
- `src/core/Song*` untouched, so no state-sequence required.

## Other findings

- `ControlDevices` and `ControlNoteEditor` fail on this box because no instrument/effect module
  loads (`tripleoscillator` missing). Pre-existing, not touched.

Delegation: Haiku built `zene` and ran the probe and the GREEN/RED ctest runs (one attempt failed
because the build tree needed regenerating; I verified the logs). DeepSeek rebuilt after the fix was
re-applied; I re-ran the test myself to confirm.
