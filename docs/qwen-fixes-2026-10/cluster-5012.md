FIXED

# Cluster 5012 - Concurrent startup can unlink a live control socket (round 3)

## Verdict: REAL

`ControlServer::listen()` (`src/core/ControlServerSocket.cpp`) classified the
socket path in `mayBindPath()` and unlinked it later, by name, in
`openBoundSocket()` (`if (unlinkStale) ::unlink(address.sun_path)`). Two starters on the
same leftover socket could both classify it stale; the first unlinked it and bound
a live socket; the second then unlinked that live socket and bound its own, leaving
the first listening on a path nothing could reach. Rounds 1-2 added an identity
check and then a rename-claim; the reviewer showed that any check made before a
by-name unlink leaves a check-to-unlink window. Round 3 removes that code
entirely and serializes the starters instead.

## The fix (`src/core/ControlServerSocket.cpp`, class `StartupLock`)

- Every start on a Unix path takes an advisory `flock(LOCK_EX|LOCK_NB)` on the
  sidecar `<path>.lock` (opened `O_CLOEXEC|O_NOFOLLOW`, mode 0600, never
  unlinked), polling 200 x 10 ms (about 2 s) while another starter holds it; on
  timeout it refuses (`refused`) and touches nothing.
- The lock is held in `listen()` from just after the first classification until
  `listen()` returns, i.e. across the re-classification, the stale unlink, bind,
  chmod and listen. The path is classified AGAIN under the lock and that second
  verdict is the one acted on, so a second starter sees the first one's live
  socket and is refused. A first classification that already refuses (live
  socket, directory, regular file, symlink) returns before the lock, so refused
  paths gain no sidecar file.
- The kernel drops the lock when the holder dies, so a crashed starter cannot
  wedge the path.
- The rename/claim/restore code and the inode identity plumbing from rounds 1-2
  are gone; `openBoundSocket`, `classifySocketPath`, `mayBindPath` are
  back to their base form. Windows (named pipe) is untouched.

## Regression (`tests/src/core/ControlServerStaleSocketRaceTest.cpp`)

Seam (committed separately in 82c63c81df, so reversing the fix keeps it): the
`LMMS_TESTING` hook `ControlServer::setStaleSocketRemovalTestHook`, called in
`listen()` between classification and removal (stage 0). The fix adds stage 1
(lock found held). The hook is a synchronisation point only.

- `competingStarterCannotUnlinkLiveSocket`: in the hook the first starter starts a
  second `ControlServer::listen()` on another thread and waits on a condition
  variable for an EVENT (second reports lock held, or second finished). Asserts:
  the second did not finish inside the window, the stale socket was still
  there, the first listen succeeded, the second ended `Refused`, the first's
  inode is at the path, the first still listens and accepts a connection.
- `startupLockHeldElsewhereRefusesWithoutTouchingPath`: a foreign flock holder
  on `<path>.lock`; listen() must refuse and leave the stale socket byte-identical.
  (Takes ~2 s: the bounded poll runs out.)
- `unchangedStaleSocketIsStillCleanedUp`: ordinary crash recovery still works.

No sleeps or wall-clock assertions in the test; no QSKIP/QEXPECT_FAIL.

## Evidence (commands and exit codes, logs in /home/kruzzzzy/.config/kads/zene/state/runs/5012.r3/logs)

The seam and the regression are committed separately (82c63c81df, a56a7e6b38 and the seam-helper commit just before the fix) from the fix, so
reversing the product change (step 4b) keeps the seam and the test compiling.

| step | command | EXIT |
|---|---|---|
| RED build (seam only, no lock; 82c63c81df, same behaviour at the seam-helper commit) | `cmake --build build --target ControlServerStaleSocketRaceTest -j4` > build-r3-red.log | 0 |
| RED test | `ctest -R ControlServerStaleSocketRaceTest` (build/tests) > test-r3-red.log | 8 (2 FAIL: `!race.secondFinishedInWindow` test .cpp:255, `!server.listen(...)` :290; 3 pass) |
| GREEN build (final fix) | `cmake --build build --target ControlServerStaleSocketRaceTest ControlServerDrainTest ControlPathRulesTest ControlSurfaceReferenceTest zene -j4` > build-r3-v3-green.log | 0 |
| GREEN test | `ctest -R "ControlServerStaleSocketRaceTest\|ControlServerDrainTest\|ControlPathRulesTest\|ControlSurfaceReferenceTest"` > test-r3-v3-green.log | 0 (4/4 passed) |
| 4b save | `git diff -- src/core/ControlServerSocket.cpp include/ControlServer.h > fix.patch` (116 lines) | 0 |
| 4b reverse | `git apply -R fix.patch` | 0 |
| 4b reversed build | `cmake --build build --target ControlServerStaleSocketRaceTest zene -j4` > build-r3-v3-rev.log | 0 |
| 4b reversed test | `ctest -R ControlServerStaleSocketRaceTest` > test-r3-v3-rev.log | 8 (same 2 behavioural FAILs, 3 passed) |
| 4b reapply | `git apply fix.patch` | 0 |
| 4b re-green build / test | same build / ctest > build-r3-v3-green2.log / test-r3-v3-green2.log | 0 / 0 |

