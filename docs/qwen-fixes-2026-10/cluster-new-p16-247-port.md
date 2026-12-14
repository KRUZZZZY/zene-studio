FIXED

# new-p16-247-port: a self-consistent but malformed snapshot is accepted into undo history

## Verdict: REAL

- `src/core/UndoHistory.cpp` `UndoHistory::loadSteps` base64-decoded every
  `<z:undostep>` of a saved project file and pushed it onto the journal as an
  undo step (`pushLoadedStep`). Its only content check was `stepDamaged`
  (`src/core/UndoHistory.cpp:104`): tag name, non-empty, the stored `bytes`
  attribute equals the payload size, and the stored `sha256` equals the hash
  of the payload. All three values are written by whoever wrote the file, so
  a crafted or foreign history is trivially self-consistent over arbitrary
  bytes - e.g. plain text that no inflate turns into a project document.
- Such a step was therefore accepted into undo history (`loaded_steps` > 0,
  nothing discarded) and only failed much later, at undo time, when
  `Song::restoreUndoSnapshot` (`src/core/SongUndoSnapshot.cpp:96`) tried to
  inflate it. It also bypassed the load-time size accounting a restore
  applies (`control::inflateQtCompressedWithinCap` against
  `control::MaxProjectAssetDocumentBytes`, `include/ControlProjectAssets.h:185`):
  the blob sat in the undo stack unbounded until it was undone.
- Confidence was stated as low in the finding; the acceptance itself is
  reproduced deterministically by the regression test below (RED run).

## Fix

`src/core/UndoHistory.cpp` - validate each step's payload before anything is
pushed, whole-history, exactly as the count and fingerprint checks already
work (`load()` -> `loadSteps`, "Validated whole before anything is pushed"):

