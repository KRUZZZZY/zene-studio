FIXED

# cluster new-p10-406 — Recorder thread creation failure leaves the file open

`src/core/TakeRecorder.cpp` `start()`: the take file is opened, then the disk-writer `std::thread` is
constructed with no handler, so a refused thread leaves the take open, the empty WAV on disk and
`m_lastTake` naming a take that recorded nothing. REAL, fixed at the cause. Round 2 splits `start()`
so the fix no longer raises its cyclomatic complexity over the ratchet.

## Round 2 (review send-back: complexity ratchet)

The external check reported `RATCHET REGRESSION: new function over target: lmms::TakeRecorder::start (CCN 12)`
(`tests/complexity-gate.sh`). Reproduced on this tree — `lizard` is not installed here, so it was installed
into a throw-away venv inside this run's log folder (`venv/`, removed after measuring) and the real gate was run
with it on `PATH`:

- before the split: `PATH=$LOGS/venv/bin:$PATH bash tests/complexity-gate.sh --check` → EXIT=1 with
  `REGRESSION: new function over target: lmms::TakeRecorder::start@78-141@src/core/TakeRecorder.cpp (CCN 12)`
  (`gate-complexity-1.log`);
- after the split: same command → EXIT=0, `PASS (check mode: no regressions; baseline not written)`, no
  TakeRecorder line (`gate-complexity-2.log`).

The split (no behaviour change):

| Function | Role | CCN (lizard, `gate-complexity-3-lizard.log`) |
| --- | --- | --- |
| `TakeRecorder::start` (`src/core/TakeRecorder.cpp:78-103`) | the three steps in order, then the ring reset and `m_recording` | 6 (was 12) |
| `TakeRecorder::createTakeFile` (`:105-119`) | create the path with `NewOnly`, refusal text | 4 |
| `TakeRecorder::openTakeFile` (`:121-132`) | `sf_open`, remove the created file on failure | 3 |
| `TakeRecorder::startWriterThread` (`:134-158`) | `std::thread` in `try`, the catch that closes and removes the take | 5 |

The baseline (`tests/complexity-baseline.tsv`) was not touched, and no gate limit moved. The ring-index reset
stays where it was — before the writer thread exists (`src/core/TakeRecorder.cpp:89-95`, after `openTakeFile`
and before `startWriterThread`) — so the writer can never read a previous take's cursors.

Round 2 was re-proved end to end: the whole cluster's product diff against the base was reverted
(`step4b-1-diff.log`), the test could not build or run (`build-2-red.log` EXIT=2, `test-3-red.log` EXIT=8),
re-applied byte for byte (`step4b-2-reapply.log` EXIT=0, `cmp` EXIT=0), and passes again (`build-4-green.log`
EXIT=0, `test-5-green.log` EXIT=0, `test-6-family.log` EXIT=0). A fresh negative control (cleanup removed from
the new `startWriterThread`) fails at `!QFileInfo::exists(path)` (`test-4-negctl.log` EXIT=8), so the slot still
catches the leak itself, not just the missing seam.

## Evidence for the verdict (base 3436a808b6, the code the finding names)

- `src/core/TakeRecorder.cpp:93` (base) — `m_file = sf_open(...)` opens the take; the only failure branch is
  `:94-99` (`m_file == nullptr`).
- `src/core/TakeRecorder.cpp:106` (base) — `m_thread = std::thread([this] { writerLoop(); });` ran outside any
  `try`, after `m_lastTake = path` (`:105`) and before `m_recording.store(true)` (`:107`). `std::thread`
  construction throws `std::system_error` when the OS refuses a thread (`pthread_create` failing with
  EAGAIN/EACCES), so `start()` escaped with `m_file` open, the file it had just created still on disk and
  `m_recording` false.
- Nothing closed that handle afterwards: `stop()` returns early at base `:113`
  (`if (!m_thread.joinable()) { return; }`) and `~TakeRecorder()` only reaches `stop()`, so it took the same
  early return. A later successful `start()` overwrote `m_file` at `:93`, losing the handle.
- The only production caller, `src/core/ControlCommandsRecorder.cpp:88-91` (`plugin.record`), calls `start()`
  with no `try`: the throw left the handler instead of the `ControlErrorKind::Refused` it builds from
  `false` + `why`.
