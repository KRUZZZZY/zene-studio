FIXED

# Cluster new-p8-74: file snapshots cannot preserve arbitrary bytes

## Verdict: REAL

`controlFileSnapshot` (src/core/ControlDeviceState.cpp, was line 281-282) recorded the replaced file as
`QString::fromUtf8(file.read(ControlSnapshotLimit))`. Invalid UTF-8 becomes U+FFFD, so the
`previous_content` the undo record carries cannot rebuild the original bytes. The same lossy
conversion sat in the sibling `project.relink` transaction payload
(src/core/ControlCommandsProjectArchive.cpp, was line 421-422).
`controlFileSnapshot` callers: ControlCommandsChain.cpp:162, ControlCommandsExportPresets.cpp:148/460,
ControlCommandsPluginPreset.cpp:70, ControlCommandsPluginState.cpp:102.

## Fix

New helper `controlInsertPreviousContent(QJsonObject*, const QByteArray&)`
(include/ControlDeviceSupport.h, src/core/ControlDeviceState.cpp) writes both:
- `previous_content`: unchanged text view, so existing readers see what they always did;
- `previous_content_base64`: byte-exact copy of the same bounded (ControlSnapshotLimit) bytes.

`controlFileSnapshot` and the `project.relink` payload both use it. No control command added; no
audio-thread code touched. Existing saved data is unaffected (a field is added, none removed or renamed).

## Regression test

`ControlChainPresetTest::fileSnapshotPreservesNonUtf8Bytes` (tests/src/core/ControlChainPresetTest.cpp):
writes `FF FE 'A' 'B' 80 00` to a temp file and checks that `previous_content_base64` decodes to
exactly those bytes. No timing or sleeps.

## Commands (copied from logs; log folder /home/kruzzzzy/.config/kads/zene/state/runs/new-p8-74.r1/logs)

- RED (test only, no fix): build-1.log `cmake --build build --target ControlChainPresetTest -j4` EXIT=0;
  test-1.log `ctest -R ControlChainPresetTest --output-on-failure` (from build/tests) EXIT=8:
  `FAIL! ... fileSnapshotPreservesNonUtf8Bytes() 'snapshot.contains(QStringLiteral("previous_content_base64"))' returned FALSE`.
- GREEN: build-2.log (zene + 5 test targets) EXIT=0; test-2.log
  `ctest -R "ControlChainPresetTest|ControlProjectArchiveTest|ReversibilityUndoDeviceTest|ControlRegistryTest|ControlDeviceCatalogueTest"` EXIT=8
  because of two failures that also occur without the fix (below). ControlProjectArchiveTest,
  ControlRegistryTest, ControlDeviceCatalogueTest passed.
- 4b revert proof: `git diff -- src include > logs/fix.patch`; `git apply -R logs/fix.patch` EXIT=0;
  build-3.log EXIT=0; test-3.log ctest EXIT=8 with `fileSnapshotPreservesNonUtf8Bytes` FAILED
  (Totals 25 passed, 2 failed). `git apply logs/fix.patch` EXIT=0; build-4.log EXIT=0; test-4.log
  ctest EXIT=8 with `fileSnapshotPreservesNonUtf8Bytes` passing (Totals 26 passed, 1 failed).
  The ctest exit stays 8 only because of the pre-existing failures below.

- 4b, slot only (the manifest pair): `git apply -R logs/fix.patch` EXIT=0; build-5.log EXIT=0;
  `cd build/tests && ./ControlChainPresetTest fileSnapshotPreservesNonUtf8Bytes` (test-5.log) EXIT=1,
  `FAIL! ... 'snapshot.contains(QStringLiteral("previous_content_base64"))' returned FALSE`, Totals 2 passed, 1 failed.
  `git apply logs/fix.patch` EXIT=0; build-6.log EXIT=0; same command (test-6.log) EXIT=0, Totals 3 passed, 0 failed.

## Failures that exist with and without the fix (not caused by it, not fixed here)

- `ControlChainPresetTest::aFailedApplyKeepsTheOriginalDevicesAndHistory` (line 510: errorKind 1, expected InvalidArgs 3):
  fails in test-3.log (fix reverted) and test-4.log (fix applied). Note that test-1.log reports it as skipped
  ("no loadable built-in instrument") before zene was rebuilt; it changes with the build state.
- `ReversibilityUndoDeviceTest`: 4 of 8 fail in test-3.log and test-4.log alike: "the LADSPA host plugin 'ladspaeffect' is not in this build".

## Gates

`python3 .../feature_check.py <worktree>` was run (logs/gate-1.log, EXIT=1) and did not produce a table:
the script's own `git -C .../gate-baselines/tree checkout --detach <sha>` is refused by the bunny-guard
("is not allowed in a Bunny lane"). Gate step is therefore BLOCKED on this machine; I did not work around it.
Registration: all changed files are already listed in tests/fork-sources.txt (src/core/ControlDeviceState.cpp:1969 in the
list), so no registration edit was needed. New code: `controlInsertPreviousContent` is a 3-statement function (CCN 1);
no new file.

## Other findings

- `docs/A16-REVERSIBILITY.md` and the command descriptions say "write before.previous_content back"; for
  non-UTF-8 files the byte-exact source is now `before.previous_content_base64`. Doc wording left unchanged.

Delegation: Haiku ran every build and ctest (RED, GREEN, revert proof and reapply); I read the logs for the key lines and checked `git status`.

## Self-check

- Red/green: with the product change reverted the slot exits 1 (test-5.log); with it applied it exits 0 (test-6.log). Commands and EXIT codes are in the Commands section.
- Deterministic: the test writes fixed bytes `FF FE 41 42 80 00` into a QTemporaryDir file and reads the snapshot back synchronously. No clock, sleep, thread or random input.
- Cause and completeness: the lossy `QString::fromUtf8` existed in two places, `controlFileSnapshot` (ControlDeviceState.cpp) and the `project.relink` payload (ControlCommandsProjectArchive.cpp); both now go through `controlInsertPreviousContent`. The other `controlFileSnapshot` callers (ControlCommandsChain.cpp:162, ControlCommandsExportPresets.cpp:148/460, ControlCommandsPluginPreset.cpp:70, ControlCommandsPluginState.cpp:102) get the new field with no change on their side. The project.relink sibling has no dedicated test of the new field; ControlProjectArchiveTest still passes (test-2.log).
- Collateral: `previous_content` is unchanged, a key is only added, nothing is renamed. The bound stays ControlSnapshotLimit (65536) via `bytes.left`, as before, so no caller is newly rejected. Base64 grows a snapshot's JSON by about a third (about 87 KB at the limit). I did not measure the transaction-size accounting (MaxTransactionBytes); unverified.
- Gates: BLOCKED, not passed. feature_check.py failed before printing a table because its internal `git checkout --detach` is refused by the bunny-guard (logs/gate-1.log, EXIT=1). submit_check reports this FAIL for the same reason; I did not work around it.
