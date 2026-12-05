FIXED

new-p12-57: "Sample edit checkpoints may exceed the stated per-record cap"
(`src/core/ControlReversibilityTableSample.cpp`, finding line 60). Round 2 of this lane.

## What round 1 got wrong, and what this round found

Round 1 was right about the 64 KiB and closed the finding on it: that number is the
TRANSACTION RECORD's before-state cap (`include/ControlReversibility.h:438-442`), not a cap
on the Clip journal checkpoint, and the measured 2,016,000-character embedded fixture does
restore bit-exactly. Closing there was wrong. The finding's SYMPTOM - a bake that reports
itself reversible with no usable prior source - is reachable one layer down, on the path the
send-back named, and this round reproduces it:

- `SampleClip::saveSettings` writes an embedded source as
  `data = m_sample.toBase64()` (`src/core/SampleClip.cpp:1067-1071`).
- `SampleBuffer::toBase64()` returns an EMPTY `QString`, after a `qWarning`, when the frames
  are past what the container can hold (`src/core/SampleBuffer.cpp:81-93`), a bound it takes
  from `base64SourceBytes` (`src/core/SampleBuffer.cpp:64-79`). On Qt 5 that bound is
  `INT_MAX / 4 * 3` bytes - about 1.6 GiB, 201 M stereo frames, 76 minutes at 44.1 kHz
  (`src/core/SampleBuffer.cpp:74-75`); on Qt 6 it is past `qsizetype`.
- `SampleClip::loadSettings` takes the embedded branch on a PRESENT `data` attribute
  (`src/core/SampleClip.cpp:1142`), so a present-but-empty one builds an empty buffer
  (`:1160-1162`): the checkpoint restores a SILENT clip.
- The four bakers checkpoint and then swap the source
  (`src/core/ControlCommandsSampleEdit.cpp:140`, `:147`) and stamp the transaction
  `reversible: true` unconditionally (`:151-152`), so the edit claims what undo cannot do.
- The buffer reaches a clip at all through an import: a compressed file in the temporary
  folder is decoded IN FULL and becomes an EMBEDDED clip (its path would dangle), with the
  encoded-size limit bounding only the file on disk
  (`src/core/ControlCommandsClipImportFile.cpp:218-226`, `:245-256`).

So: REAL. The verdict below replaces round 1's FALSE-POSITIVE.

## The fix, at the cause

One predicate answers "can this clip's own journal state put its source back?", and every
command that replaces a sample clip's source consults it BEFORE taking the checkpoint:

| piece | where |
| --- | --- |
| `control::sourceCheckpointRefusal(const SampleClip&)` - empty when it can be retained, otherwise the refusal sentence | `include/ControlEdit.h:173-189`, `src/core/ControlEditSupport.cpp:525-542` |
| test seam `setSourceCheckpointCaptureFailsForTest` (the house shape: `setRemovalCaptureFailsForTest`, `include/ControlStructuralSupport.h:173-177`) | `include/ControlEdit.h:191-194`, `src/core/ControlEditSupport.cpp:517-523`, `:544` |
| the four bakers, through their shared `resolveBakeTarget` -> `commitBake` path | `src/core/ControlCommandsSampleEdit.cpp:112-123` |
| `sample.edit_range`, both branches (`mono` via `bakeMono`, the range ops) | `src/core/ControlCommandsSampleRange.cpp:255-264` |
| `sample.crop` and `sample.make_unique`, through the one `swapIn` they share | `src/core/ControlCommandsSampleTools.cpp:68-83`, `:98-103`, `:114-119` |

The predicate is the SAME test `toBase64()` makes (`SampleBuffer::base64SourceBytes`), so it
cannot drift from the serialiser, and a FILE-BACKED clip returns empty immediately: its
`src` is a path with no size bound. The refusal is typed `Refused`, names the frame count,
the MiB and the remedy (save the audio to a file and import it), and happens before any
transform, any checkpoint, any journal step and any transaction - so nothing is written and
no false reversibility is recorded (SPEC A11). Nothing added runs on the audio thread: the
call sites are command handlers (agent/GUI thread) and the predicate is one integer compare.

## Test matrix (procedure step 3)

