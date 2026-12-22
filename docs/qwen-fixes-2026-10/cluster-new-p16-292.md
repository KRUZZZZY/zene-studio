FIXED

Cluster new-p16-292 - mouse clicks on a standalone checkable `AutomatableButton` did not go
through the button's check-state logic: `mouseReleaseEvent()` emitted `clicked()` itself
(always with the default `false` argument) instead of routing through
`QPushButton::mouseReleaseEvent()` -> `nextCheckState()`, and the toggle happened eagerly in
`mousePressEvent()`.

Evidence from this session, including one correction to the finding: a plain
press+release mouse click on a standalone checkable button did change the model before the
fix - on the press (`externalModelTogglesOnMouseClick` and `programmaticClickStillToggles`
passed pre-fix, log test-2/test-8). So "the model value remains unchanged" does not hold for
that sub-case. What the pre-fix release handler observably got wrong, and what this fix
changes, is the rest of the standard button contract:

- the press toggled immediately, so a press dragged outside the button still toggled and a
  release outside still fired `clicked()` (RED: model already 1 after press alone,
  test-8 line 110; release-outside counted a click) - no press at all also fired `clicked()`
  (RED: `clickedSpy.count()` 1, test-8 line 136);
- `emit clicked()` carried `false` even when the click had just checked the button, so a
  `clicked(bool)` receiver read the wrong state;
- a grouped (radio-like) button activated on press, not on release (RED: group model 1
  after press alone, test-8 line 183).

Fix (`src/gui/widgets/AutomatableButton.cpp`, `include/AutomatableButton.h`):
- `mousePressEvent` simple-left branch (`AutomatableButton.cpp:115`): a checkable button no
  longer toggles on press; it sets `m_mouseClickPending` (`AutomatableButton.h:76`) and arms
  the base down state with `setDown(true)` (`:134`) - not `QPushButton::mousePressEvent()`,
  which would take click focus and break the constructor's TabFocus intent
  (`AutomatableButton.cpp:46-48`). A non-checkable button still sets its model `true` while
  held (momentary, unchanged).
- `mouseReleaseEvent` (`AutomatableButton.cpp:162`): a pending simple press routes through
  `QPushButton::mouseReleaseEvent()` (`:192`), which calls the existing
  `nextCheckState()` override (`:206`, Space/accessibility path) to toggle the model and
  emits `clicked(checked)` with the new state, only when the release is on the button. A
  release with no pending simple press (copy-modifier drag press, or none) cancels the down
  state and does not click; the `nullptr` release from `contextMenuEvent()` cancels the
  pending click and ends the momentary non-checkable state.
- Siblings checked: `PixmapButton` forwards press/release to this base (its non-checkable
  `m_pressed` visual is untouched; its second release after a double-click no longer emits
  a spurious `clicked()` because no press is pending then), now pinned by the
  `groupedPixmapButtonDoubleClickLeavesOneDoubleClick` case (press/release/double-click/
  press/release leaves exactly one `doubleClicked()` and the group active);
  `LedCheckBox` has no mouse overrides and is checkable via `setLedColor`, now pinned by
  `standaloneLedCheckBoxTogglesOnMouseRelease`; the copy-modifier drag and middle-button
  reset branches of `mousePressEvent` are unchanged; `click()`/`nextCheckState()` keyboard
  and accessibility paths are unchanged and still toggle the model. Both new sibling
  cases fail without the product fix (round-2 RED, test-2-red.log lines 247/277).

Regression test: `tests/src/gui/AutomatableButtonMouseTest.cpp` (registered in
`tests/CMakeLists.txt` beside `ClipMuteRepaintTest`), eight cases: standalone toggles on
release not press with `clicked(bool)` carrying the new state; release-without-press and
release-outside do not click; non-checkable stays momentary; grouped button activates on
release; external model (the mixer mute/solo shape) toggles on mouse click; programmatic
`click()` still toggles; grouped `PixmapButton` (which forwards press/release to this base,
`src/gui/widgets/PixmapButton.cpp:69-93`) driven through press/release/double-click/
press/release leaves exactly one `doubleClicked()` and the group active; standalone
`LedCheckBox` (no mouse overrides, checkable via `setLedColor`, `src/gui/widgets/LedCheckBox.cpp:91`)
toggles on mouse release. Deterministic: `QTest::mousePress`/`mouseRelease`/`mouseClick`/
`mouseDClick` at `rect().center()` and one explicit outside point - no sleeps, timing or races;
the sibling cases assert the model is still unchanged right after the press, which is exactly
what the pre-fix press-side toggle violated.

