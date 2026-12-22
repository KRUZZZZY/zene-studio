FALSE-POSITIVE

# new-p9-538 — Knob value changes may never be announced

## Verdict evidence

The report claims `valueText()` in `src/gui/AccessibleWidgets.cpp` has no
explicit `Knob` case, so a knob that is not a `FloatModelEditorBase` returns
empty text and `ValueAnnouncer` suppresses value-change events.

That condition cannot occur for any shipped knob:

- `include/Knob.h:46` — `class LMMS_EXPORT Knob : public FloatModelEditorBase`.
  Every `Knob` IS a `FloatModelEditorBase`, so the existing branch already
  covers it.
- `src/gui/AccessibleWidgets.cpp:360` — in `valueText()`
  (lines 357-367): `if (auto* editor = qobject_cast<FloatModelEditorBase*>(widget)) { return editor->accessibleValueText(); }`.
  This returns the knob's formatted accessible text via inheritance; no
  explicit `Knob` case is needed.
- `src/gui/widgets/FloatModelEditorBase.cpp:668-674` —
  `accessibleValueText()` returns `shown.trimmed()` from
  `getDynamicFloatingText(currentValueToText())`; empty only at :670 when
  `model() == nullptr`, where `ValueControl::currentValue()` at
  `AccessibleWidgets.cpp:156` also returns an invalid `QVariant`.
- `src/gui/widgets/FloatModelEditorBase.cpp:656-659` — default
  `currentValueToText()` returns `QString::number(model()->getRoundedValue())`
  (non-empty whenever a `FloatModel` is bound).
- All knob specialisations inherit the covered branch:
  `include/Knob.h:253` `VolumeKnob : public Knob`,
  `include/TempoSyncKnob.h:40` `TempoSyncKnob : public Knob`,
  `plugins/VstBase/VstPlugin.h` `VstPluginKnob : public Knob`
  (verified `VstPluginKnob::currentValueToText()` at
  `plugins/VstBase/VstPlugin.cpp:892`).
- `src/gui/ValueAnnouncementState.h:44-48` — `valueChangeAction` returns
  `NoChange` only when `value == said`; with the
  `FloatModelEditorBase` branch supplying changing text (e.g. "440 Hz" ->
  "1000 Hz"), the announcer at `AccessibleWidgets.cpp:84-93` (`noteChange` on
  Paint while focused) does announce.