The reversed-product run builds (the seam and the test compile without the fix)
and fails on behaviour: with no lock the second starter completes inside the
first's window, and a foreign lock holder does not stop listen().

## Family

`ctest -R "ControlServer|ControlSocket|ControlPath|ControlSurface"` (test-r3-family.log,
EXIT 8): ControlServerStaleSocketRaceTest passes; ControlPathRulesTest,
ControlSurfaceReferenceTest, ControlServerDrainTest were "Not Run" (not built
yet) and were then built and run separately: build-r3-family2.log / test-r3-family2.log,
all 3 passed ("100% tests passed out of 3").
ControlSocketIntegration and ControlSocketPathSafety FAIL, but they fail
identically WITHOUT the fix (test-r3-rev-baseline.log, fix reversed): same six
`FAIL:` lines in ControlSocketPathSafety (typed refusal not found on stderr,
stale-unlink line not in the app log, ...) and
`plugin.list is not broken down by format` in ControlSocketIntegration. They are
pre-existing / environmental and not caused by this change (see Other findings).

Race analysis: TSan does not run on this box; the design is reasoned: the flock
is a kernel-serialized critical section, so classification, unlink, bind and
listen of one starter are atomic with respect to every other starter that takes
the lock; a non-cooperating process (not using this lock) is outside the model.
No audio-thread code is touched; the poll runs on the starting thread only.

## Other findings

- ControlSocketPathSafety / ControlSocketIntegration fail on this tree with and
  without this change (see above); not investigated here.

## Self-check

- **Reverted -> FAIL, restored -> PASS (exit codes).** With `fix.patch` (the product diff
  between the seam commit and the fix commit) reversed, the test builds (EXIT 0) and
  `ctest -R ControlServerStaleSocketRaceTest` exits 8 with two behavioural failures
  (`!race.secondFinishedInWindow`, `!server.listen(...)`), logs test-r3-v3-rev.log; re-applied it
  exits 0 (test-r3-v3-green2.log). The failure is behavioural, not a missing hook: the seam
  (`ControlServer::setStaleSocketRemovalTestHook` + the call in `listen()`) is committed
  separately and survives the reversal.
- **Deterministic.** No sleeps, timers or wall-clock assertions in the test. The seam is the
  LMMS_TESTING hook called in `listen()` between classification and removal (stage 0) and when
  the start-up lock is found held (stage 1); the first starter's hook launches the competitor and
  blocks on a condition variable until an EVENT arrives (competitor reported the lock held, or
  the competitor finished). Outcome assertions follow `join`. The only wall-clock in the suite is
  the product's bounded lock poll (200 x 10 ms) which `startupLockHeldElsewhere...` lets run out;
  nothing asserts how long it took.
- **Cause and completeness.** The cause is a by-name unlink of a path whose stale verdict was
  reached without excluding other starters; rounds 1-2 narrowed the window with identity
  checks and a rename-claim and the reviewer showed a window remains, so round 3 removes the
  removal-race instead of narrowing it. `openBoundSocket` has one caller (`listen()`), and
  `listen()` is the only entry that unlinks a stale socket, so every start path takes the lock.
  The failed-pin cleanup unlink in `listen()` runs under the same lock. `close()` unlinks only
  while the path still holds the inode this instance bound (unchanged, pre-existing) and does not
  take the lock. Windows (named pipe, `listenWin32`) has no filesystem path to race on and is
  untouched. Limit of the model: a process that does not use this lock (another program, an old
  build) is not excluded; that is stated, not claimed away.
- **Collateral damage.** No saved data or project format is touched. A start that previously
  succeeded still does: on a free or stale path the only differences are the sidecar file
  `<path>.lock` (0600, CLOEXEC, left in the socket's directory after the first start, never
  unlinked) and a second classification. Paths that the first classification already refuses
  (live socket, directory, regular file, symlink) return before the lock is taken, so they gain
  no sidecar. The lock path is a regular file, so it adds no new sun_path length limit; creating
  it needs the same directory permission bind() already needs. A contended start now waits up to
  about 2 s and then refuses `refused` instead of racing. Family tests: ControlPathRulesTest,
  ControlSurfaceReferenceTest, ControlServerDrainTest and the race test pass (test-r3-v3-green.log,
  4/4); ControlSocketIntegration and ControlSocketPathSafety fail identically with and without the
  fix (see Family).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable, the verdict is FIXED.

Delegation: Haiku built and ran the red run, the first green run, the family run, the first
reversal cycle and the extra family tests (5 starts, all read back from logs); the final
reversal cycle was run directly after the Haiku start budget was spent.