- The same defect in the sibling writer was already fixed this way: `src/core/audio/TrackRecorder.cpp:219-253`
  wraps `std::thread(&TrackRecorder::writerLoop, this)` in `try { … } catch (const std::system_error&)`, closes
  `m_sf`, removes the WAV that arm had created and returns false. `TakeRecorder::start()` had no equivalent.

## The fix (current tree)

`src/core/TakeRecorder.cpp`:

- `:134-158` — `startWriterThread()` constructs the writer thread inside `try`; `catch (const std::system_error&)`
  closes `m_file` (`:152`), clears it, removes the take this `start()` created (`QFile::remove(path)`, `:154`),
  reports it through `why` (`:155`) and returns false. `start()` returns its result at `:96-99`, so `m_lastTake`
  (`:100`) is only set for a take that really started.
- `:105-119` / `:121-132` — the file creation and the `sf_open` are the same code as before, unchanged in
  behaviour (the creation refusal still reports "already exists" without touching the file; the `sf_open`
  failure still removes the file it created).
- `include/TakeRecorder.h:89-92` — `#ifdef LMMS_TESTING` seam `failNextWriterThreadStartForTesting()`, the same
  shape as `include/TrackRecorder.h:73-76` / `src/core/audio/TrackRecorder.cpp:46-58`, `:219-227`. It is compiled
  out of the product build and never on the audio path: it is read once inside `startWriterThread()`, a
  control-thread call.
- `include/TakeRecorder.h:63-64` — `start()`'s doc comment names the third refusal; `:100-108` the three private
  steps.

Nothing else changed: `push()`/`copyIn()` (`:174-196`), `stop()` (`:160-172`), the registry, the saved
`last-take` attribute and the control commands are untouched, so saved projects load exactly as before and no
command id moves.

## Test matrix

| Path | What proves it | Evidence |
| --- | --- | --- |
| Normal | `theInsertRecorderPassesItsInputThroughAndRecordsATake` still records 10 blocks through a live `EffectChain` and reads back a 2-channel 640-frame WAV | `test-1.log`, `test-6-family.log` |
| Failure (thread refused) | `takeSurvivesAWriterThreadThatCannotStart`: no `std::system_error` escapes, `start()` returns false, `recording()` false, `lastTake()` unchanged, `why` names the path, no file left | `test-1.log` (`PASS : …takeSurvivesAWriterThreadThatCannotStart()`) |
| Leak / "exhaustion" | negative control with the cleanup removed: the empty WAV stays and the slot fails at `!QFileInfo::exists(path)` | `test-4-negctl.log` |
| Reconfiguration / retry | after the refusal the same recorder starts on the same path and writes 640 frames; `takeRefusesExistingFile` still covers the existing-file, directory and nested-folder refusals | `test-1.log` (9 passed) |
| Callers | `plugin.record` (`ControlCommandsRecorder.cpp:88`) gets `false` + `why`, the shape it already converts to `Refused`; `plugin.recorder_land` (`:102-106`) reads `lastTake()`/`QFileInfo::exists` and is unchanged; `src/gui/EffectDeviceMenu.cpp:152-161` drives the same command | code read |
| Audio thread | `push()`/`copyIn()` untouched; the seam, `sf_close` and `QFile::remove` run only in `start()`/`startWriterThread()` on the control thread | `git diff`, `gate-complexity-3-lizard.log` |
| Platforms | `<system_error>`/`<atomic>` only, `QFile::remove`, no POSIX call and no Qt-6-only API; guarded by `LMMS_TESTING` like the sibling | `git diff` |

## Regression test

`tests/src/core/ReceiverEffectTest.cpp:364-406`, slot `takeSurvivesAWriterThreadThatCannotStart` (the existing
test file for the InsertRecorder/TakeRecorder area). Deterministic: no sleep, timer, thread or wall clock — the
failure is injected by the seam (`TakeRecorder::failNextWriterThreadStartForTesting()` at `:380`), which throws
the same `std::system_error(std::errc::resource_unavailable_try_again)` an OS refusal produces.

States the slot drives, in order:

