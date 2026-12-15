FIXED

# Cluster 5297 — an unreadable crash marker is treated as absent

## Verdict

REAL, and fixed. `readMarker()` established that the marker existed and then threw
that fact away when the open failed, so `beginSession()` read an unreadable marker
as "the previous run exited cleanly" and disabled safe-start — the one launch that
needs it.

## The contract that was violated

- `src/core/SafeStart.cpp:22-26` (file header): "a missing, unreadable, corrupt or
  partly-malformed marker must degrade to 'the previous run did not exit cleanly' —
  which is the SAFE reading … The marker's CONTENT is a diagnostic; its PRESENCE is
  the signal."
- `include/SafeStart.h:153`: `SessionRecord::present` is "True when a marker was
  actually on disk (i.e. this record is real)", and `include/SafeStart.h:225`:
  `lastSession()` reports "present=false when there was no marker". A marker that
  is on disk but unreadable is therefore present, by the header's own words.
- The module's own pre-existing inconsistency proves it without the docs: before
  `beginSession()`, `previousRunExitedCleanly()` answers from the disk
  (`src/core/SafeStart.cpp:453-462`, `!markerExists()`), which is **false** for a
  marker that exists but cannot be opened. After `beginSession()` the same
  question answered **true** — one fact, two answers depending on when you ask.

## The defect (pre-fix)

`src/core/SafeStart.cpp:230-235` before the change:

```cpp
SessionRecord readMarker(const std::string& path)
{
	SessionRecord record;
	if (!pathExists(path)) { return record; }
	QFile file(QString::fromStdString(path));
	if (!file.open(QIODevice::ReadOnly)) { return record; }   // present stays false
```

`beginSession()` then latches the false: `s.previous = readMarker(marker)`
(line 395), `s.markerWasPresent = s.previous.present` (396),
`s.previousRunMarkerFound = s.previous.present` (399), and the decision
`s.safeStart = s.markerWasPresent && !wasAcknowledged` (408). A permission-less
marker therefore produced `safeStartActive() == false`,
`previousRunExitedCleanly() == true`, and `safestart.get_state` reported
`marker_present: true` next to `session.present: false`
(`src/core/ControlCommandsSafeStart.cpp:150`, `:207`, `:210`) — a reply that
contradicted itself and told the operator to start normally into the plug-in that
had just killed the previous session.

## The fix

`src/core/SafeStart.cpp:240` — `record.present = true;` immediately after existence
is established (`pathExists`, line 233), before the open. Seven added lines including
the comment; no new branch, no new function, no API change. `readMarker` is a
file-local function in the anonymous namespace (`src/core/SafeStart.cpp:230`, the
namespace spans lines 71-302),
so no header or declaration moved and no other translation unit can call it; the
same-named helpers in `AafImportRead.cpp` and `ControlCommandsWarp*.cpp` are
unrelated functions. One writer-reader family stays consistent:

- `install()` (`src/core/SafeStart.cpp:346`) now treats an unreadable marker as
  present, so the repeated GUI-startup install does not "preserve" a session read
  from a marker it could not read; the fresh `beginSession()` latches the safe
  reading instead.
- `lastSession()`/`safestart.get_state` (`ControlCommandsSafeStart.cpp:150`) now
  report `present: true`, agreeing with `marker_present` and
  `previous_run_exited_cleanly: false`.
- Nothing about the content changed: pid/time/project/active-plugin parsing is
  untouched, `parseMarker()` still sets `present = true` on its own, and a missing
  marker still returns the default record with `present = false`.

## Regression tests

`tests/src/core/SafeStartTest.cpp` (existing file for this area):

- `anUnreadableMarkerStillMakesTheSessionSafe()` (line 1087) — the finding's own
  case: a crashed marker made unreadable by `UnreadableMarker` (the class at line
  131), which uses the fixture the platform can really produce and asserts it took
  effect (`isUnreadable()`). Then `beginSession()` must give
  `lastSession().present`, `safeStartActive()`, `!previousRunExitedCleanly()`,
  `safeStartRunCount() == 1`; the fixture is scoped, so the clean `endSession()`
  after it still unlinks the marker on both platforms.
