FIXED

# cluster new-p10-406 — Recorder thread creation failure leaves the file open

`src/core/TakeRecorder.cpp` `start()`: the take file is opened, then the disk-writer `std::thread` is
constructed with no handler, so a refused thread leaves the take open, the empty WAV on disk and
`m_lastTake` naming a take that recorded nothing. REAL, fixed at the cause, with a regression slot that
fails without the fix.

## Evidence for the verdict (read in this tree this session)

- `src/core/TakeRecorder.cpp:105` — `m_file = sf_open(...)` opens the take; the only failure branch is
  `:106-111` (`m_file == nullptr`).
- `src/core/TakeRecorder.cpp:117-126` (before the fix: `:105-107`) — `m_thread = std::thread([this] { writerLoop(); });`
  ran outside any `try`. `std::thread` construction throws `std::system_error` when the OS refuses a thread
  (`pthread_create` failing with EAGAIN/EACCES), so `start()` escaped with `m_file` open, the file it just created
  still on disk and `m_recording` false.
- Nothing closes that handle afterwards: `stop()` returns early at `src/core/TakeRecorder.cpp:145`
  (`if (!m_thread.joinable()) { return; }`), and `~TakeRecorder()` (`:60-64`) only reaches `stop()`, so it takes the
  same early return. A later successful `start()` overwrites `m_file` at `:105`, losing the handle.
- The only production caller, `src/core/ControlCommandsRecorder.cpp:88-91` (`plugin.record`), calls `start()` with no
  `try`: the throw left the handler instead of the `ControlErrorKind::Refused` it builds from `false` + `why`.
- The same defect in the sibling writer was already fixed this way: `src/core/audio/TrackRecorder.cpp:219-253` wraps
  `std::thread(&TrackRecorder::writerLoop, this)` in `try { … } catch (const std::system_error&)`, closes `m_sf`,
  removes the WAV that arm had created and returns false. `TakeRecorder::start()` had no equivalent.

## The fix

`src/core/TakeRecorder.cpp`:

- `:117-137` — the thread construction (and the test seam) is inside `try`; `catch (const std::system_error& failed)`
  closes `m_file`, clears it, removes the file this `start()` created (`QFile::remove(path)`, the same cleanup the
  `sf_open` failure at `:108` does), reports it through `why` and returns `false`.
- `:138` — `m_lastTake = path;` now runs only after the writer thread exists, so a refused start leaves the recorder's
  last take untouched (the contract `takeRefusesExistingFile` already asserts for the other refusals).
- `include/TakeRecorder.h:89-92` — `#ifdef LMMS_TESTING` seam `failNextWriterThreadStartForTesting()`, the same shape as
  `include/TrackRecorder.h:73-76` / `src/core/audio/TrackRecorder.cpp:46-58`, `:219-227`. It is compiled out of the
  product build and never on the audio path: it is read once inside `start()`, a control-thread call.
- `include/TakeRecorder.h:63-64` — `start()`'s doc comment now names the third refusal.

Nothing else changed: `push()`/`copyIn()` (`:157-200`), `stop()`, the registry, the saved `last-take` attribute and the
control commands are untouched, so saved projects load exactly as before and no command id moves.

## Test matrix

| Path | What proves it | Evidence |
| --- | --- | --- |
| Normal | `theInsertRecorderPassesItsInputThroughAndRecordsATake` still records 10 blocks through a live `EffectChain` and reads back a 2-channel 640-frame WAV | `test-12-family-final.log` (ReceiverEffectTest Passed) |
| Failure (thread refused) | new `takeSurvivesAWriterThreadThatCannotStart`: no `std::system_error` escapes, `start()` returns false, `recording()` false, `lastTake()` unchanged, `why` names the path, no file left | `test-11-green-final.log` (`PASS : …takeSurvivesAWriterThreadThatCannotStart()`) |
| Leak / "exhaustion" | negative control with the cleanup removed: the empty WAV stays and the slot fails at `!QFileInfo::exists(path)` | `test-8-negctl.log` |
| Reconfiguration / retry | after the refusal the same recorder starts on the same path and writes 640 frames; `takeRefusesExistingFile` still covers the existing-file, directory and nested-folder refusals | `test-11-green-final.log` (9 passed) |
| Callers | `plugin.record` (`ControlCommandsRecorder.cpp:88`) now gets `false` + `why`, the shape it already converts to `Refused`; `plugin.recorder_land` (`:102-106`) reads `lastTake()`/`QFileInfo::exists` and is unchanged; `src/gui/EffectDeviceMenu.cpp:152-161` drives the same command | code read |
| Audio thread | `push()`/`copyIn()` untouched; the seam and the `sf_close`/`QFile::remove` run only in `start()` on the control thread | `git diff` |
| Platforms | `<system_error>`/`<atomic>` only, `QFile::remove`, no POSIX call and no Qt-6-only API; guarded by `LMMS_TESTING` like the sibling | `git diff` |

