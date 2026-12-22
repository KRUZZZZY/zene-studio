FIXED

Cluster 2726 - detailed chain preset results omit the documented file hash.

## Verdict evidence (REAL, seen this session)
- `include/ControlChainPresetSupport.h:190-192` promises `(plus the file size and hash when detailed)` for `controlChainPresetJson`.
- `src/core/ControlChainPresetSupport.cpp:554-573` (pre-fix): the `if (detailed)` branch inserted only `bytes` from `QFileInfo info(preset.path)`; no file read or `sha256` insert anywhere in the function. The `state_sha256` at `:550` is per-device state, a different hash.
- `src/core/ControlCommandsChain.cpp:240` (named `chain.list`, detailed=true) and `:277` (`chain.get_state`, detailed=true) both reach the detailed branch, so both omitted the file hash. `chain.save` at `:346-347` masked the bug on its own path by inserting `sha256` from its in-memory `bytes`.
- Parallel sibling `src/core/ControlExportPresetSupport.cpp:348-360` already does the documented thing: under `if (detailed)` it inserts both `bytes` and `sha256` via `controlSha256OfBytes(document.readAll())`, conditional on the file opening.

## Fix
- `src/core/ControlChainPresetSupport.cpp`: added `#include <QFile>` and, inside `if (detailed)` right after the `bytes` insert, open `preset.path` read-only and insert `sha256` = `controlSha256OfBytes(document.readAll())` only when the file opens (mirrors the export sibling; a missing/in-memory path omits the key rather than reporting an empty hash). Key name `sha256` matches `chain.save` and the export precedent.
- `src/core/ControlCommandsChain.cpp`: declared `sha256` in `chain.get_state`'s `resultSchema` beside `bytes` so the published schema matches the new key (`chain.save`'s schema already declared it). `chain.save`'s own insert now writes the identical value again (harmless, left in place). The unnamed `chain.list` passes `detailed=false` and stays hash-free/cheap.
- No header change (contract already correct), no new control commands, nothing on the audio thread, no undo/project-file impact: an additive JSON key only under `detailed=true`.

## Regression test
`tests/src/core/ControlChainPresetTest.cpp` - new slot `aDetailedChainPresetListingCarriesTheFileHash`: writes a valid preset with the existing `writePresetFile` helper, reads the `.zcp` bytes, runs `chain.get_state` (detailed) and a named `chain.list` (detailed), asserts `bytes == fileBytes.size()` and `sha256 == controlSha256OfBytes(fileBytes)`; asserts the unnamed listing carries neither `sha256` nor `bytes`; asserts a detailed result for a nonexistent path omits `sha256`. Deterministic: no timing, sleeps or races.

## Commands and EXIT codes
- RED build: `cmake --build build --target ControlChainPresetTest -j4` -> logs/build-1.log, EXIT=0
- RED run (from build/tests): `ctest -R '^ControlChainPresetTest$' --output-on-failure` -> logs/test-red-2.log, EXIT=8. Failure includes `aDetailedChainPresetListingCarriesTheFileHash() 'hash == expectedHash' returned FALSE. (chain.get_state sha256 was "", expected "e81c3672...")`.
- GREEN build: `cmake --build build --target ControlChainPresetTest -j4` -> logs/build-2.log, EXIT=0
- GREEN run: `ctest -R '^ControlChainPresetTest$' --output-on-failure` -> logs/test-green-1.log, EXIT=8 (exit from one pre-existing unrelated failure, see below); the new slot PASSes.
- Revert proof: `git diff -- src/core/ControlChainPresetSupport.cpp src/core/ControlCommandsChain.cpp > logs/fix.patch` (EXIT=0), `git apply -R logs/fix.patch` (EXIT=0), rebuild `cmake --build build --target ControlChainPresetTest -j4` -> logs/build-revert.log, EXIT=0, rerun `ctest -R '^ControlChainPresetTest$'` -> logs/test-reverted.log, EXIT=8 with the new slot FAILing again (`sha256 was ""`). Then `git apply logs/fix.patch` (EXIT=0), rebuild `cmake --build build --target ControlChainPresetTest zene -j4` -> logs/build-3.log, EXIT=0, rerun -> logs/test-green-2.log, EXIT=8 with the new slot PASSing.
- Socket suite: `ctest -R '^ControlChainPresets$' --output-on-failure` -> logs/test-socket.log, EXIT=8. Fails at setup: `FAIL: this build loaded only 0 effect(s), the proof needs 2` - `plugin.list` reports `loadable_count:0` on this host, so the proof never reaches any chain command. Unrelated to this change (same host limitation as below).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> logs/feature-check-1.log, EXIT=0, RESULT: PASS (all 9 gates PASS, complexity and file-length "no new item in your files").