- `anUnopenableMarkerStillMakesTheSessionSafe()` (line 1124) — the same code path
  without depending on the uid or on permissions at all: a non-empty directory in
  the marker's place exists and cannot be opened for reading on every platform this
  build supports (a privileged uid does not bypass EISDIR; Windows answers the same
  way).

No skip, no `QEXPECT_FAIL`, no sleep, no wall clock: the inputs are a planted file,
a `QTemporaryDir`, and the platform fixture. Both tests fail on the pre-fix code
(`lastSession().present` returned FALSE at lines 1101 and 1137) and pass with it.

## Round 2 — Windows-capable fixture (review follow-up)

The reviewer was right: `QFile::setPermissions(path, QFileDevice::Permissions())` is
not a way to make a file unreadable on Windows. Qt's own text (qfile.html, Qt 6.12,
https://doc.qt.io/qt-6/qfile.html, quoted in the fixture's comment) is "On Windows,
Qt will set only the legacy read-only flag, and that only when none of the Write*
flags are passed. Qt does not manipulate access control lists (ACLs)", so the round-1
fixture would have left the marker readable there and the `!opensForReading`
precondition would have failed. No assertion was removed or weakened; the fixture is
now platform-specific (`UnreadableMarker`, `tests/src/core/SafeStartTest.cpp:131`):

- POSIX: every permission bit taken away (`QFile::setPermissions` with an empty
  set), restored by the destructor — the read fails with EACCES.
- Windows: `CreateFileW(..., dwShareMode = 0, ...)` held for the scope, so the
  `QFile::open(QIODevice::ReadOnly)` that `readMarker()` performs fails with
  ERROR_SHARING_VIOLATION. Qt opens files with `FILE_SHARE_READ | FILE_SHARE_WRITE`,
  which a zero-share handle refuses.
- The fixture is SCOPED and lifted before the clean-exit half of the test, because a
  zero-share handle also blocks the unlink: that is what keeps
  `endSession()` -> `previousRunExitedCleanly()` meaningful on Windows, where the
  round-1 shape would have failed for a fixture reason rather than a product one.
- `isUnreadable()` still asserts the fixture took effect, and the four behavioural
  assertions (`lastSession().present`, `safeStartActive()`,
  `!previousRunExitedCleanly()`, `safeStartRunCount() == 1`) are unchanged.

Red/green with the new fixture, Linux, this round (log folder
`/home/kruzzzzy/.config/kads/zene/state/runs/5297.r2/logs`):

```
$ cmake --build build --target SafeStartTest -j4 > logs/build-1.log 2>&1        EXIT=0
$ cd build/tests && ./SafeStartTest anUnreadableMarkerStillMakesTheSessionSafe \
      anUnopenableMarkerStillMakesTheSessionSafe > logs/test-1-green-focused.log 2>&1
  EXIT=0   ("Totals: 4 passed, 0 failed, 0 skipped")
$ git diff 34b5e30a24 -- src/core/SafeStart.cpp > logs/fix.patch                EXIT=0
$ git apply -R logs/fix.patch                                                   EXIT=0
$ cmake --build build --target SafeStartTest zene -j4 > logs/build-2-red.log 2>&1 EXIT=0
$ ctest -R SafeStartTest --output-on-failure > logs/test-2-red.log 2>&1         EXIT=8
$ cd build/tests && ./SafeStartTest anUnreadableMarkerStillMakesTheSessionSafe \
      anUnopenableMarkerStillMakesTheSessionSafe > logs/test-3-red-focused.log 2>&1
  EXIT=2
FAIL!  : …anUnreadableMarkerStillMakesTheSessionSafe() 'lastSession().present' returned
         FALSE. Loc: [../../tests/src/core/SafeStartTest.cpp(1101)]
FAIL!  : …anUnopenableMarkerStillMakesTheSessionSafe() 'lastSession().present' returned
         FALSE. Loc: [../../tests/src/core/SafeStartTest.cpp(1137)]
$ git apply logs/fix.patch                                                      EXIT=0
$ cmake --build build --target SafeStartTest zene -j4 > logs/build-3-green.log 2>&1 EXIT=0
$ ctest -R SafeStart --output-on-failure > logs/test-4-green.log 2>&1           EXIT=0
$ cd build/tests && ./SafeStartTest anUnreadableMarkerStillMakesTheSessionSafe \
      anUnopenableMarkerStillMakesTheSessionSafe > logs/test-5-green-focused.log 2>&1
  EXIT=0
```

