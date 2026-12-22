FALSE-POSITIVE

# new-p15-67: Canceling a typed chance edit loses the loaded precision

## Verdict evidence

The finding claims: type a new value in the Chance spin box, press Escape, and the
spin box restores its displayed value (0.12 for a loaded 0.1234); the latched `edited`
flag (`src/gui/FollowActionEditor.cpp:115`) then makes `valueOf()` (`:124`) return the
rounded 0.12 on OK, losing the loaded precision.

That mechanism does not exist in Qt (verified this session, Qt 6.12 offscreen, and by
the Qt 5.15/6.12 documentation):

- `QAbstractSpinBox::keyPressEvent` handles Enter/Return, Up, Down, PageUp, PageDown
  only - no Escape handling (Qt docs, qabstractspinbox.html `keyPressEvent`, 6.12 and
  5.15.18). `QLineEdit::keyPressEvent` likewise does not consume Escape.
- Standalone probes (logs/probe2.log, probe3.log, probe4.log, probe5.log,
  probe6.log in the run log folder): typing into a `QDoubleSpinBox` commits the value
  live (`valueChanged` on each keystroke; probe5.log: "typed2: text=0.7 value=0.700000");
  Escape is accepted by nobody (probe4.log: raw Escape to line edit and to box both
  `accepted=0`, text/value unchanged). In a `QDialog` the unhandled Escape reaches
  `QDialog::keyPressEvent` and rejects the dialog (probe5.log: "after Escape: ...
  dialog=0 result=0"; probe3.log: dialogVisible 1 -> 0). Nothing is written, so OK can
  never write a "canceled" 0.12 after Escape.
- Focus-out also commits the typed text (probe5.log: "after focus-out: text=0.50
  value=0.500000"), i.e. there is no pending uncommitted text for a cancel to revert.
- Line-edit undo (Ctrl+Z) clears the text but leaves the committed value in place
  (probe6.log: "after Ctrl+Z: text= value=0.500000"), and Qt does not emit
  `textEdited` for undo, so the latch is not set by that path either; `valueOf()` then
  falls through to `box->value()`, which is the live typed value.

So the code the scout cited is real (one-way `edited` latch at
`src/gui/FollowActionEditor.cpp:115`, loaded/shown stashing at `:107-108`,
short-circuit at `:124-125`, FocusIn-only `eventFilter` at `:225-233`, Jump sibling
latch at `:210-213`) but unreachable via the reported gesture: Escape never reverts
the box, it closes the dialog. The intended contract pinned by the existing tests
holds: untouched boxes return the loaded value exactly
(`aPassiveFocusLossKeepsTheLoadedChance`, `tests/src/gui/FollowActionEditorTest.cpp`),
typed values are written as typed (`anExplicitChanceEditIsWritten`).

## Tests added (contract-pinning, no product change)

- `anEscapeInAChanceBoxRejectsTheDialog`
  (`tests/src/gui/FollowActionEditorTest.cpp`): loads chance 0.1234, types 0.5
  (asserts the live value is 0.5, i.e. nothing pending to cancel), presses Escape,
  asserts the dialog is rejected (`!isVisible()`, `result() == QDialog::Rejected`).
- `aTypedChanceValueIsALiveEdit`: typing 0.5 makes `chain()` chance 0.5 immediately -
  never the loaded value's rounded display 0.12.

RED/GREEN note for a FALSE-POSITIVE: the scout's proposed regression test (Escape
keeps dialog visible, chain chance stays 0.1234) was written first and ran against
unmodified product code; it failed exactly as the reporter described would not happen
- `editor.isVisible()` was FALSE (logs/test-1-red.log, EXIT=8, 4 failed). That
failure is the disproof of the premise, not a product defect. The replacement tests
above pass on the unmodified product; there is no product diff to revert/reapply
(4b is vacuous for this verdict - no product file changed).

## Commands and EXIT codes

- `cmake --build build --target FollowActionEditorTest -j4`
  > logs/build-1.log ... build-7.log; EXIT=0 (each)
- RED (scout-proposed test, unmodified product):
  `ctest -R FollowActionEditorTest --output-on-failure` (from build/tests)
  > logs/test-1-red.log; EXIT=8. Failures:
  `aCanceledChanceEditKeepsTheLoadedChance() 'editor.isVisible()' returned FALSE`,
  same for Bars and Jump; Jump stepped case: `Actual (jump->value()): 3, Expected: 511`.
- Probes: probe2/probe3/probe4/probe5/probe6 compiled with
  `g++ -fPIC -std=c++20 ... $(pkg-config --cflags --libs Qt6Test Qt6Widgets)`,
  EXIT=0; run with `QT_QPA_PLATFORM=offscreen`, logs/probeN.log, EXIT=0.
- GREEN (contract tests, unmodified product):
  `ctest -R FollowActionEditorTest --output-on-failure` (from build/tests)
  > logs/test-final.log; EXIT=0 (10 passed incl. the 2 new tests; ctest target 575).
- `cmake --build build --target zene -j4` > logs/build-zene.log; EXIT=0.
- `python3 .../feature_check.py <worktree>` > logs/feature-check.log; EXIT=0,
  RESULT: PASS (all 8 gates PASS, complexity/file-length "no new item in your files").
- Screenshot drive: `ZENE_FOLLOW_SHOT=.../logs/follow-escape.png QT_QPA_PLATFORM=offscreen ./FollowActionEditorTest anEscapeInAChanceBoxRejectsTheDialog`
  (from build/tests) > logs/test-shot4.log; EXIT=0. The widget itself was driven:
  Chance focused, cleared, "0.5" typed; the capture (logs/follow-escape.png, sha256
  0deb937f2272e8d11a0d495ef031f789e7f95a8de3ea72a415af36b93ffa8cfb) shows the Follow
  Actions dialog with 0.5 in the Chance box, taken before Escape rejects it. Capture
  mechanism: `QWidget::grab()` (see Other findings - `window.screenshot` crashes this
  dialog offscreen).

## Self-check

- REAL/ALREADY-FIXED/FALSE-POSITIVE decided with evidence above: FALSE-POSITIVE.
  Code unchanged; the mechanism (spin-box Escape-revert) does not exist in Qt 5.15
  or 6.12 (docs + runtime probes).
- Deterministic regression/contract test: yes - `anEscapeInAChanceBoxRejectsTheDialog`
  and `aTypedChanceValueIsALiveEdit`, synchronous QTest key delivery, no sleeps,
  no wall-clock. The originally proposed test failed on unmodified code (EXIT=8),
  proving the reported path is unreachable; the replacement tests pass (EXIT=0).
- Fix at the cause / siblings: no product change needed. Chance (`:192`), Bars
  (`:196`, same `numberBox` helper) and Jump (`:210-214`) all share the same
  live-commit semantics; none has an Escape-revert path.
- No collateral damage: zero product-code change; saved data and load behaviour
  untouched. Existing pinned tests (`anExplicitChanceEditIsWritten`,
  `aPassiveFocusLossKeepsTheLoadedChance`, Jump cases) all still pass.
- Realtime/undo/commands: not applicable - no product change, no new control
  commands, no audio-thread code touched. Local TSan does not run on this box;
  no concurrency involved (GUI-thread only).
- Registration/gates: test file already registered (tests/CMakeLists.txt:1603,
  offscreen property at :4757); feature_check.py RESULT: PASS, EXIT=0.

## Other findings

- Pre-existing crash (not this bug, not fixed here): `FollowActionEditor::eventFilter`
  (`src/gui/FollowActionEditor.cpp:225-233`) calls `m_rows->setCurrentCell(row, Type)`
  on every FocusIn of a cell widget. Activating the dialog or pumping queued focus
  events re-enters it (setCurrentCell -> focus change -> FocusIn -> setCurrentCell ...)
  and overflows the stack offscreen: logs/test-shot.log, test-shot2.log, test-shot3.log,
  EXIT=139 (SIGSEGV). Reached only via `activateWindow()`/`processEvents()` pumping
  (the normal `show()` + typing path in the existing tests does not pump and passes);
  worth a separate fix (guard re-entry or only setCurrentCell when the row differs).