| path | case | expected | where |
| --- | --- | --- | --- |
| normal, embedded | a source under the container bound bakes; one undo restores the exact frames | pass | `ControlSampleOperatorTest::amplifyBakesTheGainAndOneUndoRestoresTheFrames`, and the second half of the new slot |
| normal, file-backed | with the seam ON, a clip whose source is a WAV file still bakes and one undo re-reads it | pass | `aFileBackedSourceIsNotRefusedByTheCheckpointGuard` |
| failure | all seven source-replacing call sites refuse typed, write nothing, push no undo step, record no transaction | pass | `anUnretainableEmbeddedSourceIsRefusedBeforeAnyCheckpoint` |
| exhaustion / bound | the real bound needs a buffer no test build can allocate (1.6 GiB on Qt 5, ~10^18 bytes on Qt 6), so the seam drives the same branch; the production answer is `base64SourceBytes` | seam | same slot |
| reconfiguration | the seam is scoped (RAII) and cleared on every return path, so the same clip bakes afterwards and later tests inherit nothing | pass | `struct SeamOn`, `tests/src/core/ControlSampleBakeGuardTest.cpp:143-150` |
| audio thread | no allocation, lock, wait or log added; command-handler path only | by design | see above |
| platform | no Qt-6-only API; the Qt 5 branch is the one already in `SampleBuffer.cpp:74-75` | code | - |

No Qt 5 toolchain exists on this box, so no Qt 5 build was run: the fix keys on
`SampleBuffer::base64SourceBytes`, whose Qt 5 branch (`INT_MAX / 4 * 3`) is that same
guarded function, so the Qt 5 refusal follows without a Qt 5 compile; the seam drives the
identical branch on Qt 6. Stated as unverified-by-execution for Qt 5.

