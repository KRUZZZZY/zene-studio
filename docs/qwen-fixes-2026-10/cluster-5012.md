FIXED

# Cluster 5012 — Concurrent startup can unlink a live control socket

## Verdict evidence

REAL, confirmed in code and fixed. Before this change, `openBoundSocket`
(`src/core/ControlServerSocket.cpp`, pre-fix lines 85-88) ran
`::unlink(address.sun_path)` whenever the earlier, separate classification in
`mayBindPath` had returned a stale verdict, with no recheck of what the path
held by then. Two instances classifying the same leftover socket stale could
therefore let the second unlink the first's live, listening socket.

The fix makes stale removal conditional on the classified identity, exactly
as the finding prescribes:

- `src/core/ControlServerSocket.cpp:224-225` — `classifySocketPath` records
  the stale socket's `(st_dev, st_ino)` when it returns `StaleSocket`;
  `mayBindPath` carries it out to `listen()`.
- `src/core/ControlServerSocket.cpp:254` (`removeStaleSocketIfUnchanged`,
  check at `:263`) — immediately before any unlink, the path is re-`lstat`ed
  and removed only if it is still a socket with that same (device, inode)
  **and** still has no live listener (the classification probe, repeated).
  Anything else is `Changed`: `listen()` refuses typed `refused` and touches
  nothing. Already-absent is `Absent`: nothing is unlinked and the following
  `bind()` arbitrates between concurrent binders atomically.
- `src/core/ControlServerSocket.cpp:119` — `openBoundSocket` goes through
  `removeClassifiedStaleSocket` instead of the by-name `::unlink`.
- Sibling checked and kept consistent: the failed-`pinAndListen` cleanup in
  `listen()` also unlinked by name unconditionally. It now goes through
  `openAndPinBoundSocket` (`src/core/ControlServerSocket.cpp:557`), which
  captures the just-bound identity and unlinks only while the path still
  holds it (`unlinkBoundSocketIfStillOurs`, `:394`) — the same conditional
  pattern `close()` already used via `boundInodeState` (`:633`). The Windows
  named-pipe transport has no stale-unlink analogue (pipe creation fails if
  the name is taken; `src/core/ControlServerWin32.cpp:416`) and is unchanged.

Honest residual: between the final `lstat`+probe and `unlink()` a third
party actively swapping the path in that microsecond window is still
theoretically possible — the same lstat-to-unlink window
`docs/CONTROL-SOCKET-PATH-SAFETY.md` §9 already recorded. What is closed is
the finding's interleaving (classification verdict applied to a replacement
bound, listened on, and established before removal is attempted), plus the
failed-pin sibling. No claim of a kernel-atomic conditional unlink is made.

## Test matrix

Regression target: new `tests/src/core/ControlServerStaleSocketRaceTest.cpp`
(target `ControlServerStaleSocketRaceTest`), registered in
`tests/CMakeLists.txt` (`LMMS_TESTS`, beside `ControlServerDrainTest`),
`tests/fork-sources.txt` and `tests/all-sources.txt`;
`tests/upstream-modifications.txt` gained the required reason line for the
inherited `tests/CMakeLists.txt`. The interleaving is injected through the
`LMMS_TESTING`-only seam `ControlServer::setStaleSocketRemovalTestHook`
(`include/ControlServer.h:134`, invoked at
`src/core/ControlServerSocket.cpp:553` after classification, before removal):
the hook synchronously unlinks the stale socket and installs the replacement
on the same thread. No sleeps, wall clock, threads or second process.
Seam detection fails closed (`StaleHookInstaller`,
`tests/src/core/ControlServerStaleSocketRaceTest.cpp:83`), so the test fails
at run time — not compile time — against a tree without the seam.

