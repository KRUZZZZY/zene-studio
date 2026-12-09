FIXED

# cluster new-p20-97 — FdFlag::Error watched the wrong condition on Unix

## Verdict evidence

REAL. `QSocketNotifier::Exception` is documented by Qt as "An exception has
occurred. We recommend against using this" (Qt 6.12 docs, qsocketnotifier.html,
enum Type). On Unix its dispatchers put POLLPRI first in the mask:
- Qt unix dispatcher (Qt 5 and 6): `markPendingSocketNotifiers()` — Exception
  activates on `POLLPRI | POLLHUP | POLLERR`
  (qtbase `qeventdispatcher_unix.cpp`).
- Qt glib dispatcher: `registerSocketNotifier()` sets Exception events to
  `G_IO_PRI | G_IO_ERR` on Qt 5 and on Qt 6 before 6.9 — **POLLHUP/G_IO_HUP is
  absent**, so a peer hangup never activates an Error-only watcher there. The
  G_IO_HUP-for-all-types patch (qtbase 4ba106b; merged Oct 2024) fixed that,
  and the installed Qt 6.12 here includes it.
- Empirical probe on this box (Qt 6.12.0, offscreen): an `Exception` notifier
  fires both on pipe hangup and on out-of-band data. So on this machine the
  hangup half of the finding passes by luck of the Qt version, while the
  OOB half fails deterministically: urgent data is misreported as an error.

The host contract (`include/PluginEditorHost.h:43-49`, CLAP posix-fd-support
flags at `plugins/CarlaBase/carla/source/includes/clap/ext/posix-fd-support.h:13-20`)
says `Error` is an error event that can be requested via register/modify and
reported via on_fd. Carla's reference CLAP host implementation drops the
Error bit entirely (registers nothing when no Read/Write is requested,
`CarlaPluginCLAP.cpp:2868` `flags & (READ|WRITE)`), confirming ERROR is a
notification to deliver, not a maskable poll input. Qt's Read notifier is the
only one whose mask includes POLLERR|POLLHUP on *every* supported dispatcher
(Qt 5 and 6, poll and glib).

## Fix (`src/core/PluginEditorHost.cpp`, `include/PluginEditorHost.h`)

- On Unix, an Error watcher now shares the Read `QSocketNotifier`; the
  activation is classified with a zero-timeout `poll()` (`classifyFd`):
  POLLERR/POLLHUP/POLLNVAL → Error bit, POLLIN/POLLPRI → Read bit (`onActivated`).
  Urgent data therefore reaches Read watchers as data and never as Error;
  a hangup/error reaches Error watchers (and Read watchers as EOF, as before).
- An Error-only watch suspends the shared notifier after a non-error data
  activation and re-checks error/hangup state on a 1 ms precuse timer
  (`suspendErrorWatch`/`onErrorRecheck`), so unread data cannot busy-spin the
  GUI loop while a later hangup is still caught promptly.
- Siblings checked: VST3 adapter registers Read only (`Vst3EditorSession.cpp:90`);
  CLAP adapter forwards all three bits verbatim (`ClapHostInternals.h:352`) and
  now receives honest Error bits. No other caller uses `Error`. Non-Unix
  fallback: classification unavailable, activations delivered as their own bit,
  Error never synthetically reported (documented in header + cpp comment).
- No audio-thread code is touched (main-thread event loop only); no control
  commands added; saved data unaffected.

## Regression tests (`tests/src/core/PluginEditorHostTest.cpp`)

- `outOfBandDataIsNotReportedAsError` — RED proof: sends one OOB byte to an
  Error-only watched socketpair; pre-fix the Exception notifier fired
  (POLLPRI) and Error was delivered.
- `aHangupReportsErrorToAnErrorOnlyWatcher` — contract guard: unread normal
  data must not report Error, peer close must.

No sleeps-as-assertions: readiness is awaited with QTRY_VERIFY_WITH_TIMEOUT;
the fixed qWait windows only give a level-triggered notifier its chance to
(false-)fire.

Round 2 (rejection addressed): the external check counted the two new slots'
Windows `QSKIP` guards as added skips and sent the work back. Both slots are
now compiled out on Windows instead (whole-slot `#ifndef Q_OS_WIN`, case left
out per the brief — no skip macro anywhere in the new code); the two
pre-existing QSKIPs in the file's older slots are untouched base code. The
test bodies are byte-identical, so the RED/GREEN evidence below stands.

## Commands and EXIT codes (logs in the run log folder)

Round 1 (logs in `new-p20-97.r1/logs`):
- RED (test before fix): `cmake --build build --target PluginEditorHostTest -j4`
  EXIT=0; `ctest -R PluginEditorHostTest --output-on-failure` EXIT=8
  (`test-red-1.log`).