- Type constraint: `include/FloatModelEditorBase.h:41` inherits
  `FloatModelView` = `TypedModelView<FloatModel>`
  (`include/AutomatableModelView.h:141`), whose `model()` is
  `castModel<FloatModel>()` (:131-138) — null for any non-`FloatModel`
  `AutomatableModel`. No shipped knob binds a non-`FloatModel` in a way
  that yields numeric-but-empty text (scout's residual gap is unreachable);
  and even then `accessibleValueText()`'s null guard (:670) is what
  protects `VolumeKnob::currentValueToText()` (`src/gui/widgets/Knob.cpp:524`),
  which dereferences `model()` with no null check — an explicit `Knob`
  case formatting the model directly would bypass that guard and the
  virtual `currentValueToText()` overrides.

Direct runtime proof (this session):

- `tests/src/gui/KnobKeyboardTest.cpp:947-968` `aKnobIsADialWithItsValue`
  asserts a plain `Knob`'s accessible face has role `Dial`,
  `face->text(QAccessible::Value) == "440 Hz"` and `currentValue() == 440`.
  Ran it: PASS (see commands below).
- Full `KnobKeyboardTest` family: PASS via ctest.

No product change was made: adding an explicit `Knob` case would be dead
code at best and harmful at worst (bypassing virtual
`currentValueToText()` overrides — VolumeKnob dBFS at `Knob.cpp:524`,
VstPluginKnob plugin display text at `VstPlugin.cpp:892` — and the null
guard). Rounding to step (`getRoundedValue`) legitimately leaving text
unchanged on sub-step changes is the intended dedup in
`ValueAnnouncementState.h:42`, not the bug.

## Commands run (EXIT codes from logs in the run log folder)

- `cmake --build build --target KnobKeyboardTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?`
  → EXIT=0 (built; first ctest in `test-1.log` EXIT=8 "Not Run" only because
  the test binary had not been built yet in this worktree).
- `cd build/tests && QT_QPA_PLATFORM=offscreen ./KnobKeyboardTest aKnobIsADialWithItsValue > .../logs/test-2.log 2>&1; echo EXIT=$?`
  → EXIT=0, `PASS : KnobKeyboardTest::aKnobIsADialWithItsValue()`,
  Totals: 3 passed, 0 failed.
- `cd build/tests && QT_QPA_PLATFORM=offscreen ctest -R KnobKeyboardTest --output-on-failure > .../logs/test-3.log 2>&1; echo EXIT=$?`
  → EXIT=0, `1/1 Test #564: KnobKeyboardTest ... Passed`.
- `python3 .../feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?`
  → EXIT=0, RESULT: PASS (all 8 gates PASS; 0 changed files).

No regression test was added: for a FALSE-POSITIVE verdict the procedure
(step 2) routes to the report with cited evidence; the existing
`aKnobIsADialWithItsValue` test already proves the reported mechanism
does not occur (knob returns formatted "440 Hz" text, not empty text),
and a new test asserting the same would pass with and without any
change — no red is constructible for the reported mechanism.

## Self-check

Answers to the submit-check ASK items (submit_check.py EXIT=0, RESULT: PASS;
log `submit-check-1.log`):

- *Regression test FAILS without / PASSES with the fix (exit codes)?* — Not
  applicable: there is no product change. Verdict is FALSE-POSITIVE
  (claim-only closure, as the check itself passes). Evidence runs:
  `./KnobKeyboardTest aKnobIsADialWithItsValue` EXIT=0 PASS on unmodified
  code (`test-2.log`); `ctest -R KnobKeyboardTest` EXIT=0 (`test-3.log`).
  A red is not constructible for the reported mechanism because the
  condition ("knob is not a FloatModelEditorBase") is impossible
  (`Knob.h:46`).
- *Deterministic (no sleeps/races)?* — The cited existing test is fully
  synchronous: constructs a `Knob`+`FloatModel`, queries the accessible
  face and `valueInterface()` directly, no timers, paints or wall-clock.
  This session's runs used no sleeps.
- *Fix at the cause, siblings consistent?* — No change made. Checked
  siblings: `valueControl()` dispatch (`AccessibleWidgets.cpp:262-274`,
  Knob→Dial before FloatModelEditorBase/Fader→Slider, both install
  `ValueAnnouncer` via `ValueControl` :142-149), Fader's own branch (:361,
  Fader is not a FloatModelEditorBase), ComboBox (:362-365) and lcdText
  fallback (:366, :300-309); virtual `currentValueToText()` overrides
  (`Knob.cpp:524` VolumeKnob, `VstPlugin.cpp:892` VstPluginKnob) reached
  through `accessibleValueText()`. No realtime/undo/command impact: no
  product code touched, `valueText` is GUI-thread only.
- *No collateral damage?* — Zero product lines changed (single docs file
  committed, `feature_check.py` "0 changed files" for product sources,
  EXIT=0). Old projects/saved data unaffected by construction.
- *FALSE-POSITIVE evidence (file:line)?* — `include/Knob.h:46`
  (`Knob : public FloatModelEditorBase`);
  `src/gui/AccessibleWidgets.cpp:360` (`valueText` FloatModelEditorBase
  branch); `src/gui/widgets/FloatModelEditorBase.cpp:668-674`
  (`accessibleValueText`, null-guarded) and :656-659 (default text);
  `tests/src/gui/KnobKeyboardTest.cpp:947-968` (runtime proof, PASS this
  session). Manifest: `logs/proof.json` (code-reference artifacts with
  sha256; commit recorded there).

## Other findings

None.
