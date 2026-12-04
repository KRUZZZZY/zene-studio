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
2. the document's wrapper `<key>` (last child of the body, the one the writer appends; same lookup as `ControlStructuralSupport.cpp:189`) has different identity attributes than the device's key. All attributes are compared except `name` (a display name only), so bundle + class (VST3), file + id (CLAP), component (AU) are all covered.

Compatibility: a document with no `hosted_file` / no embedded `<key>` (older state files, hand-built ones) is not held to the missing field; non-hosted devices are untouched. The existing hosted_id / hosted_uri checks are unchanged.
Siblings checked: `deviceDocumentIsUsable` (`ControlStructuralSupport.cpp:176-197`) already compares the whole embedded key for undo documents; `ControlChainPresetSupport.cpp:243-245` builds devices from the document's own identity; all other callers (`ControlCommandsDeviceCopy`, `ControlCommandsDeviceTools`, `ControlCommandsWasmEdit`, `ControlDeviceState.cpp:164`, `ControlStructuralSupport.cpp:487`) go through `controlRestoreEffectState`, so they get the check. No header changed, no control command added, nothing on the audio thread.

## Test
`tests/src/core/ControlEffectStateIdentityTest.cpp` (new, registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`; CMake entry noted in `tests/upstream-modifications.txt`). It builds in-test effects with a VST3-shaped and CLAP-shaped key and calls the real `controlEffectStateXml` / `controlRestoreEffectState` (existing on the branch base, so the red run builds and fails on the behaviour assertion). Slots: `restoreRefusesAnotherHostedPlugin` (4 rows), `restoreAcceptsTheSameHostedPlugin`, `restoreAcceptsADocumentWithoutTheNewIdentity`. No skips, no timing.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4983.r1/logs)
- GREEN: `cmake --build build --target zene ControlEffectStateIdentityTest -j4 > build-2-green.log` EXIT=0; `cd build/tests && ctest -R ControlEffectStateIdentityTest --output-on-failure > test-2-green.log` EXIT=0.
- 4b: `git diff -- src/core/ControlDeviceSupport.cpp > fix.patch && git apply -R fix.patch` EXIT=0; build `build-3-red.log` EXIT=0; `ctest -R ControlEffectStateIdentityTest --output-on-failure > test-3-red.log` **EXIT=8**, `Totals: 4 passed, 4 failed` (the four data rows above).
- `git apply fix.patch` EXIT=0; build `build-4-green.log` EXIT=0; ctest `test-4-green.log` EXIT=0 (all passed).
- Family: `cmake --build build --target zene ReversibilityUndoDeviceTest ControlChainPresetTest ScriptDawRemovalUndoTest UndoHistoryPersistenceTest ScriptDawModelRegistrationTest ConsoleStripTest ControlPathRulesTest -j4 > build-5-family.log` EXIT=0; `ctest -R '^(ReversibilityUndoDeviceTest|ControlChainPresetTest|ScriptDawRemovalUndoTest|UndoHistoryPersistenceTest|ScriptDawModelRegistrationTest|ConsoleStripTest|ControlPathRulesTest|ControlEffectStateIdentityTest)$' --output-on-failure > test-5-family.log` EXIT=0, 8/8 passed.

## Not verified
Real VST3/CLAP bundles were not loaded (the test uses keys of the same shape); TSan does not run on this box (no concurrency changed).