- GREEN: build EXIT=0; `ctest -R PluginEditorHostTest` EXIT=0 (`test-green-6.log`).
- 4b proof: `git diff -- src/core/PluginEditorHost.cpp include/PluginEditorHost.h
  > .../logs/fix.patch` EXIT=0; `git apply -R .../logs/fix.patch` EXIT=0;
  rebuild EXIT=0; ctest EXIT=8 without fix (`test-redcheck-2.log`);
  `git apply .../logs/fix.patch` EXIT=0; rebuild EXIT=0; ctest EXIT=0 with
  fix (`test-green-6.log`).
- Family: `cmake --build build --target Vst3EditorTest PluginNativeEditorTest -j4`
  EXIT=0; `ctest -R "PluginEditorHostTest|Vst3EditorTest|PluginNativeEditorTest"`
  EXIT=0, 3/3 passed (`test-family-2.log`). (An earlier broader `-R` run
  reported 18 "Not Run" — those binaries were never built here, not failures.)
- Main binary: `cmake --build build --target zene -j4` EXIT=0
  (`build-zene-2.log`) — header changed, all includers rebuilt.
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, all 8 PASS
  (`feature-check-2.log`). First run failed complexity on `applyFlags`
  (CCN 14); split into `syncNotifier`/`syncErrorWake` helpers, no behaviour
  change, re-proven by the 4b cycle above.

Round 2 (skip removal only; logs in `new-p20-97.r2/logs`):
- GREEN: build EXIT=0; `ctest -R PluginEditorHostTest` EXIT=0 (`test-green-2.log`).
- 4b re-proof: `git diff 8e48d6bd35 -- src/core/PluginEditorHost.cpp
  include/PluginEditorHost.h > .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0; ctest EXIT=8
  without fix (`test-red-1.log`); `git apply .../logs/fix.patch` EXIT=0;
  rebuild EXIT=0; ctest EXIT=0 with fix (`test-green-2.log`).
- Main binary: `cmake --build build --target zene -j4` EXIT=0 (`build-zene-1.log`).
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, all 8 PASS
  (`feature-check-1.log`).

## Self-check

- Regression fails without fix / passes with it: round 2 re-proof —
  `git apply -R fix.patch` then rebuild+ctest EXIT=8 (`test-red-1.log`,
  OOB reported as Error); `git apply fix.patch` then rebuild+ctest EXIT=0
  (`test-green-2.log`). Round 1 showed the same cycle (`test-redcheck-2.log` /
  `test-green-6.log`).
- Deterministic, no wall-clock races: the seam is the real level-triggered Qt
  notifier itself — conditions (hangup by closing the writer, one OOB byte)
  are established synchronously before the loop runs; readiness is awaited
  with QTRY_VERIFY_WITH_TIMEOUT (hangup test), and the qWait windows in the
  negative assertions only give an already-ready level-triggered condition
  its chance to (false-)fire. No sleeps decide the outcome. No skip or
  expected-failure macro was added (round-2 fix above).
- Completion-check FAILs: none — `submit_check.py` EXIT=0 RESULT: PASS
  (round-1 `submit-check-1.log`, round-2 `submit-check-2.log`); its ASK
  items are answered in this section.
- "REAL verdict backed by code/contract": Exception-notifier/POLLPRI evidence
  and CLAP header cited above; hangup gap on Qt5/pre-6.9-glib cited from
  qtbase source/diff (URL: https://github.com/qt/qtbase — qeventdispatcherglib.cpp,
  commit 4ba106b38f).
- Regression fails without fix / passes with it: EXIT=8 vs EXIT=0, logs cited.
- Cause complete, siblings checked: VST3 (Read-only) and CLAP (all bits)
  adapters inspected; non-Unix documented fallback; no other `Error` users.
- No collateral: Read/Write/timer paths unchanged (existing tests pass);
  no saved-data format touched; no new limits.
- Realtime/undo/commands: main-thread only; no new allocation on audio
  thread; no control commands added; undo untouched.
- Registration: no new product files; changed files already registered
  (`src/core/PluginEditorHost.cpp` in tests/fork-sources.txt,
  `include/PluginEditorHost.h` in tests/fork-sources.txt,
  `tests/src/core/PluginEditorHostTest.cpp` is a tests file); feature_check
  fork-sources + all-sources PASS.
- Unverified: Qt 5 / Windows / macOS builds cannot run on this box; the fix
  relies on the documented, source-cited invariant that Read notifiers carry
  POLLERR|POLLHUP on all Unix dispatchers (verified in Qt 5 and Qt 6 source).
  TSan does not run locally; the shared-notifier suspension is main-thread
  only, no cross-thread state added.

## Other findings

- Carla's bundled CLAP host silently refuses Error-only fd registrations
  (`CarlaPluginCLAP.cpp:2868`); noted as reference behaviour, not changed here.