Commands and EXIT codes (logs in the run's log folder):
- `cmake --build build --target AutomatableButtonMouseTest -j4` (build-5.log) EXIT=0
- RED: `ctest -R AutomatableButtonMouseTest --output-on-failure` from `build/tests`
  (test-2.log) EXIT=8 - 3 cases fail as above.
- 4b proof: `git diff -- src/gui/widgets/AutomatableButton.cpp include/AutomatableButton.h > .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` EXIT=0; rebuild (build-11.log) EXIT=0;
  `ctest -R AutomatableButtonMouseTest --output-on-failure` (test-8.log) EXIT=8
  (5 passed, 3 failed - the same three cases);
  `git apply .../logs/fix.patch` EXIT=0; rebuild `AutomatableButtonMouseTest zene`
  (build-12.log) EXIT=0; same ctest (test-9.log) EXIT=0.
- Related existing tests: `ctest -R 'AutomatableModelTest|AccessibilityHelperTest|AccessibilityWalkTest' --output-on-failure`
  (test-10.log) EXIT=0 (3/3 passed; AccessibilityWalkTest exercises the accessible
  press/click path over these buttons).
- Screenshot (GUI harness): `ZENE_BUTTON_SCREENSHOT_PATH=.../logs/automatable-button-checked.png ./AutomatableButtonMouseTest standaloneCheckableTogglesOnMouseReleaseNotOnPress`
  from `build/tests` (test-7.log) EXIT=0. The captured image (sha256
  f763e05ef11d72b819b4b65197a25b946973cce2cec88f7b6f5ce53c1bad8391) shows the green checked
  "Standalone" button after the mouse release drove it - the test sets the button text and a
  `:checked` style only so the offscreen capture shows the resulting state.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  (gate-1.log/gate-2.log pre-commit; gate-4.log after committing, see below) EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and
  file-length all PASS). Post-commit, `submit_check.py` (submit-2.log) re-ran the gates and
  caught that the committed test file must also be re-derived into `tests/all-sources.txt`;
  the entry list was regenerated from that manifest's own recipe (one added line,
  `tests/src/gui/AutomatableButtonMouseTest.cpp`; `bash tests/all-sources-reproduce.sh`
  EXIT=0, "REPRODUCES", all-sources-verify-1.log) and registered in
  `tests/upstream-modifications.txt` in the follow-up commit.
- Round 2 (r2 logs, this session; product fix 42ee585eb0 untouched, only the test
  file and this report change): the two sibling cases above were added with
  after-press assertions. Build of the extended test EXIT=0 (build-1.log);
  `ctest -R AutomatableButtonMouseTest --output-on-failure` from `build/tests`
  EXIT=0 (test-1.log). 4b: product patch from `git diff HEAD~2 HEAD` on
  `src/gui/widgets/AutomatableButton.cpp include/AutomatableButton.h`
  (fix.patch, DIFF_EXIT=0); `git apply -R` EXIT=0; rebuild EXIT=0 (build-2-red.log);
  ctest EXIT=8 (test-2-red.log: 5 passed, 5 failed - the original three cases at
  test lines 112/138/185 plus the new PixmapButton case at line 247 and the
  LedCheckBox case at line 277); `git apply` EXIT=0; rebuild of
  `AutomatableButtonMouseTest zene` EXIT=0 (build-3-green.log); ctest EXIT=0
  (test-3-green.log). Related suites
  `ctest -R 'AutomatableModelTest|AccessibilityHelperTest|AccessibilityWalkTest' --output-on-failure`
  EXIT=0, 3/3 passed (test-4-related.log). Fresh screenshot from the rebuilt binary
  (test-5-screenshot.log) EXIT=0, sha256
  f763e05ef11d72b819b4b65197a25b946973cce2cec88f7b6f5ce53c1bad8391 - the opened image
  shows the green checked "Standalone" button after the mouse release. Gates re-run
  this session: `feature_check.py` EXIT=0, RESULT: PASS (gate-1.log).
