FIXED

# new-p17-60: Frequency Shifter reset controls are omitted from settings serialization

## Verdict: REAL

Evidence (this session):

- `plugins/FrequencyShifter/FrequencyShifterControls.h:80-81` - `BoolModel m_resetShifter;` and `BoolModel m_resetLfo;`, both automatable.
- `plugins/FrequencyShifter/FrequencyShifterControls.cpp:53-54` - constructed as `m_resetShifter(false, this, "Reset Shifter")` and `m_resetLfo(false, this, "Reset LFO")`.
- Before the fix, `loadSettings()` ended after `m_phase.loadSettings(e, "phase");` (line 86 in the pre-fix file) and `saveSettings()` ended after `m_phase.saveSettings(doc, e, "phase");` (line 108); neither reset model was saved or loaded.
- `plugins/FrequencyShifter/FrequencyShifterControls.h:52-55` - `controlCount()` returns 20, which counts both resets among the automatable models.
- `plugins/FrequencyShifter/FrequencyShifterControlDialog.cpp:151,154,159,162` - both buttons are attached with `setModel(&c->m_resetShifter)` / `setModel(&c->m_resetLfo)` and tooltips say "(automatable)".
- `plugins/FrequencyShifter/FrequencyShifterEffect.cpp:87-97` - edge-triggered phase resets consume both models (`resetShifterBtn`/`resetLfoBtn`), so their values must survive a reload.
- `src/core/AutomatableModel.cpp:254,260-263` - `saveSettings()` writes the node form with `id` (`ProjectJournal::idToWrite(id())`), `value` and `scale_type` only when the owning controls call it; `loadSettings()` at `:430` restores that id via `changeID(...)`, and at `:459` falls back to `reset()` when no node/attribute exists. Because the resets were never called, a reloaded model kept a fresh journal id (its automation clip no longer resolved to it) and the false init value.

Fix: add the two per-model calls with identical keys in both halves of
`plugins/FrequencyShifter/FrequencyShifterControls.cpp`:

- load: `m_resetShifter.loadSettings(e, "resetShifter"); m_resetLfo.loadSettings(e, "resetLfo");` (lines 87-88)
- save: `m_resetShifter.saveSettings(doc, e, "resetShifter"); m_resetLfo.saveSettings(doc, e, "resetLfo");` (lines 111-112)

Keys follow the existing style (no `m_` prefix; the anomalous `"m_delayLengthLong"` at lines 74/96 was left unchanged). No audio-thread change, no control command added, no header change. Old projects without the keys load through the `reset()` fallback to the ctor's `false` init value, exactly as before.

## Regression test

`PluginPortsMigrationTest::frequencyShifterResetControlsSurviveSaveAndLoad`
(tests/src/plugins/PluginPortsMigrationTest.cpp:7743; slot declared at line 1229).
It loads the real frequencyshifter module the same way the neighbouring
sample-rate slots do, attaches a global automation clip to each reset model
(`AutomationClip::globalAutomationClip(...)->putValue(TimePos(0), 1.0f, false)`),
sets both values true, records `id()`, saves the controls with `saveState()`,
destroys the source effect, then restores into a fresh instance and compares
`id()` against `ProjectJournal::idToSave(savedId)` (the node form writes the id
stripped of `EO_ID_MSB` via `idToWrite`, and `changeID` applies it as written;
automation resolution tries both forms) and `value()` against true. A second
phase restores an empty (old-format) controls element and asserts both models
reset to false. No rendering, sleeps, timers or wall-clock use; the slot
contains no QSKIP/QEXPECT_FAIL.

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-60.r1/logs)

