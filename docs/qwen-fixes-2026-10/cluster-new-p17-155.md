FIXED

# Cluster new-p17-155: a failed acknowledgement write must be reported

The finding was **REAL** on this branch. `lmms::safestart::acknowledge()` returned `void` and threw
away the result of `writeAcknowledged()`, and its one caller could not tell a written acknowledgement
from a failed one: the read-back it used was `acknowledged()`, which is
`QFileInfo::exists(acknowledgedPath())` (`src/core/SafeStart.cpp:444`) and answers TRUE for anything
occupying that name, including a directory. A session told `acknowledged: true` could therefore leave
the next launch starting SAFE.

## The finding, with the code it points at

| Where | What it said, and what was true |
|---|---|
| `src/core/SafeStart.cpp:267` | `writeAcknowledged()` - the write's own result, discarded by the caller. |
| `src/core/SafeStart.cpp:532-550` (before this fix; line 514 when the finding was filed) | `void acknowledge() { ... writeAcknowledged(acknowledgedPath()); }`: the result was not returned. |
| `include/SafeStart.h:288` (before: `void acknowledge();`) | the contract said nothing about a failed write, so no caller could ask. |
| `src/core/ControlCommandsSafeStartEdit.cpp:94-105` (before) | the caller, `safeStartHandleAcknowledge()`, read the effect back with `if (!acknowledged())` and returned a typed `Busy` refusal. That catches an unwritable working directory or a full disk (nothing is created), but **not** a path that exists and is not the file this module wrote: `QFileInfo::exists()` is true for a directory, so a directory occupying `zene-safe-start.acknowledged` blocked the write AND satisfied the read-back, and the command answered success with `next_launch: normal`. |
| `src/core/SafeStart.cpp:286-302` | `consumeAcknowledged()`: only a real `QFile::remove` counts as consumed, so the next launch could not consume the directory either - it started safe, exactly the outcome the reply denied. |
| `src/core/ControlCommandsCrash.cpp:209-214, 340-351` | the intended contract for this writer family, already in the tree: `crash.acknowledge_report` reads its own sentinel back as a **regular file that is not a symlink** (`isOfferedMarker`) and refuses `Busy` otherwise. `safestart.acknowledge` was the sibling that did not. |

The finding's own remedy - "Return and report the write result so the caller can show the failure" - is
what the fix does, at the cause.

## Test matrix (established before editing)

| Path | Case | Where it is proved |
|---|---|---|
| Normal | a safe session accepts the offer; the acknowledgement is written; the next launch is normal | `SafeStartTest::acknowledgeMakesTheNextLaunchNormal`, `ControlSuccessPathsTest::safeStartAcknowledgeNeedsTheOffer` (existing, still pass) |
| Refusal | an ordinary session has no offer to accept | `SafeStartTest::theAcknowledgeCommandRefusesOutsideASafeStart`, the same case in `ControlSuccessPathsTest` (existing) |
| Failure | the write cannot happen because a directory occupies the acknowledgement's name: the command must report a typed `Busy` refusal and the next launch must still be safe | **new** `SafeStartTest::theAcknowledgeCommandReportsAFailedWrite` (`tests/src/core/SafeStartTest.cpp:591`) |
| Exhaustion / limits | none added: `kMaxMarkerBytes`/`kMaxProjectPathBytes` untouched; no new cap or size check | `SafeStartTest::boundsTheMarkerCannotExceedItsCap` (existing) |
| Reconfiguration | `install()` on another directory resets the session context; a failed install leaves no stale snapshot | `SafeStartTest::failedInstallLeavesNoStaleSessionSnapshot`, `startupSequenceKeepsSuspectAcrossBothBeginCalls` (existing) |
| Audio thread | nothing here runs on it: the changed code is the control handler and a file write on the caller's thread. No allocation, lock, wait, I/O or signal was added to any process/render path (`feature_check` complexity/realtime rows PASS) | `tests/complexity-gate.sh --check` |
| Platforms | `QFileInfo::isFile()`/`isSymbolicLink()` are Qt 5.15 and Windows-portable; `QSaveFile` was already the writer. No Qt-6-only API, no POSIX-only call, no `std::filesystem` | hosted build rules; `feature_check` rows PASS |