| Path | Case | Expected |
|---|---|---|
| normal | unchanged stale socket (`...::unchangedStaleSocketIsStillCleanedUp`, `:335`) | still unlinked and bound over; `close()` unlinks only our inode |
| failure (race) | stale replaced by a live listener in the seam window (`:257`) | `listen()` false, kind `refused`, replacement same inode, still accepts connections, `close()` touches nothing |
| failure (race) | stale replaced by a regular file in the seam window (`:301`) | `listen()` false, kind `refused`, file byte-identical |
| exhaustion / reconfiguration | free path, live-socket refusal, directory, symlink, stale recovery end-to-end | unchanged behaviour (existing `ControlSocketPathSafety` cases; see below for their local baseline result) |
| audio thread | — | no audio-path code touched; `listen()` is startup/main-thread only; the seam's atomics exist only under `LMMS_TESTING` and are compiled out of shipping builds |
| platform | POSIX `AF_UNIX` path only | `S_ISSOCK`/`lstat`/`st_dev`/`st_ino` are POSIX everywhere this code compiles; the Windows pipe path is untouched. Slots are empty bodies on non-UNIX (documented in the test) |

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/5012.r1/logs`.
Builds run from the worktree root; `ctest` always from `build/tests`.
No command whose exit code is reported was piped.

RED first (test against the unfixed tree):

| Command | Log | EXIT |
|---|---|---|
| `cmake --build build --target ControlServerDrainTest -j4` (regenerates, registering the new target; direct `cmake -S/-B` is guard-blocked) | `build-2-regen.log` | 0 |
| `cmake --build build --target ControlServerStaleSocketRaceTest -j4` | `build-3-red.log` | 0 |
| `ctest -R '^ControlServerStaleSocketRaceTest$' --output-on-failure` | `test-1-red.log` | 8 (both swap slots fail: seam missing; unchanged-stale slot passes) |

GREEN:

| Command | Log | EXIT |
|---|---|---|
| `cmake --build build --target ControlServerStaleSocketRaceTest zene -j4` | `build-4-green.log` | 0 |
| `ctest -R '^ControlServerStaleSocketRaceTest$' --output-on-failure` | `test-2-green.log` | 0 |
| `cmake --build build --target ControlShutdownHookTest -j4` | `build-5-shutdownhook.log` | 0 |
| `ctest -R '^(ControlServerStaleSocketRaceTest\|ControlServerDrainTest\|ControlShutdownHookTest)$' --output-on-failure` | `test-4-family-cpp.log`, `test-8-green-restored.log`, `test-13-green-final.log` | 0 (3/3) |

Procedure 4b — test catches the bug (final code):

1. Behavioural RED (seam present, identity check disabled by a one-line
   edit making `unchangedStale` unconditional, then restored exactly):
   build `build-6-red-behavioral.log` EXIT=0;
   `ctest -R '^ControlServerStaleSocketRaceTest$'` `test-5-red-behavioral.log`
   **EXIT=8** — both swap slots fail at "`listen()` bound/unlinked over the
   replacement", unchanged-stale slot still passes. This is the bug itself,
   not just a missing seam.
2. Literal patch reverse/apply on the final code:
   `git diff HEAD -- include/ControlServer.h src/core/ControlServerSocket.cpp > .../logs/fix.patch` EXIT=0;
   `git apply -R .../logs/fix.patch` EXIT=0;
   `cmake --build build --target ControlServerStaleSocketRaceTest zene -j4`
   (`build-10-red-final.log`) EXIT=0;
   `ctest -R '^ControlServerStaleSocketRaceTest$' --output-on-failure`
   (`test-12-red-final.log`) **EXIT=8**;
   `git apply .../logs/fix.patch` EXIT=0;
   rebuild (`build-11-green-final.log`) EXIT=0;
   family ctest (`test-13-green-final.log`) **EXIT=0**.
   (The same literal cycle was also run mid-lane:
   `build-7-red-literal.log` EXIT=0, `test-6-red-literal.log` EXIT=8.)

Gates:

| Command | Log | EXIT |
|---|---|---|
| `python3 .../feature_check.py <worktree>` (first run: complexity NEW `listen` CCN 14, `classifySocketPath` CCN 11) | `feature-check-1.log` | 1 |
| `bash tests/complexity-gate.sh --check` after extracting `openAndPinBoundSocket`/`capturePathIdentity` and dropping the nullptr guards in `classifySocketPath` | `complexity-1.log` | 0 |
| `ctest -R '^ControlServerStaleSocketRaceTest$' --output-on-failure` | `test-11-ccn-green.log` | 0 |
| `python3 .../feature_check.py <worktree>` | `feature-check-2.log`, `feature-check-3-final.log` | 0 (all 8 rows PASS) |

Collateral runs:

- `ControlSocketPathSafety`: EXIT=8 on the fixed binary
  (`test-3-family.log`, `test-9-fixed-pathsafety.log`) **and identically
  EXIT=8 on the reverted base binary** (`test-7-baseline-pathsafety.log`);
  case lists compared equal (`True`). Zero regressions from this change —
  see Other findings.
- `ControlSocketIntegration|ControlOversizedRequestLine|ControlAbsentSocket`
  (`test-10-socket-family.log`): EXIT=8 — `ControlOversizedRequestLine`
  passed; the other two failed for reasons outside the bind path (below).

## Self-check

- **Regression test fails with the product change reverted and passes with
  it (exit codes).** Yes, twice over: literal patch reverse on final code
  `test-12-red-final.log` EXIT=8 → restored `test-13-green-final.log`
  EXIT=0; and behaviourally (seam kept, check disabled)
  `test-5-red-behavioral.log` EXIT=8 with both swap slots failing on the
  listen-succeeded assertion. Test file unchanged between red and green.
- **Deterministic (no wall-clock, sleeps or races).** The `LMMS_TESTING`
  seam `ControlServer::setStaleSocketRemovalTestHook` fires synchronously
  inside `listen()`, after classification and before removal; the hook
  performs the competitor's unlink+bind/listen (or file replacement)
  inline. `listenerStillAccepts` relies on the kernel completing the
  AF_UNIX connect before the same-thread accept, not on timing.
- **Fix at the cause and complete: callers and siblings checked.**
  `openBoundSocket` has one caller (`listen()`); `mayBindPath` and
  `classifySocketPath` likewise. Siblings: free-path bind (unchanged, bind
  arbitrates), failed-pin cleanup (now inode-conditional, above),
  `close()` (already inode-conditional, unchanged), Windows pipe transport
  (no unlink analogue, unchanged). `adoptListener`'s post-pin identity
  capture is pre-existing and unchanged.
- **No collateral damage.** Unchanged stale sockets are still cleaned up
  (test slot + Python case behaviour identical to baseline); no new limit
  is introduced (a changed path is refused, never unlinked — callers with a
  genuinely stale socket are unaffected); no project/save format or
  persisted state changes; no control commands added (the diff contains no
  `"control.*"` ids and `commands_snapshot.json` is untouched).
- **ALREADY-FIXED / FALSE-POSITIVE?** N/A — verdict is FIXED on a real
  defect; the pre-fix by-name unlink at the cited lines is quoted above.
- **Audio thread / undo.** Nothing added runs on the audio thread;
  `listen()` is startup code and the work adds an `lstat`, one probe
  connect and (on the stale path only) the existing unlink. No undo
  surface is touched (no command added or changed).

## Other findings (not fixed here)

- `ControlSocketPathSafety` fails locally on **both** the base and fixed
  binaries with identical results (`test-7-baseline-pathsafety.log` vs
  `test-9-fixed-pathsafety.log`, case lists equal): six cases expect Qt
  `qWarning` lines (typed JSON refusal, "unlinking the stale socket…",
  "not unlinking…") in stderr/the app log, and those lines do not appear in
  this environment. The underlying behaviour is correct — a manual run
  (`manual-1.log`) exits 1, leaves the target file byte-identical and
  prints the human refusal line; only the `qWarning` JSON line is absent.
  Pre-existing and unrelated to this fix; not touched (weakening the test
  is forbidden).
- In the same family run (`test-10-socket-family.log`),
  `ControlSocketIntegration` failed on `plugin.list` inventory
  (`{'ladspa': 10}` — environment plugin set) and `ControlAbsentSocket` on
  a missing Qt shutdown line (same missing-message pattern); the socket
  method-control probe in the latter passed. These two were **not**
  individually baseline-checked; their failure texts point at environment,
  not at the bind path changed here.
- The residual recheck-to-unlink micro-window is stated under Verdict
  evidence rather than claimed closed.
