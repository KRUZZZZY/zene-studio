FIXED

# Cluster 4983 - effect state restore accepted state from a different hosted plugin

## Verdict: REAL
- Save: `controlEffectStateXml` writes `hosted_file`, `hosted_id` (the `plugin` key attribute) and `hosted_uri` (the `uri` attribute), and appends the wrapper's `<key>` as the last child of the body (`src/core/ControlDeviceSupport.cpp:488-511`).
- Restore (before the fix): only `plugin` name, `hosted_id` (when non-empty) and `hosted_uri` were compared (`:540-559`). `hosted_file` was never read.
- VST3 keys are `file`+`class` (`src/core/ControlDeviceVst3.cpp:101-102,172-174`), CLAP keys `file`+`id` (`src/core/ControlDeviceClap.cpp:107-108,181-182`): neither sets `plugin` or `uri`, so both compared empty-vs-empty and passed.
- Evidence it is real: the regression test below failed 4/4 data rows with the product change reversed (`test-3-red.log`): VST3 class A onto class B (same bundle), VST3 same class in another bundle, CLAP id A onto id B (same file), CLAP same id in another file were all accepted.

## Fix
`src/core/ControlDeviceSupport.cpp`: new helper `hostedIdentityMismatch` (CCN small) called in `controlRestoreEffectState` after the body is located and before `restoreState`. For a hosted device (key has attributes) it refuses (`ControlErrorKind::Refused`) when
1. the document has `hosted_file` and it differs from the device's `file`, or
2. the document's wrapper `<key>` (last child of the body, the one the writer appends; same lookup as `ControlStructuralSupport.cpp:189`) has different identity attributes than the device's key. Attributes are compared except display metadata `name` and VST2 `maker`, so bundle + class (VST3), file + id (CLAP), component (AU) are all covered.

Compatibility: a document with no `hosted_file` / no embedded `<key>` (older state files, hand-built ones) is not held to the missing field; non-hosted devices are untouched. The existing hosted_id / hosted_uri checks are unchanged.
Siblings checked: `deviceDocumentIsUsable` (`ControlStructuralSupport.cpp:176-197`) already compares the whole embedded key for undo documents; `ControlChainPresetSupport.cpp:243-245` builds devices from the document's own identity; all other callers (`ControlCommandsDeviceCopy`, `ControlCommandsDeviceTools`, `ControlCommandsWasmEdit`, `ControlDeviceState.cpp:164`, `ControlStructuralSupport.cpp:487`) go through `controlRestoreEffectState`, so they get the check. No header changed, no control command added, nothing on the audio thread.

## Test
`tests/src/core/ControlEffectStateIdentityTest.cpp` (new, registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`; CMake entry noted in `tests/upstream-modifications.txt`). It builds in-test effects with a VST3-shaped and CLAP-shaped key and calls the real `controlEffectStateXml` / `controlRestoreEffectState` (existing on the branch base, so the red run builds and fails on the behaviour assertion). Slots: `restoreRefusesAnotherHostedPlugin` (4 rows), `restoreAcceptsTheSameHostedPlugin`, `restoreAcceptsADocumentWithoutTheNewIdentity`. No skips, no timing.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4983.r1/logs)
Final product diff = commits d001faab8a + 4b608820a3 (the second extracts the existing hosted_id check into `hostedIdMismatch` so `controlRestoreEffectState` stays at CCN 10; the first gate run flagged CCN 11). 4b was re-run on the final diff.
- First GREEN: `cmake --build build --target zene ControlEffectStateIdentityTest -j4 > build-2-green.log` EXIT=0; `cd build/tests && ctest -R ControlEffectStateIdentityTest --output-on-failure > test-2-green.log` EXIT=0.
- 4b on the final diff: `git diff 8e48d6bd35 HEAD -- src/core/ControlDeviceSupport.cpp > fix.patch && git apply -R fix.patch` EXIT=0; build `build-6-red.log` EXIT=0; `ctest -R ControlEffectStateIdentityTest --output-on-failure > test-6-red.log` **EXIT=8**, `Totals: 4 passed, 4 failed` (the four data rows above fail on `!result.ok`).
- `git apply fix.patch` EXIT=0 (git status clean afterwards); `cmake --build build --target zene ControlEffectStateIdentityTest ReversibilityUndoDeviceTest ControlChainPresetTest ScriptDawRemovalUndoTest UndoHistoryPersistenceTest ScriptDawModelRegistrationTest ConsoleStripTest ControlPathRulesTest -j4 > build-7-green.log` EXIT=0; `ctest -R '^(ReversibilityUndoDeviceTest|ControlChainPresetTest|ScriptDawRemovalUndoTest|UndoHistoryPersistenceTest|ScriptDawModelRegistrationTest|ConsoleStripTest|ControlPathRulesTest|ControlEffectStateIdentityTest)$' --output-on-failure > test-7-green.log` EXIT=0, 8/8 passed.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-3.log` EXIT=0, all eight rows PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length). Earlier gates-1/gates-2 FAILs (list order; CCN 11) were fixed.