1. idle recorder: `recording()` false, `lastTake()` empty, nothing at the take path;
2. thread refused: `start()` returns false with `why` naming the path, no exception escapes, `recording()` false,
   `lastTake()` still empty, no file at the path;
3. thread allowed again: `start()` on the same path succeeds, 10 blocks pass the chain, `stop()` leaves a
   2-channel 640-frame WAV and `lastTake() == path`.

## Commands and exit codes (round 2, logs in `…/runs/new-p10-406.r2/logs`)

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 1 | `PATH=$LOGS/venv/bin:$PATH bash tests/complexity-gate.sh --check` (before the split) | 1 | `gate-complexity-1.log` — the CCN 12 regression |
| 2 | `PATH=$LOGS/venv/bin:$PATH bash tests/complexity-gate.sh --check` (after) | 0 | `gate-complexity-2.log` |
| 3 | `$LOGS/venv/bin/lizard src/core/TakeRecorder.cpp` | 0 | `gate-complexity-3-lizard.log` — start 6, steps 4/3/5 |
| 4 | `cmake --build build --target zene ReceiverEffectTest insertrecorder DeviceDspTest EffectDeviceMenuTest -j4` | 0 | `build-1.log` |
| 5 | `cd build/tests && ctest -V -R ReceiverEffectTest` | 0 | `test-1.log` — slot PASS, 9 passed |
| 6 | `cd build/tests && ctest -R 'ReceiverEffectTest\|EffectDeviceMenuTest\|DeviceDspTest' --output-on-failure` | 0 | `test-2-family.log` — 3/3 |
| 7 | `git diff 3436a808b6 -- src/core/TakeRecorder.cpp include/TakeRecorder.h > $LOGS/fix.patch` | 0 | `step4b-1-diff.log` |
| 8 | `git apply -R $LOGS/fix.patch` | 0 | `step4b-1-diff.log` |
| 9 | `rm -f build/tests/ReceiverEffectTest; cmake --build build --target ReceiverEffectTest -j4` | 2 | `build-2-red.log` — `error: 'failNextWriterThreadStartForTesting' is not a member of 'lmms::TakeRecorder'` |
| 10 | `cd build/tests && ctest -R ReceiverEffectTest --output-on-failure` | 8 | `test-3-red.log` — `ReceiverEffectTest ... ***Not Run` |
| 11 | `git apply $LOGS/fix.patch` and `git diff 3436a808b6 -- … \| cmp - $LOGS/fix.patch` | 0 / 0 | `step4b-2-reapply.log` |
| 12 | negative control: cleanup removed from `startWriterThread`, `cmake --build … ReceiverEffectTest` | 0 | `build-3-negctl.log` |
| 13 | negative control run: `ctest -R ReceiverEffectTest --output-on-failure` | 8 | `test-4-negctl.log` — `FAIL! : …takeSurvivesAWriterThreadThatCannotStart() '!QFileInfo::exists(path)' returned FALSE` |
| 14 | restore (`cmp` against `fix.patch`), `cmake --build build --target zene ReceiverEffectTest insertrecorder -j4` | 0 | `build-4-green.log` |
| 15 | `cd build/tests && ctest -V -R ReceiverEffectTest` | 0 | `test-5-green.log` — slot PASS |
| 16 | `cd build/tests && ctest -R 'ReceiverEffectTest\|EffectDeviceMenuTest\|DeviceDspTest' --output-on-failure` | 0 | `test-6-family.log` — 3/3 |
| 17 | `PATH=$LOGS/venv/bin:$PATH FEATURE_CHECK_LOG_DIR=$LOGS/gates-1 python3 …/feature_check.py <worktree>` | 0 | `gates-1.log` — all eight PASS |

Round 1's logs (`…/runs/new-p10-406.r1/logs`) hold the same red/green cycle for the fix before the split: the
runtime red with the seam present and the fix absent (`test-1.log` EXIT=8, `'!escaped' returned FALSE`) and the
green runs.

## Gates

`gates-1.log` (round 2, lizard on `PATH`, unpiped EXIT=0):

