FALSE-POSITIVE

# test-ScriptDawRemovalUndoTest — removal redo does not leave an emptied chain enabled

## Verdict and evidence

The finding alleged (per the scout's reading of Luna's patrol) that the redo of a
recorded effect removal fails to restore the chain's recorded enabled flag, leaving
an emptied chain enabled. That is not a defect in this code:

- `src/core/ControlStructuralSupport.cpp:735` — `const bool wasEnabled = chain->isEnabled();`
  is captured at record time.
- `src/core/ControlStructuralSupport.cpp:757` — the undo restores it:
  `live->setEnabledUnjournalled(wasEnabled);` (needed because `appendEffect`
  switches the chain on at `src/core/EffectChain.cpp:293`).
- `src/core/ControlStructuralSupport.cpp:762-765` — the redo closure is
  `[chainOf, made, index, plugin]() { JournalPause quiet; removeBuiltDevice(chainOf(), *made, index, plugin); }`.
  It deliberately does not restore `wasEnabled`: that value belongs to the undo.
- `src/core/ControlStructuralSupport.cpp:631` (`removeRecordedEffect`) calls
  `chain->removeEffect(effect);` — the same call the forward removal makes via
  `detachEffect` at `src/core/ControlStructuralSupport.cpp:686`.
- `src/core/EffectChain.cpp:339-342` — an emptied chain is switched off inside
  `EffectChain::removeEffect` itself (`if (m_effects.empty()) { m_enabledModel.setValue(false); }`),
  so the redo replays the forward removal's switch-off rather than skipping it.
  Restoring `wasEnabled` in the redo would re-enable the emptied chain, which is
  the wrong state.

Sibling paths checked and consistent (no change made, per the scout's warning not
to "fix" intentional asymmetry):

- `src/core/ScriptDawEdit.cpp:260-270` — script `removeEffect` refuses (returns
  before `detachEffect`) when `journalEffectRemoval` fails.
- `src/core/ControlCommandsPlugin.cpp:383-387` — `plugin.unload` records with
  `journalEffectRemoval` then unconditionally `detachEffect`s; reports
  `reversible=false` when unrecorded. Intentional, unchanged.
- `src/core/ControlCommandsTrackPresets.cpp:137-138` — `plugin.replace` calls
  `journalEffectRemoval(chain, old, slot + 1)` then `chain->removeEffect(old)`;
  shares the one redo closure above.

## Test work

The only gap in HEAD was coverage: `plugin.unload` on an enabled sole-effect chain
had undo coverage but no redo assertion. `aPluginUnloadOfTheLastEffectOfAnEnabledChainRestoresItOnUndo`
(`tests/src/core/ScriptDawRemovalUndoTest.cpp:337`) now also asserts after
`journal->redo()` that the chain is empty and `!chain->isEnabled()`
(`tests/src/core/ScriptDawRemovalUndoTest.cpp:373-375`). No new case, no skip added;
the case runs on the existing bassbooster-backed fixture.

Determinism: fully synchronous (`ScriptEngine::runString` + `journal->undo()/redo()`),
no sleeps, no timing, no races.

### Falsification experiment (proves the assertions pin the contract)

Applying the finding's proposed fix — capturing `wasEnabled` in the redo closure
and calling `live->setEnabledUnjournalled(wasEnabled)` after `removeBuiltDevice`
— breaks three cases (log `test-3.log`, EXIT=8):

```
FAIL!  : ScriptDawRemovalUndoTest::aScriptsRemovedEffectIsUndoneOnceAtTheUndoCap() '!chain->isEnabled()' returned FALSE. ()
FAIL!  : ScriptDawRemovalUndoTest::aScriptsRemovedEffectIsUndoneOnceAtCapOne() '!chain->isEnabled()' returned FALSE. ()
FAIL!  : ScriptDawRemovalUndoTest::aPluginUnloadOfTheLastEffectOfAnEnabledChainRestoresItOnUndo() '!chain->isEnabled()' returned FALSE. ()
Totals: 9 passed, 3 failed, 0 skipped, 0 blacklisted, 747ms
```

Reverting that experiment restores green (EXIT=0, `test-4.log`). The experiment
patch is preserved as `logs/falsification.patch` in the run log folder; it is not
part of the commit.

## Commands run (with EXIT codes)

All build/test output in `/home/kruzzzzy/.config/kads/zene/state/runs/test-ScriptDawRemovalUndoTest.r1/logs`.

