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

- `competingStarterCannotUnlinkLiveSocket` (round 4: the competitor's listener is held live):
  in the hook the first starter starts a second `ControlServer::listen()` on another
  thread and waits on a condition variable for an EVENT (second reports the lock held, or
  second finished). A competitor whose listen() succeeds KEEPS its server (so its live
  listener) open until the test releases it (`SecondStarterReleaser`), so the paused first
  starter resumes through unlink+bind while the competitor's socket is live. After the first
  listen() returns, the test waits for the competitor's listen() to return (event) and asserts
  FIRST, `!competitorListenerLostItsPath`: the (device, inode) the competitor bound is still
  what is at the path (reachability of its listener). Then: the competitor did not finish
  inside the window, the stale socket was still there, the first listen succeeded, the
  competitor ended `Refused`, the first's inode is at the path, the first still listens and
  accepts a connection. With the fix reversed, the competitor binds a live socket in the
  window and the first starter unlinks it: the first assertion fails on exactly that.
- `startupLockHeldElsewhereRefusesWithoutTouchingPath`: a foreign flock holder
  on `<path>.lock`; listen() must refuse and leave the stale socket byte-identical.
  (Takes ~2 s: the bounded poll runs out.)
- `unchangedStaleSocketIsStillCleanedUp`: ordinary crash recovery still works.

No sleeps or wall-clock assertions in the test; no QSKIP/QEXPECT_FAIL.

## Evidence (round 4; logs in /home/kruzzzzy/.config/kads/zene/state/runs/5012.r4/logs, script cycle.sh)

The seam is committed separately from the fix (4eb5243df9 is the seam state, 59b775245c the fix),
so reversing the product diff keeps the seam and the test compiling. `fix.patch` =
`git diff 4eb5243df9 HEAD -- src/core/ControlServerSocket.cpp include/ControlServer.h` (116 lines).

| step | command | EXIT |
|---|---|---|
| green build | `cmake --build build --target ControlServerStaleSocketRaceTest zene -j4` > build-1-green.log | 0 |
| green test | `ctest -R ControlServerStaleSocketRaceTest --output-on-failure` (build/tests) > test-1-green.log | 0 |
| save patch | `git diff 4eb5243df9 HEAD -- <product files> > fix.patch` | 0 |
| reverse | `git apply -R fix.patch` | 0 |
| reversed build | same build > build-2-rev.log | 0 |
| reversed test | same ctest > test-2-rev.log | 8: `!competitorListenerLostItsPath(race)` FALSE ("the first starter unlinked the second starter's LIVE socket") and `!server.listen(...)` FALSE; 3 passed |
| reapply | `git apply fix.patch` | 0 |
| re-green build / test | same > build-3-green2.log / test-3-green2.log | 0 / 0 |

(An earlier round-4 attempt of the test failed green on `!race.secondOk` because it read the
competitor's result before the competitor had returned; fixed by waiting for the competitor's
listen() to return, an event. Its logs were overwritten by this run.)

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

- **Reverted -> FAIL, restored -> PASS (exit codes).** With `fix.patch` reversed the test builds
  (EXIT 0) and `ctest -R ControlServerStaleSocketRaceTest` exits 8; the first failing assertion is
  `!competitorListenerLostItsPath(race)`: the competitor's live listener was unlinked by the
  resumed first starter (test-2-rev.log). Re-applied it exits 0 (test-3-green2.log). The seam
  survives the reversal, so the failure is behavioural, not a missing hook.
- **Deterministic.** No sleeps, timers or wall-clock assertions in the test. The seam is the
  LMMS_TESTING hook called in `listen()` between classification and removal (stage 0) and when
  the start-up lock is found held (stage 1); the first starter's hook launches the competitor and
  blocks on a condition variable until an EVENT arrives (competitor reported the lock held, or
  the competitor finished). Outcome assertions follow a wait for the competitor's listen() to return (an event); the competitor is then released and joined. The only wall-clock in the suite is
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

Delegation: Haiku ran `cycle.sh` (build, ctest, reverse/reapply of fix.patch) twice in round 4; I read
the resulting logs (test-1/2/3) myself.