```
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

Registration: `src/core/TakeRecorder.cpp` (`tests/fork-sources.txt:2266`), `include/TakeRecorder.h`
(`tests/fork-sources.txt:1437`) and `tests/src/core/ReceiverEffectTest.cpp` (`tests/fork-sources.txt:2963`) are
already registered fork-NEW paths; this change modifies existing files and adds none, so no list entry was
needed.

## Realtime, undo and commands

- Audio thread: `push()`/`copyIn()` are unchanged; the new code is in `start()`/`startWriterThread()` only.
  Nothing allocates, frees, locks, waits or logs where a period runs.
- Undo: no command and no undo step changed; `plugin.record` is still the non-mutating entry of
  `ControlReversibilityTableW3Devices.cpp:61`.
- No control command was added, so `commands_snapshot.json` and its canary are untouched.

## Self-check

- **Round 2 send-back (complexity ratchet) is fixed at the cause, not re-anchored.** `TakeRecorder::start` went
  from CCN 12 to 6 by splitting it into three named steps (4, 3 and 5); `tests/complexity-baseline.tsv` and every
  gate limit are untouched — the product diff against the base names only `include/TakeRecorder.h` and
  `src/core/TakeRecorder.cpp` beside round 1's `tests/src/core/ReceiverEffectTest.cpp` (`fix.patch`). The gate was run with the real tool before (EXIT=1, the reported line) and after
  (EXIT=0): `gate-complexity-1.log`, `gate-complexity-2.log`, with per-function figures in
  `gate-complexity-3-lizard.log`.
- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted with `git apply -R`
  of the whole cluster's product diff against base (`step4b-1-diff.log` EXIT=0): build `build-2-red.log` EXIT=2,
  run `test-3-red.log` EXIT=8. Re-applied (`step4b-2-reapply.log` EXIT=0, `cmp` EXIT=0): build
  `build-4-green.log` EXIT=0, run `test-5-green.log` EXIT=0 with the slot PASS. The leak assertion itself is
  proven by the negative control (`test-4-negctl.log` EXIT=8).
- **Deterministic.** No wall clock, sleep, thread or race in the slot. It injects the failure through the
  product's seam `TakeRecorder::failNextWriterThreadStartForTesting()`
  (`tests/src/core/ReceiverEffectTest.cpp:380`), which throws
  `std::system_error(std::errc::resource_unavailable_try_again)` exactly as a refused `pthread_create` does; the
  remaining measurements are file existence and the WAV frame count of a file written by `stop()`'s drained
  write.
- **Fix at the cause, callers and siblings checked.** `plugin.record` (`ControlCommandsRecorder.cpp:88-91`) now
  receives the documented `false` + `why`; `plugin.recorder_land` (`:102-106`) and the GUI menu
  (`src/gui/EffectDeviceMenu.cpp:152-161`) see `lastTake()` unchanged on a refusal, which is what they require.
  The sibling writer `src/core/audio/TrackRecorder.cpp:219-253` already had this catch and cleanup (its seam and
  test are `include/TrackRecorder.h:73-76`, `tests/src/core/MultiTrackRecorderTest.cpp:82-120`), so this fix
  follows that established shape.
- **No collateral damage.** No serialization, model or command change; `last-take` still saves and loads the same
  way (`theInsertRecorderPassesItsInputThroughAndRecordsATake` asserts it), every refusal path in
  `takeRefusesExistingFile` still passes, and the split preserves the original ordering (file creation, open,
  ring reset, thread start, publish `m_recording`). The fix adds no limit or check that another caller could
  exceed: it turns a thrown failure into the `false` + `why` its callers already handle.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the verdict is FIXED and the base code above shows the
  missing handler.
- **Sibling commands.** No file under `ControlCommands*`/`ControlReversibilityTable*` was changed, so there is no
  sibling-command set from this diff; `plugin.record` and `plugin.recorder_land` were checked by hand as above.
- **Tooling note.** `lizard` is not installed on this box; it was installed into a venv under this run's log
  folder (`venv/`) only to measure CCN and run Gate 4, then removed. The repo's own gate and baseline are
  unchanged.

## Other findings

- `src/core/AudioEngineProfiler.cpp:136-142` (`setOutputFile`) starts its writer thread with no handler either; it
  holds no file handle at that point and is outside this finding, so it was not changed.
- `TakeRecorder::stop()` (`src/core/TakeRecorder.cpp:170`) and `sf_close()` ignore the return value, as recorded
  for cluster 5276; unchanged here.