1. `cmake --build build --target ScriptDawRemovalUndoTest -j4 > .../build-1.log 2>&1` — EXIT=0 (baseline build)
2. `cd build/tests && ctest -R ScriptDawRemovalUndoTest --output-on-failure > .../test-1.log 2>&1` — EXIT=0 (baseline: Passed)
3. `cmake --build build --target ScriptDawRemovalUndoTest -j4 > .../build-2.log 2>&1` — EXIT=0 (with new redo assertions)
4. `cd build/tests && ctest -R ScriptDawRemovalUndoTest --output-on-failure > .../test-2.log 2>&1` — EXIT=0 (Passed)
5. `cmake --build build --target ScriptDawRemovalUndoTest -j4 > .../build-3.log 2>&1` — EXIT=0 (with falsification redo)
6. `cd build/tests && ctest -R ScriptDawRemovalUndoTest --output-on-failure > .../test-3.log 2>&1` — EXIT=8 (3 FAILs above)
7. `git diff -- src/core/ControlStructuralSupport.cpp > .../falsification.patch && git checkout -- src/core/ControlStructuralSupport.cpp` — EXIT=0
8. `cmake --build build --target ScriptDawRemovalUndoTest -j4 > .../build-4.log 2>&1` — EXIT=0
9. `cd build/tests && ctest -R ScriptDawRemovalUndoTest --output-on-failure > .../test-4.log 2>&1` — EXIT=0 (Passed)
10. `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1` — EXIT=0 (RESULT: PASS, all 8 gates)
11. `cmake --build build --target zene -j4 > .../build-5.log 2>&1` — EXIT=0

## Self-check

- **Each new test FAILS with your product change reverted, then PASSES restored.**
  There is no product change (FALSE-POSITIVE). Equivalent proof run: with the
  finding's proposed redo applied, the suite fails 3 cases (EXIT=8, `test-3.log`);
  with HEAD product code it passes (EXIT=0, `test-2.log`/`test-4.log`). The
  assertions therefore discriminate the correct redo from the proposed one.
- **Every acceptance criterion is proven by a test you ran yourself.**
  Criterion: redo of a recorded removal leaves an emptied chain disabled.
  Proven by `aPluginUnloadOfTheLastEffectOfAnEnabledChainRestoresItOnUndo`
  (plugin.unload redo, EXIT=0), plus pre-existing pins
  `aScriptsRemovedEffectIsUndoneOnceAtTheUndoCap` and
  `aScriptsRemovedEffectIsUndoneOnceAtCapOne` (script redo, EXIT=0).
- **Each edit is ONE undo step; every new/changed command has an honest
  reversibility class.** No product edit, no new command. Test-only change.
- **Nothing added runs on the audio thread / allocates / locks / waits / does I/O /
  emits.** Diff touches only `tests/src/core/ScriptDawRemovalUndoTest.cpp`.
  The falsification experiment's `setEnabledUnjournalled` call ran under the redo's
  existing `JournalPause` (control thread, journal context), not the audio thread,
  and was reverted.
- **Old projects still load; new data round-trips.** No product code, no data
  format change; `zene` rebuild EXIT=0.
- **Completeness through the real path.** Exercised the real paths: Lua
  `chain:removeEffect` (script), `zene.command('plugin.unload', ...)`, undo cap 8
  and cap 1, disabled chain, two-device chain, failed-undo redo
  (`aRedoAfterAFailedUndoRemovesNothing`, `ScriptDawRemovalUndoTest.cpp:463`),
  capture-failure refusal. All pass (EXIT=0).
- **GUI test drives the visible control.** N/A — no GUI file changed; the finding
  is about the control/script undo path, driven through the real Lua and command
  bindings.
- **Qt 5.15 / MSVC / macOS portability.** Test-only change using existing APIs
  (`journal->redo()`, `chain->isEnabled()`); no new Qt-6-only API.
- **If FALSE-POSITIVE: the code (file:line) or contract that shows it.**
  Cited above: redo at `ControlStructuralSupport.cpp:762-765`, undo restore at
  `:757`, emptied-chain switch-off at `EffectChain.cpp:339-342`, append switch-on
  at `EffectChain.cpp:293`.
- **Sibling commands in changed command files.** No command file changed, so no
  sibling-command check applies. The three `journalEffectRemoval` callers
  (script, plugin.unload, plugin.replace) were read and are consistent.
- **Gates.** `feature_check.py` EXIT=0, RESULT: PASS (`gates-1.log`).
- **Registration.** Test already registered (`tests/CMakeLists.txt:1250`,
  bassbooster dependency at `:3561`); no new file, no product file, so no
  `fork-sources.txt`/`upstream-modifications.txt` entry needed.
- **Realtime (TSan unavailable locally).** No product change; no new race surface.
  The undo rebuild already runs instantiate outside the audio change lock
  (`ControlStructuralSupport.cpp:751-760`); untouched.

## Other findings

None.