The Windows branch is **not compiled here**: this environment has no MSVC and no
MinGW (`command -v cl.exe`, `command -v x86_64-w64-mingw32-g++` both empty), so the
Windows fixture is reasoned from the documented Qt and Win32 contracts, not proved
by execution. The Linux (`Q_OS_WIN`-absent) branch is the one this round's exit codes
come from, and the portable directory case (`anUnopenableMarkerStillMakesTheSessionSafe`)
needs no permissions on either platform.

The untracked `Testing/` directory the reviewer saw is not in the worktree now
(`ls Testing` -> "No such file or directory") and `git status --short` prints nothing
after this commit; every ctest run here is made from `build/tests`, so its artifacts
land under `build/`, not the source root.

## Test matrix

| Path | Covered by | Result |
| --- | --- | --- |
| normal (readable marker) | `previousRunStatusSurvivesThisSessionsMarker`, `realSignalLeavesTheMarkerAndTheNextLaunchStartsSafe`, `sigkillAlsoLeavesTheMarker`, `startupSequenceKeepsSuspectAcrossBothBeginCalls` | PASS |
| normal (no marker at all) | `cleanExitLeavesNoMarkerAndNoStaleState`, `failedInstallLeavesNoStaleSessionSnapshot` | PASS |
| failure (unreadable marker: permissions) | `anUnreadableMarkerStillMakesTheSessionSafe` (new) | PASS with fix, FAIL without |
| failure (unopenable marker, uid independent) | `anUnopenableMarkerStillMakesTheSessionSafe` (new) | PASS with fix, FAIL without |
| exhaustion (marker cannot be replaced; write refused) | both new tests run with `writeMarker()` refusing the QSaveFile open, which is the "cannot write" warning path at `src/core/SafeStart.cpp:416-422`; the session still comes up safe | PASS |
| reconfiguration (`clear()`/`endSession()` after the degraded read) | `endSession()` in the new permission test; `clearingSafeStartDoesNotRewritePreviousRunHistory` | PASS |
| acknowledgement sibling (`consumeAcknowledged`) | `acknowledgementThatCannotBeRemovedDoesNotMaskLaterCrashes`, `acknowledgeMakesTheNextLaunchNormal`, `normalSessionCannotAcknowledgeAFutureCrash` | PASS |
| control reply that carries `present` | `safeStartAcknowledgeNeedsTheOffer` (ControlSuccessPathsTest) | PASS |
| audio thread | not reachable: `readMarker()` is only called from `install()`/`beginSession()`, and both are called from `src/core/main.cpp:1400-1401` and `:1675-1676` (startup, main thread). No allocation, lock, wait or log is added anywhere on a render path. | n/a |
| platform build | the unreadable state is produced by `UnreadableMarker`, which is POSIX permissions on POSIX and a deny-share `CreateFileW` handle on Windows (Qt documents that `QFile::setPermissions` only sets the read-only flag there — https://doc.qt.io/qt-6/qfile.html, Qt 6.12), plus the portable directory-in-place case; nothing is skipped and no assertion is dropped. Proved on Linux in this run; the Windows branch is reasoned from the Win32/Qt contracts and is **unverified here** (no Windows toolchain in this environment). | ok on Linux, Windows reasoned |

## Commands — round 1, superseded (`.../5297.r1/logs`)

These are the round-1 runs, made with the permission-only fixture. The fixture has
since been replaced; the red/green runs for the CURRENT test file are the ones in
"Round 2" above (`.../5297.r2/logs`). The product change these runs exercised is
byte-identical to the one committed.

RED, before the product change (tests only):

```
$ cmake --build build --target SafeStartTest -j4 > logs/build-1.log 2>&1      EXIT=0
$ cd build/tests && ctest -R SafeStartTest --output-on-failure > logs/test-1.log 2>&1
  EXIT=8
FAIL!  : SafeStartTest::anUnreadableMarkerStillMakesTheSessionSafe() 'lastSession().present'
         returned FALSE. (the marker is on disk, so its record is real even when its content
         cannot be read) Loc: [../../tests/src/core/SafeStartTest.cpp(1030)]
FAIL!  : SafeStartTest::anUnopenableMarkerStillMakesTheSessionSafe() 'lastSession().present'
         returned FALSE. (...) Loc: [../../tests/src/core/SafeStartTest.cpp(1064)]
Totals: 21 passed, 2 failed, 0 skipped, 0 blacklisted
```

GREEN, with the fix:

```
$ cmake --build build --target SafeStartTest zene -j4 > logs/build-2.log 2>&1     EXIT=0
$ cd build/tests && ctest -R SafeStartTest --output-on-failure > logs/test-2.log 2>&1
  EXIT=0    ("100% tests passed out of 1")
$ cd build/tests && ./SafeStartTest anUnreadableMarkerStillMakesTheSessionSafe \
      anUnopenableMarkerStillMakesTheSessionSafe > logs/test-3.log 2>&1        EXIT=0
PASS   : SafeStartTest::anUnreadableMarkerStillMakesTheSessionSafe()
PASS   : SafeStartTest::anUnopenableMarkerStillMakesTheSessionSafe()
$ cmake --build build --target SafeStartLoadPathTest -j4 > logs/build-3.log 2>&1  EXIT=0
$ cd build/tests && ctest -R SafeStart --output-on-failure > logs/test-4.log 2>&1 EXIT=0
1/2 Test #124: SafeStartTest ....................   Passed
2/2 Test #125: SafeStartLoadPathTest ............   Passed
```

4b, proof the tests catch the bug (`src/core/SafeStart.cpp` only, tests untouched):

```
$ git diff -- src/core/SafeStart.cpp > logs/fix.patch                            EXIT=0
$ git apply -R logs/fix.patch                                                    EXIT=0
$ cmake --build build --target SafeStartTest zene -j4 > logs/build-5-red.log 2>&1 EXIT=0
$ cd build/tests && ctest -R SafeStartTest --output-on-failure > logs/test-6-red.log 2>&1
  EXIT=8
Totals: 21 passed, 2 failed, 0 skipped, 0 blacklisted
$ git apply logs/fix.patch                                                       EXIT=0
$ cmake --build build --target SafeStartTest zene -j4 > logs/build-6-green.log 2>&1 EXIT=0
$ cd build/tests && ctest -R SafeStart --output-on-failure > logs/test-8-green.log 2>&1
  EXIT=0
```

Gates (this round, `.../5297.r2/logs/gate-1.log`):

```
$ python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1
  EXIT=0
  feature-check kads-5297 (base 34b5e30a2, 4 changed files)
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
  PASS  no-tautology / doc-figures
  PASS  complexity            no new item in your files
  PASS  file-length           no new item in your files
  RESULT: PASS
```

Registration: no new product file. `src/core/SafeStart.cpp` is already listed in
`tests/fork-sources.txt:2262` and `tests/src/core/SafeStartTest.cpp` in
`tests/upstream-modifications.txt:2922`; the fork-sources gate passes above.

Realtime, undo, commands: no audio-thread path touched (see the matrix), no undo
step added, no control command added or changed — the ControlCommandsSnapshot canary
is untouched.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** This round, with the current platform fixture
  (`.../5297.r2/logs`): reverted (`git diff 34b5e30a24 -- src/core/SafeStart.cpp >
  fix.patch`, EXIT=0; `git apply -R fix.patch`, EXIT=0) and rebuilt (EXIT=0) —
  `ctest -R SafeStartTest` EXIT=8 (`test-2-red.log`) and the focused binary
  `./SafeStartTest anUnreadable… anUnopenable…` EXIT=2 with
  `'lastSession().present' returned FALSE` at SafeStartTest.cpp:1101 and :1137
  (`test-3-red-focused.log`). Re-applied (`git apply fix.patch`, EXIT=0), rebuilt
  (EXIT=0): `ctest -R SafeStart` EXIT=0, 2/2 passed (`test-4-green.log`) and the
  focused run EXIT=0 (`test-5-green-focused.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** No sleeps,
  no timers, no threads. Inputs are a `QTemporaryDir`, a planted marker file
  (`plantCrashedMarker`), the platform fixture (`UnreadableMarker`: permissions on
  POSIX, a deny-share handle on Windows), and a directory created with
  `QDir().mkpath`. Timestamps come from the planted text (`time_unix=1700000003`),
  never from the clock; the precondition (`isUnreadable()`/`!opensForReading`) is
  asserted rather than assumed, and the pid field is never compared.
- **Both supported platforms get a real unreadable fixture, with no skip and no
  weakened assertion.** `QFile::setPermissions` cannot make a file unreadable on
  Windows — Qt documents that it only sets the read-only flag there
  (https://doc.qt.io/qt-6/qfile.html) — so the Windows branch holds the marker open
  with `dwShareMode = 0` and the read fails with ERROR_SHARING_VIOLATION; the fixture
  is scoped so the unlink in the clean-exit half still works. Proved on Linux in this
  round (`logs/test-2-red.log` EXIT=8, `logs/test-4-green.log` EXIT=0); the Windows
  branch is reasoned, not compiled — no MSVC or MinGW exists in this environment.
- **The worktree is clean and the reviewer's `Testing/` artifact is gone.** `ls
  Testing` -> "No such file or directory"; `git status --short` prints nothing after
  the commit; ctest is only ever run from `build/tests`, whose artifacts land under
  `build/`.
- **The fix is at the cause and complete: every caller and sibling checked.**
  `readMarker` has exactly two callers, `install()` (`SafeStart.cpp:346`) and
  `beginSession()` (`:395`); both now see the honest record and are described above.
  `parseMarker()` already set `present = true`; the missing-marker return is
  unchanged; `writeMarker()`/`consumeAcknowledged()`/`acknowledge()`/`clear()` are
  untouched, and their failure paths keep their existing safe readings.
  `safestart.get_state` (`ControlCommandsSafeStart.cpp:150`, `:207`, `:210`) is now
  self-consistent.
- **No collateral damage.** A readable marker parses exactly as before (the fix runs
  before the same read and parse), so no saved data or project load changes; a
  missing marker still yields `present=false`; no limit, cap or check was added or
  moved, so no other caller can be rejected by it. The whole `SafeStartTest` and
  `SafeStartLoadPathTest` suites, which drive the readable/missing/corrupt cases,
  pass unchanged.
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so that item needs no
  separate citation; the contract and code references are in "The contract that was
  violated" above.

## Other findings

- `ControlSuccessPathsTest` and `ControlSuccessPaths` fail in this build tree for
  reasons outside this bug: `controller.template_save` cannot write under
  `/home/kruzzzzy/Documents/Zene Studio/presets/controller-templates/`, and
  `QDir().mkpath(cacheLocation)` returns false (`logs/test-5.log`). Both fail
  identically with the fix reverted (`logs/test-7-preexisting.log`, EXIT=8), so they
  are pre-existing and environmental; not touched here.
