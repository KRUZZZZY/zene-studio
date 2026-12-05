FALSE-POSITIVE

new-p12-57: "Sample edit checkpoints may exceed the stated per-record cap"
(`src/core/ControlReversibilityTableSample.cpp`, finding line 60; the sentence it quotes is
at `src/core/ControlReversibilityTableSample.cpp:42-48`).

## The decision

FALSE-POSITIVE. The 64 KiB the file names is the cap on one TRANSACTION RECORD's
before-state, and the file names it as the reason the record carries no samples. It is not
a cap on the Clip journal checkpoint, which is the mechanism the rows claim and which has
no per-record byte cap at all. I built the finding's own scenario and measured it: an
embedded source of 2,016,000 Base64 characters (189,000 stereo frames, 30.8x the stated
cap) is captured whole - the journal retained 2,016,442 bytes for the one bake - and one
`control.undo` restored the exact frames.

## Why the finding does not hold

- **What the 64 KiB belongs to.** `include/ControlReversibility.h:438-442`: "Hard cap on
  the total serialised size of the retained records. A record carries the before-state
  plus the inverse descriptor; the per-record before-state caps live with the commands
  that fill them (a device state XML is capped at 64 KiB, a track snapshot at the same)."
  The sample-table comment quotes that cap to explain why the four bakers keep the old
  audio out of the record (`src/core/ControlReversibilityTableSample.cpp:42-48`:
  "none of them carries a buffer in the transaction record ... a per-record cap of 64 KiB
  is 1/5.4 of ONE second ... this group routes every operator through the clip model
  instead"). The documented contract says the same: the 64 KiB figures are "per-field caps
  inside `before`", for a device state XML and a captured track XML
  (`docs/A16-REVERSIBILITY.md:244`).
- **The two 64 KiB constants are not on this path.** `ControlSnapshotLimit`
  (`include/ControlDeviceSupport.h:254`) bounds a device/plugin state document and
  `StructuralSnapshotLimit` (`include/ControlStructuralSupport.h:83`, aliased as
  `MaxTrackSnapshotChars` at `src/core/ControlCommandsArrangement.cpp:59`) bounds a captured
  track XML. Neither is reached by a sample bake: the four bakers go
  `commitBake` -> `SampleClip::addJournalCheckPoint`
  (`src/core/ControlCommandsSampleEdit.cpp:140`, before the swap at `:147`), and
  `sample.generate` goes `sampleTrack->addJournalCheckPoint()`
  (`src/core/ControlCommandsSample.cpp:264`). No `captureTrackXml` and no
  `ControlSnapshotLimit` in either file.
- **The record's before-state is metadata, so the record cap cannot bite.**
  `src/core/ControlCommandsSampleEdit.cpp:118-129`: the before-state is `clip`, `frames`,
  `sample_rate` and nothing else - three scalars, far under any cap.
- **The checkpoint has no per-record cap.** `ProjectJournal::addJournalCheckPoint`
  (`src/core/ProjectJournal.cpp:260-279`) serialises the whole object
  (`jo->saveState`) into the step and charges the measured size; there is no size test
  before the push and no truncation. The byte budget is a STACK budget of 16 MiB
  (`include/ProjectJournal.h:111`), and `trimUndoStack`
  (`src/core/ProjectJournalBounds.cpp:212-232`) is FIFO with `size() > 1`, so "the newest
  step - the one an undo needs - is never the one dropped ... even when it alone exceeds
  the budget". A single over-budget step therefore survives, and its overage is reported.
- **The embedded source is captured in full.** `SampleClip::saveSettings` writes
  `data` as `m_sample.toBase64()` whenever the clip has no source file
  (`src/core/SampleClip.cpp:1067-1071`). The only bound on that call is container size -
  `include/SampleBuffer.h:60-63` / `src/core/SampleBuffer.cpp:64-79` - i.e. gigabytes, not
  64 KiB; it refuses nothing that can hold 64 KiB.
- **Measured, not inferred** (`logs/test-03-probe.log`, EXIT=0): driving the product's own
  fixture - `sample.generate`, kind tone, 480 ticks - produced a clip with
  `src_file=''` (embedded), 189,000 frames, `data_base64_chars=2016000`. One
  `sample.amplify` pushed a step that took the journal from its prior retained bytes to
  2,016,442 more (the source plus 442 bytes of XML framing; `cap_bytes=16777216` is the
  budget it is measured against). One `control.undo` then restored the exact frames,
  asserted bit for bit.
- **The tree already proves the same thing, in a registered test.**
  `ControlSampleOperatorTest::amplifyBakesTheGainAndOneUndoRestoresTheFrames`
  (`tests/src/core/ControlSampleOperatorTest.cpp:248-277`) bakes that same 2,016,000-character
  embedded fixture and asserts `sameFrames` after one undo. It passed in this session
  (`logs/test-04-baseline-after-revert.log`, EXIT=0). A bake that lost the prior source
  would fail that assertion.

## Scope

No product code changed and no test was added: there is no behaviour to fix, so a test
that fails without a fix cannot exist. The measurement above was a TEMPORARY probe slot in
`tests/src/core/ControlSampleOperatorTest.cpp`; the file was backed up first and restored
byte for byte afterwards (`sha256 ca5a8375293f4f2c8a93a07e05a9b7cdbf8d11acd7457a3ba06327b74f20c3ca`
before and after), the target rebuilt, and the family re-run green. The diff of this branch
against its base is this report only.

The reported symptom is reachable only past the Base64 container bound
(`src/core/SampleBuffer.cpp:65-80`): a source so large that `toBase64()` returns an empty
string would serialise no `data` at all. On Qt 6 that bound is about 3/16 of `qsizetype`
(unreachable); on Qt 5 it is `INT_MAX / 4 * 3` bytes of frames, about 1.6 GiB, which is
past `sample.generate`'s own 512 MiB generation cap (`MaxGeneratedBytes`,
`src/core/ControlCommandsSample.cpp:167-177`) and far past the 64 KiB this finding names.
Listed under Other findings, not changed here.