- RED build: `cmake --build build --target PluginPortsMigrationTest -j4 > build-3-red.log 2>&1; echo EXIT=$?` -> EXIT=0 (build-1-red.log EXIT=2 and build-2-red.log EXIT=2 were compile errors in the new test itself - `value<bool>()` on a non-template - fixed before the RED run).
- RED test (no product change): `cd build/tests && ctest -R '^PluginPortsMigrationTest$' --output-on-failure -V > test-1-red.log 2>&1; echo EXIT=$?` -> EXIT=8. New slot FAIL: `frequencyShifterResetControlsSurviveSaveAndLoad() Compared values are not the same`. Totals 105 passed, 5 failed, 2 skipped; the other 4 failures are pre-existing (`malletsVoiceLimitIsEnforcedPerInstrument`, `malletsVoiceLimitSurvivesDeviceChange`, `nonRealtimeLadspaEffectsAreInvalid`, `slice8PluginsAreLiveAndExact`).
- GREEN build: `cmake --build build --target PluginPortsMigrationTest -j4 > build-4-green.log 2>&1; echo EXIT=$?` -> EXIT=0.
- GREEN test (intermediate expectation `idFromSave`): `ctest -R '^PluginPortsMigrationTest$' --output-on-failure -V > test-2-green.log 2>&1; echo EXIT=$?` -> EXIT=8. New slot FAIL: `Actual (controls->m_resetShifter.id()): 15046 Expected (ProjectJournal::idFromSave(savedResetShifterId)): 8403654`. The node-form id is written stripped (`idToSave`) and applied as written by `changeID`; the expectation was corrected to `idToSave`, matching every other automatable model's round trip.
- GREEN test (final): `ctest -R '^PluginPortsMigrationTest$' --output-on-failure -V > test-3-green.log 2>&1; echo EXIT=$?` -> EXIT=8 (whole-suite). New slot PASS. Totals 106 passed, 4 failed, 2 skipped - only the four pre-existing failures remain.
- Step 4b revert: `git diff -- plugins/FrequencyShifter/FrequencyShifterControls.cpp > fix.patch; echo DIFF_EXIT=$?` -> DIFF_EXIT=0; `git apply -R fix.patch; echo REVERSE_EXIT=$?` -> REVERSE_EXIT=0; `cmake --build build --target PluginPortsMigrationTest -j4 > build-6-reverted.log 2>&1; echo EXIT=$?` -> EXIT=0; `ctest -R '^PluginPortsMigrationTest$' --output-on-failure -V > test-4-reverted.log 2>&1; echo EXIT=$?` -> EXIT=8. New slot FAIL again.
- Step 4b reapply: `git apply fix.patch; echo APPLY_EXIT=$?` -> APPLY_EXIT=0; `cmake --build build --target PluginPortsMigrationTest -j4 > build-7-reapplied.log 2>&1; echo EXIT=$?` -> EXIT=0; `ctest -R '^PluginPortsMigrationTest$' --output-on-failure -V > test-5-reapplied.log 2>&1; echo EXIT=$?` -> EXIT=8 (whole-suite). New slot PASS. Totals 106 passed, 4 failed, 2 skipped.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1; echo EXIT=$?` -> EXIT=0. Table: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item), file-length PASS (no new item). RESULT: PASS.
- Round 2 (submit check): `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-60 > submit-check-1.log 2>&1; echo EXIT=$?` -> EXIT=1, FAIL `no-upstream-regression exit 1`: Gate 6 reported `plugins/FrequencyShifter/FrequencyShifterControls.cpp VIOLATION: undeclared change to upstream-inherited code`. The file is upstream-inherited (not fork-authored) and was missing its entry: added `plugins/FrequencyShifter/FrequencyShifterControls.cpp<TAB>cluster new-p17-60: ...` to `tests/upstream-modifications.txt` (same commit; the file still ends with a newline). Re-ran gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-2.log 2>&1; echo EXIT=$?` -> EXIT=0, no-upstream-regression PASS, RESULT: PASS. The entry was added after the product/test code was already committed, so no rebuild or retest was needed (a list-file change only).

## Self-check

- RED/GREEN proven both ways: without the product change the new slot fails (test-1-red.log, test-4-reverted.log); with it the slot passes (test-3-green.log, test-5-reapplied.log). Whole-suite ctest EXIT stays 8 because of four slots that fail identically with and without the fix; they were already failing in the RED run before any product change.
- Deterministic: yes. The test attaches automation at a fixed `TimePos(0)`, saves into a `QDomDocument`, destroys the source, restores into a fresh instance and compares ids/values, then checks an old-format empty element. No sleeps, timers, threads, rendering or wall-clock use.
- Complete at the cause: the persistence path is the hand-written per-model list in `FrequencyShifterControls::loadSettings/saveSettings` (Effect::saveSettings/loadSettings delegate to `controls()->saveState/restoreState`, SerializingObject.cpp:51-77). Both resets were the only automatable members missing from that list (18 of 20 saved; `controlCount()` already returned 20). Both halves added with identical keys, so project saves and ProjectJournal undo snapshots (AutomatableModel.cpp:260, :288) both cover the resets now. The frozen pre-migration copy under tests/reference/ was not touched.
- No collateral damage: old-format elements (no `resetShifter`/`resetLfo` keys) load through `AutomatableModel::loadSettings`'s `reset()` fallback to the ctor's false init value, asserted in the test's second phase. No limit added, no other caller affected, no behaviour outside the bug changed, no control command added (ControlCommandsSnapshot unaffected), and save/load run on the GUI/load thread, not the audio thread - the realtime path in `processImpl` is untouched.
- Registration: `plugins/FrequencyShifter/FrequencyShifterControls.cpp` is upstream-inherited, so it now carries an entry in `tests/upstream-modifications.txt` (path + mandatory reason, same commit, file ends with a newline), added in round 2 after Gate 6 flagged it as an undeclared change (see Commands). No header changed, so no includer rebuild beyond the plugin module was needed; the plugin target `PluginPortsMigrationTest` depends on was rebuilt in every run above.

## Other findings

- None in scope. The pre-existing `m_delayLengthLong` key anomaly (lines 74/96) was left as-is per the brief; renaming it would break the saved format.
- The four pre-existing PluginPortsMigrationTest failures listed above are unrelated to this change (they fail identically with and without the fix) and were not touched.