- New `stepIsReadableSnapshot` (`src/core/UndoHistory.cpp:118`): the bytes
  must inflate within the same 256 MiB cap a restore uses
  (`control::inflateQtCompressedWithinCap(bytes,
  control::MaxProjectAssetDocumentBytes, ...)`), be non-empty, pass the XML
  nesting guard every other project parse applies
  (`projectXmlDepthWithinLimit`, `include/XmlDepthGuard.h:14`), parse, and be
  a document this program recognises as a project
  (`DataFile::isRecoverableDocument`, `src/core/DataFile.cpp:549` - recognised
  root `zene-project`/`lmms-project`, recognised type, and the content
  element that type names as the root's direct child).
- `UndoHistory::loadSteps` (`src/core/UndoHistory.cpp:517`) now discards the
  whole history with the existing "undo step %1 of the saved history is
  damaged" reason when `stepDamaged(step, bytes) ||
  !stepIsReadableSnapshot(bytes)`, before any `pushLoadedStep`
  (`src/core/UndoHistory.cpp:526`). The history is contiguous, so one
  unreadable step discards all of them, and a discarded history is never
  re-emitted (the section is always claimed, `load()`).
- No header, no command, no audio-thread code changed. Genuine snapshots are
  unchanged: `captureUndoSnapshot` (`src/core/SongUndoSnapshot.cpp:66`)
  writes `qCompress(DataFile::toByteArray())` of a `SongProject` document,
  which passes every check above - the full round-trip test below proves it.

Siblings checked, unchanged: the in-session capture path
(`ProjectJournal::snapshotForObjectStep` / `beginEdit`) only ever carries
snapshots the session itself captured, so it needs no validation; the
checkpoint/`project.open` restores go through the same
`Song::restoreUndoSnapshot` and keep its existing refusal behaviour; the
other `isRecoverableDocument` caller is the crash-recovery adoption path
(`parsesAsRecoverableDocument`, `src/core/DataFile.cpp:290`), which already
applies the identical recognition rule.

## Regression test

`tests/src/core/UndoHistoryOptionsTest.cpp`
`aHistoryWithUnreadableSnapshotsIsDiscarded` (declared in the existing
`UndoHistoryOptionsTest` class; helper `rewriteStepAs` at
`tests/src/core/UndoHistoryOptionsTest.cpp:79`, test at `:247`):

1. Builds the shared baseline, opts in, makes two renames, saves - a real
   two-step history.
2. Rewrites every `<z:undostep>` payload to plain bytes that are not a
   snapshot, recomputing the step's matching `bytes` and `sha256` so the
   history stays self-consistent. The section fingerprint is untouched (it
   does not cover step payloads), so only the new payload validation can
   refuse it.
3. Opens the crafted file and requires: found, `loaded_steps == 0`, a
   non-empty `discarded` reason, journal depth 0, and a re-save carrying no
   `<z:undostep>`.

Deterministic: fixed byte strings, no clocks, sleeps, timers or threads.

The test was first written in `UndoHistoryPersistenceTest.cpp`; that file sat
at exactly 500 code lines at the base, so the addition tripped the
file-length gate. The regression was moved unchanged into
`UndoHistoryOptionsTest.cpp` (141 code lines, same `UndoHistoryTestSupport.h`
fixtures) and the persistence file restored byte-for-byte - the recorded
RED/GREEN proof below is for the final location.

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-247-port.r2/logs`.
Every build from the worktree root, every `ctest` from `build/tests`.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| RED build (first location) | `cmake --build build --target UndoHistoryPersistenceTest -j4` | build-1-red.log | 0 |
| RED test (first location) | `ctest -R '^UndoHistoryPersistenceTest$' --output-on-failure` | test-1-red.log | 8: `FAIL! aHistoryWithUnreadableSnapshotsIsDiscarded() ... ({"discarded":"","found":true,"loaded_steps":2})`, Totals 13 passed, 1 failed |
| GREEN build | `cmake --build build --target zene UndoHistoryPersistenceTest -j4` | build-2-green.log | 0 |
| GREEN test | `ctest -R '^UndoHistoryPersistenceTest$' --output-on-failure` | test-2-green.log | 0 |
| Family (first run, binaries not built) | `ctest -R 'UndoHistory\|ProjectContainerSave\|SessionCheckpoint\|UndoBounds\|UndoHonesty\|DataFile\|RevisionRestoreCreatedFileUndo' --output-on-failure` | test-3-family.log | 8: 13 "Not Run" (not built), 1 passed |
| Family build | `cmake --build build --target DataFileFormatTest DataFileSaveIntegrityTest DataFileContainerRecoveryTest ProjectContainerSaveTest RevisionRestoreCreatedFileUndoTest UndoBoundsTest UndoHistoryOptionsTest SessionCheckpointTest SessionCheckpointBudgetTest UndoHonestyTest UndoHonestyStateTest UndoHistoryPanelTest ProjectContainerSaveAsGuiTest -j4` | build-3-family.log | 0 |
| Family test | same `ctest -R ...` | test-4-family.log | 0: 14/14 passed |
| 4b save patch | `git diff -- src/core/UndoHistory.cpp > fix.patch` | fix.patch | 0 |
| 4b revert | `git apply -R fix.patch` | - | 0 |
| 4b rebuild unfixed | `cmake --build build --target UndoHistoryPersistenceTest -j4` | build-4-reverted.log | 0 |
| 4b test must fail | `ctest -R '^UndoHistoryPersistenceTest$' --output-on-failure` | test-5-red-reverted.log | 8: same FAIL line, Totals 13 passed, 1 failed |
| 4b restore | `git apply fix.patch` | - | 0 |
| 4b rebuild fixed | `cmake --build build --target zene UndoHistoryPersistenceTest -j4` | build-5-fixed.log | 0 |
| 4b test must pass | `ctest -R '^UndoHistoryPersistenceTest$' --output-on-failure` | test-6-green.log | 0 |
| Gates (first location) | `python3 .../qwen/feature_check.py <worktree>` | gates-1.log | 1: `FAIL file-length NEW: new file over 500 lines: tests/src/core/UndoHistoryPersistenceTest.cpp (547)` - the file was at exactly 500 at the base |
| Relocated build | `cmake --build build --target UndoHistoryOptionsTest UndoHistoryPersistenceTest -j4` | build-6-moved.log | 0 |
| Relocated green | `ctest -R '^UndoHistory(Options\|Persistence)Test$' --output-on-failure` | test-7-moved-green.log | 0 |
| 4b re-save patch | `git diff -- src/core/UndoHistory.cpp > fix.patch && git apply -R fix.patch` | fix.patch | 0 / 0 |
| 4b rebuild unfixed (final location) | `cmake --build build --target UndoHistoryOptionsTest -j4` | build-7-reverted.log | 0 |
| 4b test must fail (final) | `ctest -R '^UndoHistoryOptionsTest$' --output-on-failure` | test-8-red-reverted.log | 8: `FAIL! aHistoryWithUnreadableSnapshotsIsDiscarded() ... ({"discarded":"","found":true,"loaded_steps":2})`, Totals 6 passed, 1 failed |
| 4b restore (final) | `git apply fix.patch` | - | 0 |
| 4b rebuild fixed (final) | `cmake --build build --target zene UndoHistoryOptionsTest UndoHistoryPersistenceTest -j4` | build-8-fixed.log | 0 |
| 4b test must pass (final) | `ctest -R '^UndoHistory(Options\|Persistence)Test$' --output-on-failure` | test-9-green.log | 0: 2/2 passed |
| Family re-run | `ctest -R 'UndoHistory\|ProjectContainerSave\|SessionCheckpoint\|UndoBounds\|UndoHonesty\|DataFile\|RevisionRestoreCreatedFileUndo' --output-on-failure` | test-10-family.log | 0: 14/14 passed |
| Gates (final) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-247-port` | gates-2.log | 0: all eight rows PASS, `RESULT: PASS` |

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES
   with it.** Yes, at the final location: test-8-red-reverted.log EXIT=8
   (`loaded_steps:2`, nothing discarded); test-9-green.log EXIT=0. The same
   proof was run at the first location (test-5-red-reverted.log EXIT=8,
   test-6-green.log EXIT=0) before the test moved for the file-length gate.
2. **Deterministic.** Fixed payload bytes and DOM attributes; no wall-clock
   timing, sleeps, timers, threads or injected timestamps. The crafted file
   is built from a real save in a `QTemporaryDir`.
3. **Fix at the cause and complete.** The acceptance point is
   `UndoHistory::loadSteps`' push loop; validation now happens there, whole
   history, before any push - the same place and shape as the existing
   count/fingerprint/damage checks. Every other path that creates steps from
   file bytes was checked: `loadSteps` is the only caller that pushes
   file-supplied snapshots (`pushLoadedStep` at
   `src/core/UndoHistory.cpp:151` is reached only from there and from the
   checkpoint code with session-captured snapshots, which are genuine by
   construction). The wider value flow is `Snapshot` ->
   `ProjectJournal::CheckPoint::snapshot` -> re-save; a discarded history is
   never re-emitted, so no stale or unreadable payload can round-trip.
4. **No collateral damage.** Capture and save are untouched; genuine
   snapshots pass the new check (the 14-test family, including the full
   save/open/undo round trip and redo/undo again, passes). The only newly
   refused input is a step payload that does not inflate within the restore
   cap to a recognised project document - which could never have been undone
   successfully. Old projects without a history section are unaffected
   (`anEmptyHistoryIsNotIncomplete`, `offByDefaultAndAnOldProjectRoundTripsUnchanged`
   pass). No limit was lowered: the 256 MiB cap is the one a restore already
   applies, and the XML depth limit is the one every project parse applies.
5. **Realtime, undo, commands.** The check runs only on project load, on the
   GUI/control thread, before any step is pushed; nothing was added to the
   audio thread (no allocation, lock, wait or log there). Undo stays one
   honest step per edit - a discarded history simply loads no steps, as the
   fingerprint/count discards already did. No control command was added;
   `commands_snapshot.json` is untouched.
6. **Verdict evidence.** REAL, above: `stepDamaged`
   (`src/core/UndoHistory.cpp:104`) checks only self-computed values, and
   `loadSteps` pushed the result unconditionally (`:526`); the RED runs show
   `loaded_steps:2` over plain-text payloads.

Local TSan does not run on this box. The change is load-time, single-threaded
DOM/inflate work with no new shared state, so no race is introduced; stated
as reasoned, not measured.

## Other findings

- `Song::restoreUndoSnapshot` still accepts (and attempts to load) any blob
  that inflates within the cap to a recognisable document whose sections do
  not describe the current session - e.g. a genuine snapshot of a different
  project. That is the designed checkpoint/undo mechanism (the displaced
  session is restored exactly this way), and the fingerprint ties a saved
  history to its own project, so it is not changed here.
