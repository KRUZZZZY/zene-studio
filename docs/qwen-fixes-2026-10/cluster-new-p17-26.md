FIXED

# cluster new-p17-26 — `record.remaining` reported a negative time for an unready volume

Finding (Luna's patrol, historical line 150 of `src/core/ControlCommandsRecordTools.cpp`): the handler
checked `QStorageInfo::isValid()` but neither `isReady()` nor the sign of `bytesAvailable()`, so a valid
storage entry that is not ready reported `bytesAvailable() == -1` and `record.remaining` answered negative
free bytes and negative seconds as a success.

## Verdict: REAL

Code, at the branch's base (`34b5e30a2`), read with `git show HEAD:src/core/ControlCommandsRecordTools.cpp`:

- `src/core/ControlCommandsRecordTools.cpp:157-158` — `const QStorageInfo storage(it.key()); if (!storage.isValid())`
  was the whole gate: validity only.
- `src/core/ControlCommandsRecordTools.cpp:169` — `entry.freeBytes = storage.bytesAvailable();` was taken as the
  volume's budget with no check on its sign.
- `src/core/ControlCommandsRecordTools.cpp:200-205` — `const double here = it->freeBytes / (bytesPerRoute * routes);`
  then `if (!seen || here < seconds)` and `free = it->freeBytes`: with `freeBytes == -1`, `here` is negative, so the
  unmeasurable volume always wins the "least room" comparison and the reply becomes
  `success({seconds: <negative>, free_bytes: -1, ...})`.

Qt 6.12 contract (read this session with `qt_documentation_read` on `qstorageinfo.html`, members `isValid`,
`isReady`, `bytesAvailable`):

- `isValid()` — "true if the QStorageInfo specified by rootPath exists and is mounted correctly";
- `isReady()` — "true if the current filesystem is ready to work; false otherwise … Note that
  bytesTotal(), bytesFree(), and bytesAvailable() will return invalid data until the volume is ready";
- `bytesAvailable()` — "Returns -1 if QStorageInfo object is not valid."

So "valid" does not imply "measurable": a mounted volume with no media or a stale mount is valid, not ready, and
reports `-1`.

The intended contract is refusal, not a negative number, and it is already written twice in the tree:

- the same handler refuses a place it cannot measure at all — "cannot measure the volume holding '%1'",
  `src/core/ControlCommandsRecordTools.cpp:185-192` ("A place whose volume cannot be measured is refused rather
  than dropped from the answer");
- the GUI readout that displays this command is written for exactly that refusal —
  `src/gui/shell/TransportReadouts.cpp:302-303`: `if (seconds < 0.0) { return QObject::tr("-"); }  // the command
  refused: a volume it could not measure` (declared `include/TransportReadouts.h:109-113`).

## The fix (at the cause)

1. `src/core/ControlRecordingSupport.cpp:398-425` — new `control::readVolume(path)` reads the whole entry once
   (`isValid`, `isReady`, `bytesAvailable`, `device`, `rootPath`) into `control::VolumeReading`
   (`include/ControlRecordingSupport.h:187-207`). The platform question now lives in the support unit, as the
   header already does for the filesystem identity ("instead of in the command's handler, where no test could
   reach it", `include/ControlRecordingSupport.h:153-160`).
2. `src/core/ControlCommandsRecordTools.cpp:159-164` — the gate is the reading, not validity alone:
   `if (!reading.valid || !reading.ready || reading.freeBytes < 0)` → the existing refusal path (typed `Refused`,
   "cannot measure the volume holding '%1'"). `entry.freeBytes` is then always a number of bytes.
3. `include/ControlRecordingSupport.h:209-212` + `src/core/ControlRecordingSupport.cpp:417-423` — the test seam
   `control::setVolumeReadingForTest(active, ready, freeBytes)`, in the record group's established shape
   (`setRecoveredTakeFailsForTest`, `include/ControlRecordingSupport.h:213-216`). Inactive by default, never set by
   product code.

A zero reading is still a reading: `freeBytes == 0` is answered (`seconds 0`, `free_bytes 0`), only `-1`/not-ready
is refused. No command was added, no schema changed, no reply key changed.

## The regression test

`RecordToolsTest::anUnmeasurableVolumeIsRefused` — declared `tests/src/core/RecordToolsTest.cpp:202-206`,
defined `tests/src/core/RecordToolsTestParts1.h:321-367`. Four states, all through the registered command
(`record.arm_track` then `record.remaining`), with the seam as the only injected value:

1. valid but not ready, `-1` free bytes → must be `Refused`, refusal names the take directory, no negative
   `seconds`.
2. ready, `-1` free bytes (the "cannot measure" reading) → must be `Refused`, no negative `free_bytes`.
3. ready, `0` free bytes (a full volume) → must be answered: `free_bytes == 0.0`, `seconds == 0.0`.
4. seam off → the host's own volume is measured, `directory ==` the take directory and
   `seconds == free_bytes / (rate * 3)` for the one armed route.

Determinism: no clock, no sleep, no thread. The seam is set and cleared synchronously around each call in one
thread, and a `qScopeGuard` clears it even when an assertion fails. States 3 and 4 are the guard against an
over-broad fix (a `<= 0` test would fail state 3) and against a seam that does not stop (state 4).

## Test matrix

| Path | What it drives | Result |
| --- | --- | --- |
| normal | state 4 of the new test; `theRemainingRecordTime`, `theRemainingTimeMeasuresWhereTheArmedRoutesWrite`, `armedRoutesOnOneVolumeShareItsFreeSpace`, `armedRoutesOnSameFilesystemCoalesce` (RecordToolsTest, unchanged) | pass |
| failure (the bug) | states 1 and 2 of the new test: not ready / `-1` free bytes | refused, typed `Refused` |
| exhaustion | state 3 of the new test: `0` free bytes on a ready volume | answered with `0` |
| reconfiguration | states 3 → 4 of the new test: seam on, off, then the real volume re-measured | pass |
| audio thread | nothing added to any render/process path: `readVolume` is called only from `record.remaining`'s handler (control thread); no allocation, lock, wait, I/O or signal added; `RecorderTaps`, `Mixer`, `Song` untouched | by construction |
| platforms | `QStorageInfo::isReady()`/`bytesAvailable()` are Qt 5.15 and Qt 6 API (the docs page read is the Qt 6 one; both members exist in Qt 5). `VolumeReading` is plain C++20; no POSIX-only call added to product code (`filesystemIdentityKey`'s `::stat` is pre-existing and guarded by `#ifndef _WIN32`) | not built on Windows here; stated, not claimed |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-26.r1/logs`.

Baseline before any change (build tree current):

```
cmake --build build --target zene RecordToolsTest -j4 > logs/build-1.log 2>&1            EXIT=0
cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure > logs/test-1-baseline.log 2>&1
                                                                                         EXIT=0 (1/1 passed)
```

RED, with the seam in the product but the handler still trusting `bytesAvailable()`
(`build-2-seam.log`, `test-2-red.log`):

```
cmake --build build --target zene RecordToolsTest -j4 > logs/build-2-seam.log 2>&1        EXIT=0
cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure > logs/test-2-red.log 2>&1
                                                                                         EXIT=8
  FAIL!  : RecordToolsTest::anUnmeasurableVolumeIsRefused() Compared values are not the same
     Actual   (notReady.errorKind)       : 0
     Expected (ControlErrorKind::Refused): 5
     Loc: [../../tests/src/core/RecordToolsTestParts1.h(335)]
  Totals: 28 passed, 1 failed, 0 skipped, 0 blacklisted
```

GREEN with the fix (`build-3-green.log`, `build-4-routes.log`, `test-4-green-family.log`, `test-5-verbose.log`):

```
cmake --build build --target zene RecordToolsTest RecordToolsNoEngineTest -j4 > logs/build-3-green.log 2>&1
                                                                                         EXIT=0
cd build/tests && ctest -R '^(RecordToolsTest|RecordToolsNoEngineTest|ControlRecordingRoutesTest)$' \
    --output-on-failure > logs/test-3-green.log 2>&1                                      EXIT=8
```

`RecordToolsTest` and `RecordToolsNoEngineTest` passed there; `ControlRecordingRoutesTest` was **Not Run** because
its binary had not been built yet in this tree — my mistake, not a regression. Built and rerun:

```
cmake --build build --target ControlRecordingRoutesTest -j4 > logs/build-4-routes.log 2>&1  EXIT=0
cd build/tests && ctest -R '^(RecordToolsTest|RecordToolsNoEngineTest|ControlRecordingRoutesTest)$' \
    --output-on-failure > logs/test-4-green-family.log 2>&1                                EXIT=0
  1/3 ControlRecordingRoutesTest ... Passed   2/3 RecordToolsTest ... Passed   3/3 RecordToolsNoEngineTest ... Passed
  100% tests passed out of 3
cd build/tests && ctest -R '^RecordToolsTest$' -V > logs/test-5-verbose.log 2>&1           EXIT=0
  364: PASS   : RecordToolsTest::anUnmeasurableVolumeIsRefused()
  364: Totals: 29 passed, 0 failed, 0 skipped, 0 blacklisted
```

Step 4b, literal form — the whole product patch reversed:

```
git diff -- include/ControlRecordingSupport.h src/core/ControlRecordingSupport.cpp \
    src/core/ControlCommandsRecordTools.cpp > logs/fix.patch                              PATCH_EXIT=0
git apply -R logs/fix.patch                                                              REVERSE_EXIT=0
cmake --build build --target zene RecordToolsTest -j4 > logs/build-5-4b-full-reverted.log 2>&1
                                                                                         BUILD_EXIT=2
cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure \
    > logs/test-6-4b-full-reverted.log 2>&1                                              TEST_EXIT=0
```

`BUILD_EXIT=2` is `../../tests/src/core/RecordToolsTestParts1.h:328:58: error: 'setVolumeReadingForTest' is not a
member of 'lmms::control'` — the test needs the seam, so reversing everything makes it uncompilable. `TEST_EXIT=0`
there is the **stale binary** ctest ran because the link never happened: it proves nothing, and I do not count it.

Step 4b, the form that proves the test catches the bug — only the handler hunk reversed, seam kept, so the
binary is real (`build-6`, `test-7`, `build-7`, `test-8`):

```
git diff -- src/core/ControlCommandsRecordTools.cpp > logs/fix-handler.patch              PATCH_EXIT=0
git apply -R logs/fix-handler.patch                                                      REVERSE_EXIT=0
cmake --build build --target zene RecordToolsTest -j4 > logs/build-6-4b-handler-reverted.log 2>&1
                                                                                         BUILD_EXIT=0
cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure \
    > logs/test-7-4b-handler-reverted.log 2>&1                                           TEST_EXIT=8
  FAIL!  : RecordToolsTest::anUnmeasurableVolumeIsRefused() Compared values are not the same
     Actual   (notReady.errorKind)       : 0
     Expected (ControlErrorKind::Refused): 5
     Loc: [../../tests/src/core/RecordToolsTestParts1.h(335)]
  Totals: 28 passed, 1 failed, 0 skipped, 0 blacklisted
git apply logs/fix-handler.patch                                                         APPLY_EXIT=0
cmake --build build --target zene RecordToolsTest -j4 > logs/build-7-green-restored.log 2>&1
                                                                                         BUILD_EXIT=0
cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure \
    > logs/test-8-4b-green.log 2>&1                                                      TEST_EXIT=0
```

After the report-only comment edit in `readVolume`, everything was rebuilt and rerun
(`build-8-final.log`, `test-9-final-family.log`):

```
cmake --build build --target zene RecordToolsTest RecordToolsNoEngineTest ControlRecordingRoutesTest -j4 \
    > logs/build-8-final.log 2>&1                                                        BUILD_EXIT=0
cd build/tests && ctest -R '^(RecordToolsTest|RecordToolsNoEngineTest|ControlRecordingRoutesTest)$' \
    --output-on-failure > logs/test-9-final-family.log 2>&1                               TEST_EXIT=0 (3/3 passed)
```

Gates (`gates-3-with-lizard.log`):

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> \
    > logs/gates-3-with-lizard.log 2>&1                                                  GATE_EXIT=0
  PASS fork-sources | PASS all-sources-reproduce | PASS no-upstream-regression | PASS check-namespace
  PASS no-tautology | PASS doc-figures | PASS complexity | PASS file-length    RESULT: PASS
```

The complexity gate's tool, `lizard`, is not installed for this box's system python (`python3 -c "import lizard"` →
`ModuleNotFoundError`; `tests/complexity-gate.sh --check` → exit 2 with "lizard is not installed", recorded as
`gates-1.log` PASS from an earlier run and `gates-2-final.log` FAIL "the gate itself failed" — that FAIL is the tool,
not my code). Neither a system install (PEP 668) nor a user install is possible here: `pip install --user
--break-system-packages lizard` fails with `[Errno 30] Read-only file system: '/home/kruzzzzy/.local/lib'`
(`logs/pip-user-lizard.log`, PIP_USER_EXIT=1). I therefore measured through a throwaway venv and put its `bin` first
on `PATH` for the run: `python3 -m venv ~/.cache/zene-tmp/venv-p17-26 && pip install lizard` (`logs/venv-1.log`,
VENV_EXIT=0, PIP_EXIT=0). With the gate really measuring 29108 functions (`build/feature-check/complexity.log`) it
reports no new item in my files; lizard's own numbers for the functions this patch adds
(`logs/complexity-measure.log`, MEASURE_EXIT=0): `readVolume` CCN 2, `setVolumeReadingForTest` CCN 1, `groupByVolume`
CCN 6, `anUnmeasurableVolumeIsRefused` CCN 1 — all ≤ 10. To re-run the gate the same way:

```
PATH=/home/kruzzzzy/.cache/zene-tmp/venv-p17-26/bin:$PATH \
    python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
```

That venv is a tool install, not a scratch tree, and it is left in place for the re-run; without it on `PATH` the
complexity row reads "the gate itself failed (exit 2, no REGRESSION line)", which is the missing tool, not a new
item in my files.

Note on `gates-1.log`: it also read `PASS complexity`, before the tool disappeared from the box's python. I report
both runs; `gates-3-with-lizard.log` is the one with a real measurement behind it.

## Self-check

Answers to the completion check's ASK items.

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   `logs/test-7-4b-handler-reverted.log` EXIT=8 (`notReady.errorKind` 0 vs `Refused` 5, at
   `RecordToolsTestParts1.h:335`) with the handler hunk reversed and the seam kept; `logs/test-8-4b-green.log`
   EXIT=0 restored. The same test also failed at the assertion before the fix existed at all
   (`logs/test-2-red.log` EXIT=8, same line). The literal full-product reversal is recorded too
   (`logs/build-5-4b-full-reverted.log` BUILD_EXIT=2, the test cannot compile without the seam; the stale-binary
   run after it, `logs/test-6-4b-full-reverted.log` TEST_EXIT=0, proves nothing and is not counted).
2. **The test is deterministic.** No wall-clock, no sleep, no thread. The values are injected through
   `control::setVolumeReadingForTest` (`include/ControlRecordingSupport.h:209-212`), set and cleared around each
   call on the test's own thread, with a `qScopeGuard` that clears it even when an assertion fails. Nothing in the
   test reads the host's free space for the failing states; state 4 reads it, and asserts only the ratio
   `seconds == free_bytes / (rate * 3)`, which is exact for whatever the host reports.
3. **The fix is at the cause and complete; every caller and sibling checked.** `readVolume` has one caller,
   `groupByVolume` (`src/core/ControlCommandsRecordTools.cpp:159`); `groupByVolume` has one caller, `remaining`
   (`:188`); `record.remaining` is the only command that measures free space (`grep` for `QStorageInfo` in `src/`:
   the only other user is `src/gui/modals/FileDialog.cpp:93`, the file dialog's places list, which does not read
   free bytes and is not part of this contract — untouched). The `transport.*` and other `record.*` commands in the
   same file (`transport.metronome_options`, `transport.punch_here` → `transport.punch_get_state`/`punch_set`/
   `punch_clear`, `record.route_source`, `record.arm_track`) do not read a volume reading at all, so none is
   affected; the shared helper is new and used only by `record.remaining`. The reply's keys are unchanged, so the
   GUI readout (`src/gui/shell/TransportReadouts.cpp:300-310`) and the socket surface see the same shape, with the
   refusal it was already written for.
4. **No collateral damage.** Only readings are gated: a ready volume with `0` free bytes is still answered
   (`free_bytes 0.0`, `seconds 0.0`, state 3 of the new test), so a full disk is not turned into a refusal; every
   path that already worked keeps its answer (state 4, plus the existing remaining-time tests
   `theRemainingRecordTime`, `theRemainingTimeMeasuresWhereTheArmedRoutesWrite`,
   `armedRoutesOnOneVolumeShareItsFreeSpace`, `armedRoutesOnSameFilesystemCoalesce`,
   `armedRoutesOnIndependentMountsDoNotShare`, `armedRoutesOnOneFilesystemUnderTwoMountPointsShareItsFreeSpace`,
   `theBudgetKeyIsTheFilesystemIdentity` — all passing in `logs/test-9-final-family.log`).
   No save format, project file, journal or reply key changed — the patch touches no persisted data. Refusing a
   not-ready volume removes an answer that was never usable (negative seconds), and the GUI shows "-" for it by
   design (`TransportReadouts.cpp:303`).
5. **Verdict evidence for ALREADY-FIXED / FALSE-POSITIVE.** Not claimed: the verdict is FIXED, with the pre-fix
   code at `34b5e30a2:src/core/ControlCommandsRecordTools.cpp:157-169` and `:200-205` quoted above.
6. **Sibling commands in the command files I changed.** The check lists the `record.*` group, because
   `src/core/ControlCommandsRecordTools.cpp` is one of the files the patch touches. None of them reads a volume
   reading: `readVolume` has a single caller in the whole tree (`groupByVolume`,
   `src/core/ControlCommandsRecordTools.cpp:159`), and that has a single caller (`remaining`, `:188`), which is the
   handler of `record.remaining` alone. By command:
   - `record.remaining` — the fixed one: refuses a valid-but-not-ready volume and a `-1` reading.
   - `record.arm_track` — chooses the take path (`takePathArg`, `ControlRecordingSupport.cpp`), reserves a file
     name, never measures free space; the budget query is a later, separate call. Unaffected.
   - `record.disarm_track`, `record.disarm_all` — clear arming flags; `record.get_state`, `record.input_get_state`,
     `record.input_set` — read/report the recorder and the input path (`recorderJson`, `inputPathJson`), no disk
     measurement. Unaffected.
   - `record.journal_begin`, `record.journal_finish`, `record.journal_update`, `record.recovery_get_state`,
     `record.recovery_place`, `record.recovery_restore`, `record.recovery_discard` — the take journal and its
     recovery; they read and write journal files but ask for no free-space reading. Unaffected.
   - `record.midi_capture_status`, `record.midi_capture_commit` — MIDI capture state. Unaffected.
   - `transport.metronome_options`, `transport.punch_here` (and the `transport.punch_get_state` / `punch_set` /
     `punch_clear` handlers they run) — also in the changed file, but they touch the metronome and the punch region,
     not the budget. Unaffected.
   The one reply shape that changed is `record.remaining`'s for a volume it cannot measure (a refusal instead of a
   negative success); its keys are unchanged for every answer it still gives.

## Other findings

- The box's system python has no `lizard`, so `tests/complexity-gate.sh --check` exits 2 and `feature_check.py`
  reports `FAIL complexity — the gate itself failed`. That is the gate's tool, not a regression in my files; I
  measured with a venv as described. Another lane may want `lizard` installed for this box.
- `RecordToolsTest::armedRoutesOnIndependentMountsDoNotShare` (pre-existing) uses `QSKIP` for host-dependent cases;
  I did not touch it, and the new test adds no skip.