## Commands run and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-57.r2/logs`. ctest from `build/tests`.
Nothing whose exit code is reported was piped.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene -- -j4` (predicate + seam compile) | 0 | `build-01-zene-seam.log` |
| 2 | `cmake --build build --target ControlSampleBakeGuardTest -- -j4` (RED test built) | 0 | `build-03-test-red.log` |
| 3 | `./ControlSampleBakeGuardTest anUnretainableEmbeddedSourceIsRefusedBeforeAnyCheckpoint aFileBackedSourceIsNotRefusedByTheCheckpointGuard` — RED, before any command consults the predicate | 1 (`sample.amplify: was not refused`) | `test-01-red.log` |
| 4 | `cmake --build build --target zene ControlSampleBakeGuardTest -- -j4` (with the guard) | 0 | `build-04-green.log` |
| 5 | the same two slots again — GREEN | 0 (4 passed) | `test-02-green.log` |
| 6 | `git diff -- src/core/ControlCommandsSampleEdit.cpp src/core/ControlCommandsSampleRange.cpp src/core/ControlCommandsSampleTools.cpp > .../fix.patch` | 0 | `fix.patch` (89 lines) |
| 7 | `git apply -R .../fix.patch` (product change removed; the seam in HEAD stays, so the test still builds) | 0 | - |
| 8 | `cmake --build build --target zene ControlSampleBakeGuardTest -- -j4` (reversed) | 0 | `build-06-reversed.log` |
| 9 | the same two slots (reversed) — must FAIL | 1 (`sample.amplify: was not refused`) | `test-04-reversed-red.log` |
| 10 | `git apply .../fix.patch` (restored) | 0 | - |
| 11 | `cmake --build build --target zene ControlSampleBakeGuardTest -- -j4` (restored) | 0 | `build-07-restored.log` |
| 12 | the same two slots (restored) — must PASS | 0 (4 passed) | `test-05-restored-green.log` |
| 13 | `ctest -R ControlSampleBakeGuardTest --output-on-failure` | 0 (1/1) | `test-06-guard-ctest.log` |
| 14 | `ctest -R "ControlSampleBakeGuardTest\|ControlSampleOperatorTest\|ControlSampleStereoTest\|ControlSampleGenerateArgsTest\|ReversibilityContractTest\|AudioAnalysisTest\|AudioAutomationToolsTest\|ClipSerialisationTest\|SampleBufferBase64Test\|ControlEditCommandsTest" --output-on-failure` | 0 (10/10) | `test-07-family-final.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (8 PASS, `RESULT: PASS`) | `gate-02-final.log` |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-57` | 0 (`RESULT: PASS - submit`, no FAIL) | `submit-01.log` |
| 17 | family targets built before #14 (`ControlSampleOperatorTest` … `ControlEditCommandsTest`) | 0 | `build-05-family.log` |

Commits on the branch: `d0cc6deb91` (predicate + seam, no callers, behaviour unchanged) and
`eda369e4b5` (the three call sites + the regression test). The seam is committed first on
purpose: it is test infrastructure, so removing the product fix in #7 leaves a test that
still COMPILES and fails on its assertion rather than on a build error.

## Other findings

- `clip.process` (`src/core/ControlCommandsClipProcess.cpp:151-152`) has the same shape - a
  Clip checkpoint followed by `replaceSample` - and is the same defect for an oversized
  embedded source. Not changed here: it is a `clip.*` command outside this finding's group,
  and the reviewer's scope was the sample commands. Worth its own unit.
- `SampleFrameEdits.cpp:82-86` replaces the sample with the SAME buffer (a window edit), so
  it has no such hole; `AafImportBuild.cpp:100` builds a new clip and keeps its own path.
- A file-backed clip whose `src` file has been deleted is restored with the path and a
  "Sample not found" warning (`src/core/SampleClip.cpp:1131-1138`): the path is the prior
  state, so that is not this defect.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit
  codes)."** Steps 6-12 above: reversed, `test-04-reversed-red.log` EXIT=1 with the message
  `sample.amplify: was not refused`; restored, `test-05-restored-green.log` EXIT=0 with four
  passes. The same test was also RED before the guard existed at all (`test-01-red.log`
  EXIT=1) and GREEN once it did (`test-02-green.log` EXIT=0). The assertions live in the
  committed test file (`tests/src/core/ControlSampleBakeGuardTest.cpp:373`, `:412`,
  `refusalProblem` at `:191`), so every log above is reproducible from the repository - the
  round-1 objection that a reverted probe cannot establish its own assertion no longer
  applies.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** It drives only
  the registry, the seam and the model: `sample.generate` builds a fixed 480-tick fixture
  (189,000 frames at the engine's rate), `control.undo_depth` is read as a counter, and the
  seam is a `std::atomic<bool>` set and cleared inside one function. No timers, threads,
  sleeps or file timing; the WAV fixture is written and read synchronously inside the test.
- **"The fix is at the cause and complete: every caller and sibling."** The cause is "the
  Clip checkpoint is the only copy of the source", so the guard sits in the one predicate
  and at every site that replaces a source: the four bakers (shared `resolveBakeTarget`),
  both `sample.edit_range` branches, and `swapIn` for `sample.crop`/`sample.make_unique` -
  all seven `sample.*` source replacers, driven individually by the test rather than one
  standing in for the rest (`sourceReplacingEdits`, `tests/src/core/ControlSampleBakeGuardTest.cpp:163`).
  The three other `sample.*` ids are unaffected and checked: `sample.generate` creates a
  NEW clip (no prior source), `sample.split_stereo` is `mutating = false` file export
  (`src/core/ControlCommandsSampleStereo.cpp:25-28`, `:256`) and `sample.spectrogram` is a
  read. `clip.process` is listed under Other findings.
- **"No collateral damage: old projects and saved data still load as before, and any limit
  or check you added does not hit other callers that legitimately exceed it."** Nothing in
  save or load changed; the guard only refuses a call that previously reported success and
  would have lost the audio. A file-backed clip is never refused (the new slot proves it
  with the seam ON), and an embedded clip under the container bound is never refused (the
  other new slot and the whole existing family, 10/10, EXIT=0 in `test-07-family-final.log`).
  `sample.crop`, `sample.make_unique` and `sample.edit_range` keep working on ordinary
  clips - their existing tests passed in that same run.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)…"** The
  verdict is FIXED, so this item does not apply; the defect evidence is in the first section
  (`src/core/SampleBuffer.cpp:74-75`, `:81-93`; `src/core/SampleClip.cpp:1067-1071`,
  `:1142-1162`; `src/core/ControlCommandsSampleEdit.cpp:140-152`;
  `src/core/ControlCommandsClipImportFile.cpp:218-226`, `:245-256`).
- **Pre-submit check** (`submit_check.py`, `submit-01.log`): EXIT=0, `RESULT: PASS - submit`,
  no FAIL row, and each ASK item is answered above. Its sixth ASK - the sibling commands in
  the files this branch changed - lists exactly the ten `sample.*` ids, and they are covered
  in the "complete: every caller and sibling" item: seven source replacers are guarded and
  driven, `sample.generate` creates a new clip, `sample.split_stereo` is non-mutating file
  export and `sample.spectrogram` is a read.