## Regression test

`tests/src/core/ReceiverEffectTest.cpp:364-406`, slot `takeSurvivesAWriterThreadThatCannotStart` (the existing test file
for the InsertRecorder/TakeRecorder area). Deterministic: no sleep, timer, thread or wall clock — the failure is injected
by the seam (`TakeRecorder::failNextWriterThreadStartForTesting()` at `:380`), which throws the same
`std::system_error(std::errc::resource_unavailable_try_again)` the OS refusal produces.

States the slot drives, in order:

1. idle recorder: `recording()` false, `lastTake()` empty, nothing at the take path;
2. thread refused: `start()` returns false with `why` naming the path, no exception escapes, `recording()` false,
   `lastTake()` still empty, no file at the path;
3. thread allowed again: `start()` on the same path succeeds, 10 blocks pass the chain, `stop()` leaves a 2-channel
   640-frame WAV and `lastTake() == path`.

## Commands and exit codes (logs in `~/.config/kads/zene/state/runs/new-p10-406.r1/logs`)

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ReceiverEffectTest -j4` (test + seam, no fix) | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R ReceiverEffectTest --output-on-failure` | 8 | `test-1.log` |
| 3 | `cmake --build build --target zene ReceiverEffectTest insertrecorder -j4` (with the fix) | 0 | `build-2.log` |
| 4 | `cd build/tests && ctest -R ReceiverEffectTest` | 0 | `test-2.log` |
| 5 | `cd build/tests && ctest -V -R ReceiverEffectTest` | 0 | `test-3.log` |
| 6 | `cmake --build build --target DeviceDspTest EffectDeviceMenuTest -j4` | 0 | `build-3.log` |
| 7 | `cd build/tests && ctest -R 'ReceiverEffectTest\|EffectDeviceMenuTest\|DeviceDspTest' --output-on-failure` | 8 → then 0 | `test-4-family.log` (binaries not built yet), `test-5-family.log` |
| 8 | `git diff -- src/core/TakeRecorder.cpp include/TakeRecorder.h > $LOGS/fix.patch` | 0 | `step4b-3-diff.log` |
| 9 | `git apply -R $LOGS/fix.patch` | 0 | `step4b-3-diff.log` |
| 10 | `rm -f build/tests/ReceiverEffectTest; cmake --build build --target ReceiverEffectTest -j4` | 2 | `build-8-red-final.log` — `error: 'failNextWriterThreadStartForTesting' is not a member of 'lmms::TakeRecorder'` |
| 11 | `cd build/tests && ctest -R ReceiverEffectTest --output-on-failure` | 8 | `test-10-red-final.log` — `ReceiverEffectTest ... ***Not Run` |
| 12 | `git apply $LOGS/fix.patch` | 0 | `step4b-4-reapply.log` |
| 13 | `git diff -- src/core/TakeRecorder.cpp include/TakeRecorder.h \| cmp - $LOGS/fix.patch` | 0 | same log (`CMP-EXIT=0`) |
| 14 | `cmake --build build --target zene ReceiverEffectTest insertrecorder -j4` | 0 | `build-9-green-final.log` |
| 15 | `cd build/tests && ctest -V -R ReceiverEffectTest` | 0 | `test-11-green-final.log` — `PASS : ReceiverEffectTest::takeSurvivesAWriterThreadThatCannotStart()`, 9 passed |
| 16 | `cd build/tests && ctest -R 'ReceiverEffectTest\|EffectDeviceMenuTest\|DeviceDspTest' --output-on-failure` | 0 | `test-12-family-final.log` — 3/3 Passed |
| 17 | negative control: catch body reduced to `return false;`, `cmake --build … ReceiverEffectTest` | 0 | `build-6-negctl.log` |
| 18 | negative control run: `ctest -R ReceiverEffectTest --output-on-failure` | 8 | `test-8-negctl.log` — `FAIL! : …takeSurvivesAWriterThreadThatCannotStart() '!QFileInfo::exists(path)' returned FALSE` |
| 19 | restore the fix, rebuild, rerun | 0 / 0 | `build-7-restore.log`, `test-9-restore.log` |