## Not verified
Real VST3/CLAP bundles were not loaded (the test uses keys of the same shape); TSan does not run on this box (no concurrency changed).

## Delegation
DeepSeek ran the first red build+test (its logs went to a sandbox path I cannot see, so I re-ran red myself for the logged evidence). Haiku was unavailable (plan limit). All final builds/tests were run by me.

## Round 2: VST2 vendor metadata (reviewer regression)
Round 1 compared every key attribute except `name`, so a VST2 key whose `maker` differed (`ControlDeviceVst2.cpp:136` writes `maker` = `pluginvendors::vendorOf(...)`, display metadata that can change between builds) refused state for the same file and plugin ID. Commit 014b0ad7d7 drops `maker` as well as `name` in `identityOf` (`src/core/ControlDeviceSupport.cpp:516-523`); identity stays file + uniqueid + binary for VST2, file + class for VST3, file + id for CLAP. The original mismatch checks (hosted_file, hosted_id, hosted_uri, embedded key) are unchanged. Test: `restoreAcceptsChangedVst2Maker` (same file/uniqueid, different maker, must restore).
Commands (round-2 logs in /home/kruzzzzy/.config/kads/zene/state/runs/4983.r2/logs, from `run-proof.sh`, output `proof-run.log`):
- GREEN HEAD: build `build-1-green.log` EXIT=0; `ctest -R ControlEffectStateIdentityTest --output-on-failure > test-1-green.log` EXIT=0.
- RED (maker change only reverted: `git diff 014b0ad7d7~1 014b0ad7d7 -- src/core/ControlDeviceSupport.cpp > fix-maker.patch; git apply -R`): build EXIT=0; ctest `test-2-red-maker.log` **EXIT=8**, `Totals: 8 passed, 1 failed`, failing `restoreAcceptsChangedVst2Maker`.
- RED (whole product diff reverted: `git diff 8e48d6bd35 HEAD -- src/core/ControlDeviceSupport.cpp > fix.patch; git apply -R`): build EXIT=0; ctest `test-3-red-full.log` **EXIT=8**, `Totals: 5 passed, 4 failed` (the four restoreRefusesAnotherHostedPlugin rows). Both patches reapplied (EXIT=0), `git status` clean.
- Family rebuilt (`build-4-green.log` EXIT=0) and `ctest -R '^(ReversibilityUndoDeviceTest|ControlChainPresetTest|ScriptDawRemovalUndoTest|UndoHistoryPersistenceTest|ScriptDawModelRegistrationTest|ConsoleStripTest|ControlPathRulesTest|ControlEffectStateIdentityTest)$'` `test-4-family.log` EXIT=0, 8/8.
- Gates: `feature_check.py <worktree> > gates-1.log` EXIT=0, all eight PASS.
- The stray `Testing/` directory the reviewer mentioned does not exist in this worktree (`git status` clean).
Not verified: real VST3/CLAP/VST2 bundles were not loaded (keys of the same shape are used).

## Other findings
None.

Delegation: Haiku ran the red/green/family script (`run-proof.sh`) and reported the exit codes; I re-read the failing test names from the logs and the tree state myself.

## Self-check
- Red/green: with the product diff reversed `ctest -R ControlEffectStateIdentityTest` EXIT=8 (4 failed, `test-6-red.log`); with it applied EXIT=0 (`test-7-green.log`, 8/8 in the family).
- Deterministic: the test builds its effects in memory with fixed key strings and calls the save/restore functions synchronously; no timers, sleeps, threads, files or plugin loading.
- Complete: the one restore function (`controlRestoreEffectState`) is the single path for plugin.state_load, device copy, tools, wasm edit and undo replay; all callers listed under Fix go through it. The undo-document pre-check (`deviceDocumentIsUsable`) already compares the whole key. Bundle and class (VST3), file and id (CLAP) are covered through `hosted_file` and the embedded key; AU/LADSPA/LV2 keys are covered by the same embedded-key comparison.
- No collateral damage (incl. VST2 `maker` changes, `restoreAcceptsChangedVst2Maker`): documents without `hosted_file` or without an embedded `<key>` are not held to the missing field (test `restoreAcceptsADocumentWithoutTheNewIdentity`); the same plugin still restores (`restoreAcceptsTheSameHostedPlugin`); `name` is excluded from the comparison so a renamed display name does not block a restore; non-hosted devices are unchanged; the family tests (undo, chain preset, script, console, path rules) pass. No size limit added.
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.