## Pre-existing unrelated failure (present before and after this fix)
`ControlChainPresetTest::anOverwriteAdvertisesAReplayableInverseThatRestoresThePreviousBytes` FAILs with `'!source.isEmpty()' returned FALSE. (could not create an instrument track)` in the RED, GREEN and reverted runs alike. It needs a loadable built-in instrument/effect, which this host does not expose (the sibling tests skip on this measurement; this slot asserts instead). It began before this change and is unchanged by it. Reported here, not fixed: it is outside this cluster's scope.

## Self-check
- Decision with evidence: REAL, cited above from `include/ControlChainPresetSupport.h:190-192`, `src/core/ControlChainPresetSupport.cpp:554-573` (pre-fix), `src/core/ControlCommandsChain.cpp:240,277,346-347`, and the correct sibling `src/core/ControlExportPresetSupport.cpp:348-360`.
- Deterministic regression test fails without the fix and passes with it: proven by the revert/re-apply cycle above (test-reverted.log EXIT=8 with the slot failing; test-green-2.log with the slot passing). No wall-clock timing, sleeps or races.
- Fix at the cause and complete: fixed in `controlChainPresetJson` itself, so every detailed caller (`chain.get_state`, named `chain.list`, `chain.save`) is consistent; `chain.get_state`'s resultSchema now declares `sha256`; the unnamed listing (`detailed=false`) is untouched and covered by the test; `chain.save`'s redundant insert writes the identical value.
- No collateral damage: additive JSON key only under `detailed=true`; no project/save format change; old presets load exactly as before (verified by the existing document round-trip slots passing).
- Sibling commands in `ControlCommandsChain.cpp` (checked this session): `chain.list` calls `controlChainPresetJson(preset, false)` for the unnamed listing (unchanged, hash-free) and `presetResult(preset, true)` for a named preset (now carries `sha256`); `chain.get_state` calls `presetResult(preset, true)` (now carries `sha256`, schema declared); `chain.save` calls `presetResult(preset, true)` and then inserts the identical `sha256` from its in-memory bytes (unchanged value, harmless); `chain.apply`, `chain.remove` and `chain.rename` are registered in this file but do not call `presetResult`/`controlChainPresetJson` at all, so their results are unaffected; `chain.bypass_all`, `chain.clean`, `chain.copy` and `chain.receive` are not registered in this file and do not touch this function's output. The removed-slot pre-existing failure and the socket-suite host limitation are recorded above.
- Realtime/undo/commands: nothing new executes on the audio thread (control-socket read path only); no undo step added or changed; no control commands added or removed, so the ControlCommandsSnapshot canary is unmoved.
- Registration and gates: no new files. `feature_check.py` RESULT: PASS (logs/feature-check-1.log, EXIT=0).

## Other findings
- `ControlChainPresetTest::anOverwriteAdvertisesAReplayableInverseThatRestoresThePreviousBytes` fails on this host (could not create an instrument track) before and after this fix; several sibling slots in the same file QSKIP on that measurement. Not this cluster's bug; noted for the queue.
- The `ControlChainPresets` socket suite cannot run to its chain assertions on this host (`plugin.list` loadable_count 0). Not this cluster's bug; noted for the queue.