## Commands run and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-57.r1/logs`. ctest ran
from `build/tests`. No command whose exit code is reported was piped.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `ctest -R "ControlSampleOperatorTest\|ControlSampleBakeGuardTest\|ControlSampleGenerateArgsTest\|ReversibilityContractTest" --output-on-failure` (before building the targets: 4 tests "Not Run") | 8 | `test-01-baseline.log` |
| 2 | `cmake --build build --target ControlSampleOperatorTest ControlSampleBakeGuardTest ControlSampleGenerateArgsTest ReversibilityContractTest -- -j4` | 0 | `build-01-baseline-tests.log` |
| 3 | `ctest -R "ControlSampleOperatorTest\|ControlSampleBakeGuardTest\|ControlSampleGenerateArgsTest\|ReversibilityContractTest" --output-on-failure` | 0 (4/4 passed) | `test-02-baseline.log` |
| 4 | `cmake --build build --target ControlSampleOperatorTest -- -j4` (with the temporary probe slot) | 0 | `build-02-probe.log` |
| 5 | `./ControlSampleOperatorTest probeEmbeddedSourceCheckpointSize` | 0 (PROBE line + exact-frame restore asserted) | `test-03-probe.log` |
| 6 | `cmake --build build --target ControlSampleOperatorTest -- -j4` (after restoring the file) | 0 | `build-03-revert.log` |
| 7 | `ctest -R "ControlSampleOperatorTest\|ControlSampleBakeGuardTest\|ControlSampleGenerateArgsTest\|ReversibilityContractTest" --output-on-failure` | 0 (4/4 passed) | `test-04-baseline-after-revert.log` |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-57` | 0 (8 PASS, `RESULT: PASS`) | `gate-01-feature-check.log` |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-57 new-p12-57` | 0 (`RESULT: PASS - submit`, no FAIL) | `submit-01.log` |

The probe's own output line, copied from `test-03-probe.log`:

```
WARNING: ControlSampleOperatorTest::probeEmbeddedSourceCheckpointSize() PROBE src_file='' frames=189000 data_base64_chars=2016000 retained_delta=2016442 cap_bytes=16777216
```

## Other findings

- The finding's symptom needs a source past the Base64 container bound
  (`src/core/SampleBuffer.cpp:65-80`), where `toBase64()` returns an empty `QString` and
  warns "Sample is too large to embed as Base64, it was not saved". Then neither the save
  nor the checkpoint carries the audio. Out of scope here (it is not a 64 KiB cap, and on
  Qt 6 the bound is unreachable); noted so a later lane can bound `sample.*` by that
  number rather than by container arithmetic.
- The sample table's cross-reference `include/ControlReversibility.h:437/:439` lands one to
  three lines above the sentence it means (`:438-442`). It points at the right paragraph;
  no change made, since a comment edit here would be an unrequested product change.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit
  codes)."** Not applicable: the verdict is FALSE-POSITIVE, no product code changed, so
  there is nothing to revert and no test that could fail without a fix. What ran instead is
  step 5 above: the finding's own scenario, measured on the current tree (EXIT=0), and the
  registered `ControlSampleOperatorTest` family, all four green (step 7, EXIT=0). The
  branch diff against its base is this report only.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** The probe read
  only fixed values: the 480-tick fixture at the engine's rate (189,000 frames), the size
  of `data`, and `ProjectJournal::retainedBytes()` through `control.undo_depth` before and
  after one command. No sleeps, no timers, no threads; the 442-byte difference between
  `retained_delta` and the Base64 length is XML framing, not noise. It is not in the tree.
- **"The fix is at the cause and complete: every caller and sibling ... stays
  consistent."** No fix. I did check every sibling the finding names and the one it does
  not: `amplify`, `normalize`, `reverse` and `fade` all end in `commitBake`
  (`src/core/ControlCommandsSampleEdit.cpp:133-155`), so all four share the one checkpoint
  at `:140`; `sample.generate` takes the track's checkpoint through the same uncapped
  `addJournalCheckPoint` (`src/core/ControlCommandsSample.cpp:270`); and `sample.edit_range`
  is a separate id outside this group's rows. All five agree with their table rows.
- **"No collateral damage."** Nothing changed: no limit added, no check added, no save or
  load path touched, so old projects and saved data load exactly as before.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it."** `include/ControlReversibility.h:438-442` and
  `docs/A16-REVERSIBILITY.md:244` (the 64 KiB is a per-field cap inside a transaction
  record's `before`, for a device state XML and a captured track XML);
  `src/core/ControlCommandsSampleEdit.cpp:118-129` (the bake's before-state is three
  scalars) and `:140` (the checkpoint, taken before the swap at `:147`);
  `src/core/ProjectJournal.cpp:260-279` (no per-record cap, size measured and charged);
  `src/core/ProjectJournalBounds.cpp:212-232` (FIFO, newest step never dropped);
  `src/core/SampleClip.cpp:1067-1071` and `include/SampleBuffer.h:60-63` (the whole source
  goes into `data`, bounded only by container size); plus the measurement in
  `test-03-probe.log`.
- **Pre-submit check:** `submit_check.py` on this worktree and unit reported
  `RESULT: PASS - submit` with no FAIL row (EXIT=0, `submit-01.log`), and every ASK item it
  listed is answered above.