The 4b cycle was run twice — once before and once after a doc-comment-only edit to `include/TakeRecorder.h` — with the
same result; the final `fix.patch` is the one from step 8 and the tree matches it byte for byte (step 13).

RED, in full: with the fix absent the slot fails at runtime (step 2: `'!escaped' returned FALSE`, the
`std::system_error` left `start()`); with the whole product change reverted the slot cannot even be built or run
(steps 10-11). With the fix it passes (step 15).

## Gates

`FEATURE_CHECK_LOG_DIR=$LOGS/gates-2 python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(`gates-2.log`, unpiped EXIT=0):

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

The same command was run again on the final tree (this report included) as `gates-3.log`, with the same table and
unpiped EXIT=0 — the bytes that produced it are the bytes committed.

Registration: `src/core/TakeRecorder.cpp` (`tests/fork-sources.txt:2266`), `include/TakeRecorder.h`
(`tests/fork-sources.txt:1437`) and `tests/src/core/ReceiverEffectTest.cpp` (`tests/fork-sources.txt:2963`) are already
registered fork-NEW paths; this change modifies three existing source/test files and adds none, and both registration
gates pass
(`gates-2.log`), so no list entry was added.

## Realtime, undo and commands

- Audio thread: `push()`/`copyIn()` are unchanged; the new code is in `start()` only. Nothing allocates, frees, locks,
  waits or logs where a period runs.
- Undo: no command and no undo step changed; `plugin.record` is still the non-mutating entry of
  `ControlReversibilityTableW3Devices.cpp:61`.
- No control command was added, so `commands_snapshot.json` and its canary are untouched.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted (`git apply -R`,
  `step4b-3-diff.log` EXIT=0): build `build-8-red-final.log` EXIT=2, run `test-10-red-final.log` EXIT=8. Re-applied
  (`step4b-4-reapply.log` EXIT=0, `cmp` EXIT=0): build `build-9-green-final.log` EXIT=0, run `test-11-green-final.log`
  EXIT=0 with the slot PASS. The runtime red (fix absent, seam present) is `test-1.log` EXIT=8, `'!escaped' returned
  FALSE`.
- **Deterministic.** No wall clock, sleep, thread or race in the slot. It injects the failure through the product's
  seam `TakeRecorder::failNextWriterThreadStartForTesting()` (`tests/src/core/ReceiverEffectTest.cpp:380`), which throws
  `std::system_error(std::errc::resource_unavailable_try_again)` exactly as a refused `pthread_create` does; the
  remaining measurements are file existence and the WAV frame count of a file written by `stop()`'s drained write.
- **Fix at the cause, callers and siblings checked.** `plugin.record` (`ControlCommandsRecorder.cpp:88-91`) now receives
  the documented `false` + `why`; `plugin.recorder_land` (`:102-106`) and the GUI menu
  (`src/gui/EffectDeviceMenu.cpp:152-161`) see `lastTake()` unchanged on a refusal, which is what they require. The
  sibling writer `src/core/audio/TrackRecorder.cpp:219-253` already had this catch and cleanup (its seam and test are
  `include/TrackRecorder.h:73-76`, `tests/src/core/MultiTrackRecorderTest.cpp:82-120`), so this fix follows that
  established shape rather than inventing a new one.
- **No collateral damage.** No serialization, model or command change; `last-take` still saves and loads the same way
  (`theInsertRecorderPassesItsInputThroughAndRecordsATake` asserts it), and every other refusal path in
  `takeRefusesExistingFile` still passes. The fix adds no limit or check that another caller could exceed: it only turns
  a thrown failure into the `false` + `why` its callers already handle.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the verdict is FIXED and the code above shows the missing handler.
- **Sibling commands.** No file under `ControlCommands*`/`ControlReversibilityTable*` was changed, so there is no
  sibling-command set from this diff; `plugin.record` and `plugin.recorder_land` were checked by hand as above.

## Other findings

- `src/core/AudioEngineProfiler.cpp:136-142` (`setOutputFile`) starts its writer thread with no handler either; it holds
  no file handle at that point and is outside this finding, so it was not changed.
- `TakeRecorder::stop()` (`src/core/TakeRecorder.cpp:153`) and `sf_close()` ignore the return value, as recorded for
  cluster 5276; unchanged here.
