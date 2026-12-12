FIXED

# Cluster 4894 (port) — undoing `record.journal_begin` over an existing journal loses its contents

`record.journal_begin` used to record ONE inverse for every call —
`record.recovery_discard` — no matter whether a side file was already there. Cluster 2073 then
made the command REFUSE a side file that still protects an interrupted capture, which leaves
exactly one writable case: the `restored` tombstone that `record.recovery_restore` /
`record.recovery_place` leave behind, which is writable *because* this command is that undo's
inverse. So the remaining lossy path is the one this finding names: the begin writes over a side
file that existed BEFORE the call, and `control.undo` dispatched `record.recovery_discard`, which
DELETED that file — the tombstone's state, its journalled frame count and the take's metadata
were gone, and a take the caller had already resolved was left with no journal at all.

## Verdict: REAL — the evidence

- The guard that narrows it (`src/core/ControlCommandsRecording.cpp:110-134` before the fix)
  refused an interrupted capture but let a non-recoverable side file through, and the inverse was
  built once, unconditionally, at `src/core/ControlCommandsRecording.cpp:153-163` before the fix:
  `commandTransaction(before, "record.recovery_discard", {take})` whatever `previous` held.
- The intended contract says otherwise — `docs/CAPABILITIES-0.3.0.md:1135` (text before this
  change): "Reversible: the recorded inverse is the paired command (record.recovery_discard when
  no journal existed, **record.journal_begin with the previous contents when one did**), which
  control.undo dispatches."
- Runtime proof, product code unmodified (`logs/test-2-red.log`, `EXIT=8`):
  `FAIL! : JournalBeginGuardTest::undoOfABeginOverARestoredJournalPutsItsContentsBack()
  'QFileInfo::exists(sidecar)' returned FALSE. (undoing record.journal_begin REMOVED the journal
  that was already there: the contents the call wrote over were lost)`.
- Second proof in the same run: `aFailedJournalRestoreIsReportedAsATypedRefusal()` — the undo
  dispatched `record.recovery_discard`, which reported `not_found` (actual `1`) where the test
  requires a `Refused` (expected `5`) naming the side file.

## The fix (cause, not symptom)

- `src/core/ControlCommandsRecording.cpp:158` — the guard now remembers whether a side file was
  there (`hadJournal`), the value the inverse decision needs.
- `src/core/ControlCommandsRecording.cpp:91-118` — `journalBeginOverwriteTransaction()`: when the
  call wrote over a journal, the recorded inverse is ONE ACTION STEP
  (`control::addUndoStep`, `:94`) that rewrites the previous journal verbatim
  (`recordingjournal::write(journalPath, previous)`), and a REDO that writes the capture's journal
  again. This is the mechanism the sibling verb `record.recovery_place` already uses for the same
  side file (`src/core/ControlCommandsRecordingPlace.cpp:107-142`), so one `control.undo` stays one
  honest step on the engine's own stack.
- `src/core/ControlCommandsRecording.cpp:98,107` — a step whose write fails reports it through
  `control::recordActionRestoreFailure`, so `control.undo` refuses, typed, instead of answering
  `undone: true` over a journal it did not restore.