The regression target and its dependencies exist: `include/SafeStart.h`, `src/core/SafeStart.cpp`,
`src/core/ControlCommandsSafeStartEdit.cpp`, the `SafeStartTest` target in `tests/CMakeLists.txt`
(ctest #124) and the module's public lifecycle (`install`/`beginSession`/`acknowledgedPath`).

## What was changed

1. **`include/SafeStart.h:283-288`** - the contract: `bool acknowledge();`, documented as returning the
   write's own result, false outside a safe session and false when the file could not be written, with
   the note that the file's PRESENCE is what the next launch reads.
2. **`src/core/SafeStart.cpp:532-550`** - the cause: `return writeAcknowledged(acknowledgedPath());`,
   and `return false` on the session guards, so the call answers whether the decision was recorded.
3. **`src/core/ControlCommandsSafeStartEdit.cpp:73-87, 112-125`** - the caller, kept consistent with
   the crash group's sibling: `const bool written = acknowledge();` plus a read-back that the file is a
   regular file and not a symlink (`isAcknowledgementFile`, mirroring `isOfferedMarker`), and one typed
   `Busy` refusal when either says the acknowledgement is not on disk. The refusal text and the error
   kind are the ones the command already used, so no result schema, description or snapshot changed.
4. **`tests/src/core/SafeStartTest.cpp:186-193, 583-620`** - the regression: `plantCrashedMarker()` (a
   fixed-content marker, no clock) and `theAcknowledgeCommandReportsAFailedWrite`.
5. **`tests/upstream-modifications.txt`** - the inherited test file's new entry with its reason.

Callers and siblings checked: `acknowledge()` has exactly one product caller
(`ControlCommandsSafeStartEdit.cpp:117`); the tests call it and ignoring a `bool` is legal, so
`SafeStartTest.cpp:549/574/662` are unchanged and still pass. `acknowledged()` and `consumeAcknowledged()`
keep their meaning (presence is the signal, only a real unlink consumes); `clear()` still reads its
removals back (`markerExists() || acknowledged()`), which is correct for a removal because
`QFile::remove()` fails on a directory; `safestart.get_state` is read-only and `safestart.set_skip`
touches no file, so neither needed a change. `crash.acknowledge_report` already had the stricter
read-back this fix adopts.

## Evidence

All commands ran from the worktree root, except `ctest`, which ran from `build/tests`. Every log is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-155.r1/logs`.

| Purpose | Command | Exit | Log |
|---|---|---:|---|
| Baseline build of the family (before any change) | `cmake --build build --target ControlSuccessPathsTest SafeStartTest SafeStartLoadPathTest PluginQuarantineMenuTest -j4` | 0 | `build-1-baseline.log` |
| Baseline `ControlSuccessPathsTest` (three pre-existing environment failures, see Other findings) | `ctest -R '^ControlSuccessPathsTest$' --output-on-failure` | 8 | `test-1-baseline.log` |
| Baseline `SafeStartTest` + `SafeStartLoadPathTest` (both pass, no change yet) | `ctest -R '^(SafeStartTest\|SafeStartLoadPathTest)$' --output-on-failure` | 0 | `test-2-baseline-safestart.log` |
| RED build (test only, product code untouched) | `cmake --build build --target SafeStartTest -j4` | 0 | `build-2-red.log` |
| **RED**: `theAcknowledgeCommandReportsAFailedWrite` fails - "a failed acknowledgement write was reported as an accepted offer" | `ctest -R '^SafeStartTest$' --output-on-failure` | **8** | `test-3-red.log` |
| GREEN build (fix in place; header changed, so every includer: `zene` + all four test targets) | `cmake --build build --target zene SafeStartTest SafeStartLoadPathTest PluginQuarantineMenuTest ControlSuccessPathsTest -j4` | 0 | `build-3-green.log` |
| **GREEN**: 3/3 family tests pass | `ctest -R '^(SafeStartTest\|SafeStartLoadPathTest\|PluginQuarantineMenuTest)$' --output-on-failure` | **0** | `test-4-green.log` |
| The new case named PASS in the verbose run | `ctest -R '^SafeStartTest$' -V` | 0 | `test-5-green-verbose.log` |
| `ControlSuccessPathsTest` after the fix: same 15 passed / 3 pre-existing environment failures as the baseline | `ctest -R '^ControlSuccessPathsTest$' --output-on-failure` | 8 | `test-6-green-successpaths.log` |
| Patch proof: the product change, reversed | `git diff -- include/SafeStart.h src/core/SafeStart.cpp src/core/ControlCommandsSafeStartEdit.cpp > .../fix.patch` | 0 | `fix.patch` |
| ...applied in reverse (only the test hunk stays) | `git apply -R .../fix.patch` | 0 | `rev-1-apply-reverse.log` |
| Rebuild without the fix | `cmake --build build --target SafeStartTest -j4` | 0 | `build-4-reverted.log` |
| **REVERSAL RED**: the same case fails again | `ctest -R '^SafeStartTest$' --output-on-failure` | **8** | `test-7-reverted-red.log` |
| Patch proof: the fix, restored | `git apply .../fix.patch` | 0 | `rev-2-apply.log` |
| Rebuild with the fix | `cmake --build build --target zene SafeStartTest SafeStartLoadPathTest PluginQuarantineMenuTest ControlSuccessPathsTest -j4` | 0 | `build-5-restored.log` |
| **RESTORED GREEN**: 3/3 family tests pass again | `ctest -R '^(SafeStartTest\|SafeStartLoadPathTest\|PluginQuarantineMenuTest)$' --output-on-failure` | **0** | `test-8-restored-green.log` |
| **Gates, all 8 rows PASS** | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-1.log` |

The gate table, copied from `gate-1.log`:

```text
feature-check kads-new-p17-155 (base 34b5e30a2, 5 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

The two failures the regression run produces, verbatim from the logs:

```text
test-3-red.log (before the fix):
FAIL!  : SafeStartTest::theAcknowledgeCommandReportsAFailedWrite() '!reply.ok' returned FALSE. (a failed acknowledgement write was reported as an accepted offer)
   Loc: [../../tests/src/core/SafeStartTest.cpp(608)]
Totals: 21 passed, 1 failed, 0 skipped, 0 blacklisted, 494ms ... EXIT=8

test-7-reverted-red.log (fix reversed, rebuilt):
FAIL!  : SafeStartTest::theAcknowledgeCommandReportsAFailedWrite() '!reply.ok' returned FALSE. (a failed acknowledgement write was reported as an accepted offer)
Totals: 21 passed, 1 failed, 0 skipped, 0 blacklisted, 608ms ... EXIT=8

test-5-green-verbose.log (with the fix):
124: PASS   : SafeStartTest::theAcknowledgeCommandReportsAFailedWrite()
EXIT=0
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** RED:
  `ctest -R '^SafeStartTest$'` → EXIT 8 (`test-3-red.log`, before any product edit). Reversed:
  `git apply -R fix.patch`, rebuilt (`build-4-reverted.log`, EXIT 0), `ctest -R '^SafeStartTest$'` →
  EXIT 8 (`test-7-reverted-red.log`). Restored: `git apply fix.patch` EXIT 0, rebuilt
  (`build-5-restored.log`, EXIT 0), `ctest -R '^(SafeStartTest|SafeStartLoadPathTest|PluginQuarantineMenuTest)$'`
  → EXIT 0 (`test-8-restored-green.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The crashed session is a marker
  file with fixed bytes (`plantCrashedMarker()`, `pid=4242`, `time_unix=1700000000`); the failure is a
  directory created at `acknowledgedPath()` before the call; nothing waits for a clock, a thread or a
  child process. The module's own lifecycle (`install`/`beginSession`) is the only state, on a
  `QTemporaryDir`.
- **The fix is at the cause and complete: every caller and sibling was checked.** The cause is the
  discarded write result, now returned (`src/core/SafeStart.cpp:547`) and consumed by the only product
  caller (`src/core/ControlCommandsSafeStartEdit.cpp:117-125`). `acknowledged()`/`consumeAcknowledged()`
  keep their meaning, so `beginSession()`'s consumption rule is unchanged; `clear()`
  (`ControlCommandsSafeStartEdit.cpp:177-186`) still reads its removals back and is correct for a
  removal (`QFile::remove` fails on a directory); `safestart.get_state` is read-only and
  `safestart.set_skip` writes no file. The crash group's `crash.acknowledge_report` already used the
  stricter regular-file read-back, which this fix now matches.
- **Sibling commands in the command files I changed.** `safestart.acknowledge` (fixed),
  `safestart.clear` (unchanged: reports `Busy` when either file survives the unlink; its existing case
  passes in `test-4-green.log`/`test-8-restored-green.log`), `safestart.get_state` (unchanged: reads
  both files and the switches, writes nothing), `safestart.set_skip` (unchanged: a process bool, no
  file I/O). All four are exercised by `SafeStartTest` and `ControlSurfaceReferenceTest`; no schema,
  description or reversibility row changed, so `commands_snapshot.json` and the snapshot canary are
  untouched.
- **No collateral damage: old projects and saved data still load as before, and no new limit or check
  hits another caller.** No save format, model, project or journal code was touched; the shipped
  writers' success paths are unchanged (a successful write returns true and leaves a regular file, so
  the read-back passes exactly as before). The only behaviour that changed is "a write that did not
  happen is now reported instead of claimed". `SafeStartLoadPathTest`, `PluginQuarantineMenuTest` and
  the existing `SafeStartTest` cases pass, and `ControlSuccessPathsTest` keeps its baseline result
  (15 passed / 3 pre-existing environment failures, `test-1-baseline.log` vs `test-6-green-successpaths.log`).
- **(ASK for ALREADY-FIXED/FALSE-POSITIVE)** Not claimed: the verdict is FIXED. For the record, the
  pre-fix read-back was not a false positive - `src/core/SafeStart.cpp:444`
  (`acknowledged()` = `QFileInfo::exists`) answers true for a directory, and the pre-fix handler
  (`ControlCommandsSafeStartEdit.cpp:99`) accepted it, which `test-3-red.log` shows.

## Other findings

- `ControlSuccessPathsTest` fails three cases on this machine before and after this change, for
  environment reasons unrelated to safe-start: `controllerFeedbackTakeoverAndTemplates` cannot write
  under `/home/kruzzzzy/Documents/Zene Studio/presets/controller-templates/`, and
  `failedBuiltInDocumentKeepsCurrentSession` / `failedBuiltInDocumentSaveKeepsCurrentSession` cannot
  `mkpath` their template directory. Counts are identical at baseline and after the fix (15 passed,
  3 failed: `test-1-baseline.log`, `test-6-green-successpaths.log`). Not fixed here.