- Round 3 (r2 logs; product fix 42ee585eb0 and the round-2 tests untouched - this
  bullet is the only change): full re-verification of the committed state. Rebuild
  of `AutomatableButtonMouseTest zene` EXIT=0 (build-4-reverify.log); ctest
  EXIT=0 (test-6-reverify.log); related suites
  `AutomatableModelTest|AccessibilityHelperTest|AccessibilityWalkTest` EXIT=0, 3/3
  (test-7-reverify-related.log). 4b re-run against the committed product patch
  (`git diff HEAD~3 HEAD`, fix-r3.patch, DIFF_EXIT=0): `git apply -R` EXIT=0;
  rebuild EXIT=0 (build-5-r3-red.log); ctest EXIT=8 (test-8-r3-red.log, same five
  failures at test lines 112/138/185/247/277); `git apply` EXIT=0; rebuild
  EXIT=0 (build-6-r3-green.log); ctest EXIT=0 (test-9-r3-green.log); tree clean
  afterwards. Gates/submit-check re-run in this round: see gate-3.log /
  submit-2-r3.log.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it: 4b above -
  `git apply -R` of the product patch then ctest EXIT=8 (test-8.log, 3 failing cases at
  test lines 110/136/183), reapply then ctest EXIT=0 (test-9.log).
- Deterministic, no wall-clock/sleeps/races: the test injects `QTest` mouse events at fixed
  widget-relative points (`rect().center()`, and `width()+24` for the outside release) and
  a boolean `QSignalSpy`; the only engine seam is `Engine::init(true)` in `initTestCase`
  because `AutomatableModel`'s ctor reads `Engine::audioEngine()->framesPerPeriod()`
  (`src/core/AutomatableModel.cpp:154`) - without it the test segfaults in model
  construction (observed, test-direct-1.log), unrelated to the button logic.
- Fix at the cause, complete across callers/siblings: the cause was the release handler
  bypassing `nextCheckState()`. The press-side early toggle was removed so press and release
  cannot double-toggle; every other entry into check-state (`click()`/Space/accessibility
  via `nextCheckState()` at `AutomatableButton.cpp:206`, the public `toggle()` slot, group
  activation via `activateButton`) funnels through the same `toggle()`/model write as
  before. `PixmapButton` and `LedCheckBox` are now covered by executed cases, not
  inspection alone (round-2 RED/GREEN above); copy-drag and middle-button press branches
  are untouched. Portability: only long-standing Qt API is used - `setDown(bool)` is public
  in Qt 5.15 (Qt 5.15.18 docs, `down` property access functions) and in the Qt 6.12 header
  (`qabstractbutton.h:63`); no Qt-6-only API. The two new test functions are CCN-clean
  (gates PASS).
- No collateral damage: no saved-data, project-file or model-format change - the same
  `BoolModel` is written by the same `toggle()`/`setValue` path (one journal checkpoint per
  click, as the press-toggle did before), so old projects load exactly as before and undo
  stays one honest step. No limit or check was added. Behaviour outside the finding is
  preserved and pinned by test: non-checkable momentary true-on-press/false-on-release,
  grouped radio activation, external-model buttons, and programmatic `click()`. The only
  timing change is checkable toggling moving from press to release within the same click
  gesture, which is the standard button contract the finding asks for; a click cancelled by
  dragging outside now (correctly) does not toggle. Nothing here runs on the audio thread
  (GUI widget only), and no control command was added.
- ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable - verdict is FIXED. (For the record,
  the finding's plain-click sub-claim was inaccurate pre-fix as noted above; the release
  handler defects were real and are what was fixed.)