- `src/core/ControlCommandsRecording.cpp:202-218` — the branch: over an existing journal → that
  action step (and `before` is the tombstone's own state, `takeJson(previous)`); with no journal →
  the unchanged paired `record.recovery_discard` (`:216`), which is exact there because the call
  created the file.
- Consistency of the recorded truth, same commit:
  `src/core/ControlReversibilityTableSnapshot.cpp:281-310` (the A16 row for
  `record.journal_begin`: the section preamble now exempts the one overwrite case, and the row
  states the action step and why), `src/core/ControlCommandsRecording.cpp:319-334`
  (`cmd.description`), `docs/CAPABILITIES-0.3.0.md:1135` (the contract row).

No command id was added, no `argsSchema` changed, so `ControlCommandsSnapshot` and the README
canary are untouched. Nothing here runs on the audio thread: the whole path is the control
surface's UI-thread file I/O (`RecordingJournal.h` states the same for the journal itself).

## Test matrix

| path | case | test | result |
| --- | --- | --- | --- |
| normal (no journal) | begin over an absent side file | `anAbsentSidecarStartsTheCapture`, `oneUndoRemovesTheJournalThisCallCreated` (existing) | PASS, still dispatches `record.recovery_discard` |
| normal (THE BUG) | begin over a `restored` tombstone with `frames_on_disk` and a `track`, then ONE undo | `undoOfABeginOverARestoredJournalPutsItsContentsBack` (new, `tests/src/core/JournalBeginGuardTest.cpp:329`) | FAIL before / PASS after |
| redo | the same step's redo | same test (last block) | writes `in_progress` again |
| resolved offer | the undo does not re-open the take's offer | same test (`record.recovery_get_state` scan) | no entry for the take |
| failure | the side file cannot be rewritten (its path is a directory) | `aFailedJournalRestoreIsReportedAsATypedRefusal` (new, `:398`) | FAIL before (`not_found` 1) / PASS after (`refused` 5, message names the path, nothing half-written) |
| refusal | begin over an interrupted capture / an unreadable side file | `anInterruptedJournalIsRefusedAndLeftByteIdentical`, `anUnreadableSidecarIsRefusedAndLeftUntouched` (existing) | PASS, side file byte-identical (sha256) |
| reconfiguration | a retired journal can be started again; undo of a restore still puts the offer back | `aRetiredJournalCanBeStartedAgain`, `undoOfARestoreStillPutsTheOfferBack` (existing) | PASS |
| exhaustion | n/a — no pool, queue or frame budget is involved; the journal is one file | — | — |
| audio thread | n/a — control surface, UI thread only; no allocation/lock/log added to any render or process path | — | — |
| platform | Qt 5.15/6 and MSVC: only `QFileInfo`, `QFile`, `QDir`, `QTemporaryDir`, `QSaveFile` (inside `write()`) are used; no POSIX-only code, no Qt-6-only API, no `QString::midRef` | builds here with Qt 6.12 | PASS |

The seam the new tests use is the command registry (`ControlRegistry::invoke`), the same entry
point the socket, the menu and an agent use, with `Engine::init(true)`; time is not involved
(the journal's `updated_utc` is the only clock-derived field and it is not compared), there are no
sleeps, threads or waits, and the "cannot write" case is injected by putting a directory where the
side file must be written.

## Commands and EXIT codes (all logs in `~/.config/kads/zene/state/runs/4894-port.r2/logs`)

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target JournalBeginGuardTest -j4` | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R JournalBeginGuardTest --output-on-failure` (first RED; exposed that `record.recovery_restore`'s resultSchema does not declare `project`, so the test carries `track`) | `test-1-red.log` | 8 |
| 3 | `cmake --build build --target JournalBeginGuardTest -j4` | `build-2.log` | 0 |
| 4 | `ctest -R JournalBeginGuardTest --output-on-failure` (RED on the bug) | `test-2-red.log` | 8 |
| 5 | `cmake --build build --target zene JournalBeginGuardTest -j4` | `build-3.log` | 0 |
| 6 | `ctest -R JournalBeginGuardTest --output-on-failure` (GREEN) | `test-3-green.log` | 0 |
| 7 | `ctest -V -R JournalBeginGuardTest` (per-slot PASS lines) | `test-4-green-verbose.log` | 0 |
| 8 | `ctest -R 'Journal|Reversibil|RecordingRecovery|ControlRecordingRecovery'` (family; 3 passed, 6 not built in this tree, 1 failed) | `test-5-family.log` | 8 |
| 9 | `cmake --build build --target ReversibilityContractTest ReversibilityUndoTest RecordingRecoveryMenuTest JournallingObjectRestoreTest -j4` | `build-4.log` | 0 |
| 10 | `ctest -R 'JournalBeginGuardTest|ReversibilityContractTest|ReversibilityUndoTest|RecordingRecoveryMenuTest|JournallingObjectRestoreTest|ControlRecordingRecovery|ControlDryRunJournal'` → 7/7 passed | `test-6-family.log` | 0 |
| 11 | `git diff -- src/core/ControlCommandsRecording.cpp src/core/ControlReversibilityTableSnapshot.cpp > logs/fix.patch` | `fix.patch` (176 lines) | 0 |
| 12 | `git apply -R logs/fix.patch` | — | 0 |
| 13 | `cmake --build build --target zene JournalBeginGuardTest -j4` (reverted tree) | `build-5-reverted.log` | 0 |
| 14 | `ctest -R JournalBeginGuardTest --output-on-failure` (must FAIL) | `test-7-green-reverted.log` | 8 |
| 15 | `ctest -R ControlReversibilityTranscript --output-on-failure` (same LADSPA failure without my change) | `test-8-transcript-reverted.log` | 8 |
| 16 | `git apply logs/fix.patch` | — | 0 |
| 17 | `cmake --build build --target zene JournalBeginGuardTest -j4` | `build-6-restored.log` | 0 |
| 18 | `ctest -R JournalBeginGuardTest --output-on-failure` (must PASS) | `test-9-green-restored.log` | 0 |
| 19 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check.log` | 0 |
| 20 | the same gates again at the committed head (5 changed files, the report included) | `feature-check-final.log` | 0 |

Step 4b is rows 11-18: revert (`12`, `EXIT=0`), rebuild (`13`, `EXIT=0`), the test FAILS (`14`,
`EXIT=8`), re-apply (`16`, `EXIT=0`), rebuild (`17`, `EXIT=0`), the test PASSES (`18`, `EXIT=0`).
Row 15 is the control for the family's one red: `ControlReversibilityTranscript` needs the LADSPA
host plugin, which this build tree does not carry ("the LADSPA host plugin 'ladspaeffect' is not
in this build"), and it fails identically with the product change reverted, so it is
configuration, not this change. The six `Not Run` entries in row 8 are test executables this tree
had never built; four were built for row 10 and all pass (`ReversibilityContractTest`,
`ReversibilityUndoTest`, `JournallingObjectRestoreTest`, `RecordingRecoveryMenuTest`), and
`ControlArmReversibilityTest` / `ReversibilityUndoDeviceTest` are untouched by this change (no
arm or device code in the diff).

## Gates (step 5)

```
feature-check kads-4894-port (base 3f0657056, 4 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Unpiped exit code: `EXIT=0` (`logs/feature-check.log`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `logs/test-7-green-reverted.log`, `EXIT=8` — `FAIL! ... 'QFileInfo::exists(sidecar)' returned
  FALSE (undoing record.journal_begin REMOVED the journal that was already there ...)` and
  `FAIL! aFailedJournalRestoreIsReportedAsATypedRefusal() Actual (undone.errorKind): 1 Expected
  (ControlErrorKind::Refused): 5`. Restored: `logs/test-9-green-restored.log`, `EXIT=0`
  (1/1 passed), per-slot PASS lines in `logs/test-4-green-verbose.log`.
- **Deterministic.** No clock, sleep, thread or wait. The seam is `ControlRegistry::invoke` with
  `Engine::init(true)` and a `QTemporaryDir`; the "cannot write" case is injected by making the
  side-file path a directory (`QDir().mkpath(sidecar)`) so `QSaveFile` cannot commit — a
  filesystem state, not a race. The journal's `updated_utc` is the only time-derived field and is
  never compared; the undo is compared field by field through `recordingjournal::read`.
- **At the cause, complete.** Cause: the inverse was chosen without looking at whether a side
  file existed. Fixed where the choice is made, and every path into `journalBegin` was walked:
  (a) no journal (a fresh capture, and the inverse of `record.journal_finish`, which leaves no
  side file) → unchanged paired `record.recovery_discard`; (b) an interrupted capture → still
  refused, side file byte-identical (existing sha256 test still passes); (c) an unreadable side
  file → still refused; (d) the `restored` tombstone (this command is the inverse of
  `record.recovery_restore`, and of `record.recovery_place`, which writes the tombstone directly
  and records its own action step) → the new action step. Sibling commands in the files touched:
  `record.journal_update` (its inverse is `journal_update` itself, monotonic; untouched, its
  refusal is still locked by `tests/control-recording-recovery.py:322-326`),
  `record.journal_finish` (its inverse is `journal_begin` with no side file left behind → case
  (a), unchanged), `record.recovery_restore` (its inverse is `journal_begin` over the tombstone →
  case (d), which is now BETTER: a second undo puts the tombstone back instead of deleting it),
  `record.recovery_place` (already an action step; `RecordingRecoveryMenuTest` and
  `ControlRecordingRecovery` still pass), `record.recovery_discard` (`irreversible`, no inverse;
  `tests/control-recording-recovery.py:455` still sees `applies: command` for every begin in its
  own flow, which only ever begins over an absent side file), `record.recovery_get_state`
  (read-only).
- **No collateral damage.** No file format changed (`TakeJournal` and the side file's fields are
  the same; the undo writes the same contents back through the same writer), no project or saved
  data is involved at all, no limit or check was added or loosened, and no command id, argument
  schema or result schema changed — so `ControlCommandsSnapshot`, the README canary,
  `ReversibilityContractTest` and the socket transcripts are unaffected (rows 10 above). Undo is
  still one step: one command records one step, and the new step is on `ProjectJournal` with the
  command's own merge window, like `record.recovery_place`.
- **ALREADY-FIXED / FALSE-POSITIVE: not the verdict here** — the RED runs above are the product's
  own behaviour at this branch's head (`3f0657056d`) before the fix.
- **Sibling ask (`browser.*`).** The checker lists them because one of the two command files this
  fix touches is `src/core/ControlReversibilityTableSnapshot.cpp` — the A16 table — which NAMES
  every registered command, so its text yields every group. `git show HEAD --
  src/core/ControlReversibilityTableSnapshot.cpp` shows the only row this fix changed is
  `record.journal_begin`'s (plus the section preamble above it): no `browser.*` row, and no other
  group's row, is touched. The `record.*` siblings that are affected or deliberately unaffected are
  walked in the item above.
- **Proof manifest:** `~/.config/kads/zene/state/runs/4894-port.r2/logs/proof.json` — one
  `regression-test` artifact (`undoOfABeginOverARestoredJournalPutsItsContentsBack`, red EXIT=8,
  green EXIT=0) and one `state-sequence` artifact naming the same test and the five ordered
  journal states it drives (`in_progress` → `restored` → `in_progress` → `restored` → `in_progress`),
  required because the change is in `src/core/ControlCommandsRecording.cpp` (`src/core/*Record*`).
  The pre-submit check passed with no FAIL item: `logs/submit-check-2.log`, `RESULT: PASS - submit`.

## Other findings (not fixed here)

1. `record.recovery_restore`'s result schema does not declare `project` or `start_ticks`, but
   `takeJson()` emits them whenever the journal carries them (`src/core/ControlRecordingSupport.cpp`
   `journalStateJson`), so with `ZENE_CONTROL_CHECK_RESULTS=1` a restore of a journal that names a
   project is refused by the result check itself ("unexpected property 'project'"). Found because
   the first version of the new test carried those fields; the test now carries `track` (declared)
   and the gap is left to its own unit (`src/core/ControlCommandsRecordingRecovery.cpp:250-268`).
2. `TrackRecorder::arm()` writes a fresh journal unconditionally, so arming a capture over a take
   whose side file records progress overwrites it exactly as `record.journal_begin` did before
   cluster 2073. That is the capture path, not the agent surface, and needs its own decision
   (refuse to arm, or move the old side file aside) — same note as the 2073 report.
3. The `restored` journal written back by undoing `record.recovery_restore` still starts at
   `frames_on_disk` 0 (cluster 4896): `record.recovery_restore`'s inverse carries only `take`,
   `sample_rate` and `channels`, which `journalArgsSchema` cannot extend with a frame count without
   a params-schema change reserved by rule 8. `record.journal_finish`'s inverse has the same shape
   (cluster 4895).
