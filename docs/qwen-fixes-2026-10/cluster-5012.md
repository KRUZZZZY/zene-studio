FIXED

# Cluster 5012 — Concurrent startup can unlink a live control socket

## Verdict evidence

REAL, confirmed in code. Round 1's fix (commit `db12744009`) rechecked the
classified `(device, inode)` immediately before a by-name `unlink()`. The
reviewer's re-review was correct that this still leaves a check-to-unlink
window: two starters can both pass the final check, the first removes the
stale socket and binds a live one, and the second's by-name unlink then
deletes that live socket's directory entry. Round 2 closes that window by
removing the by-name unlink from stale removal entirely:

- `src/core/ControlServerSocket.cpp:336` `removeStaleSocketIfUnchanged`
  now works by atomic claim: generate an absent claim pathname in the
  socket's own directory (`freshStaleClaimPath`, `:283` — short
  `.zstale.<pid>.<counter>` component, so same filesystem and independent
  of the socket basename's length), then `rename(path, claim)` at `:345`
  moves whatever entry is at the path in one kernel operation.
- The claimed entry is verified under the claim name
  (`claimedEntryIsUnchangedStale`, checked at `:351`): same (device, inode)
  as classified at `src/core/ControlServerSocket.cpp:225`, still a socket,
  still no live listener (probe repeated through the claim pathname; only
  skipped when the claim pathname itself exceeds `sun_path`, where identity
  still decides). Only the claim name — ours alone — is unlinked, at `:360`.
  There is no instant at which a replacement's entry at the socket path is
  unlinked by this code, whichever side of the check it arrived on:
  arrival before the claim is caught by the identity check on the claimed
  entry; arrival after the check (path free during the claim hold) makes
  our subsequent `bind()` fail `EADDRINUSE` and refuse, entry untouched.
- On mismatch the claimed entry is restored without overwriting any
  occupant: `restoreClaimedEntry` (`:301`) re-links it to the path at `:303`
  (`link()` fails `EEXIST` rather than replacing, then only the claim name
  is unlinked); where `link()` refuses the inode it falls back to renaming
  back only while the path is absent. The caller refuses typed `refused`.
- Siblings kept consistent from round 1: the failed-pin cleanup unlinks
  only while the path still holds the just-bound inode
  (`unlinkBoundSocketIfStillOurs`), and `close()` likewise
  (`boundInodeState`). The Windows named-pipe transport has no
  stale-unlink analogue and is unchanged.

Precise residuals (not claimed closed): (a) in the mismatch case the live
replacement's pathname briefly points at the claim name instead of the
socket path — connecting clients in that microsecond window get `ENOENT`;
the listener itself is never unlinked and its entry is restored. (b) In a
triple race where a third binder takes the path during the claim hold, the
restore declines to overwrite it and the claimed entry is left at its
claim name (preserved, unreachable by the socket path; no entry unlinked).
(c) A hostile same-directory writer pre-creating the pid-and-counter claim
candidates could force refusals; honest concurrent starters have distinct
pids/counters. Local TSan does not run on this box; the race reasoning
above is by construction (single rename + claim-name-only unlink), and
the deterministic interleavings below are driven at both seam stages.

## Regression test

`tests/src/core/ControlServerStaleSocketRaceTest.cpp`, target
`ControlServerStaleSocketRaceTest` (registered round 1 in
`tests/CMakeLists.txt` `LMMS_TESTS`, `tests/fork-sources.txt`,
`tests/all-sources.txt`, with the upstream-ledger reason line). Round 2
adds a Linux-only `--wrap=unlink` injector for this target
(`tests/CMakeLists.txt`, `ZENE_STALE_RACE_WRAP_UNLINK`) and a stage-1 slot.

Injectors, both synchronous on the test thread (no sleeps, wall clock,
threads or second process):

1. Product seam `ControlServer::setStaleSocketRemovalTestHook`
   (`include/ControlServer.h:135`, notify at `:143`): stage 0 after
   classification, stage 1 after the final check passes, immediately
   before the unlink (`src/core/ControlServerSocket.cpp:358`).
2. Linux `--wrap=unlink` interposer in the test binary
   (`tests/src/core/ControlServerStaleSocketRaceTest.cpp:262`): injects
   the replacement at the first `unlink()` the product performs inside
   `listen()`. It is entirely test-side, so it still injects when the
   product change (seam included) is reversed — the reversed-product run
   below fails on the `listen()` outcome, with the replacement actually
   installed and then unlinked by the old code. On the fixed code the
   first unlink is `unlink(claimName)` after the check, so the wrap alone
   drives the check-to-unlink interleaving; where the seam also fires
   first, the single-injection guard makes the wrap a no-op.

`listen()` runs unconditionally in every slot — injection install success
is never asserted before it (the round-1 flaw the reviewer flagged).

| Path | Case | Expected |
|---|---|---|
| normal | unchanged stale socket (`:449`) | claimed, verified, unlinked, bound over; `close()` unlinks only our inode |
| failure (race, pre-claim) | live listener swapped in at stage 0 (`:346`) | claim mismatch → restored, `listen()` false `refused`, same inode, still accepts, `close()` touches nothing |
| failure (race, pre-claim) | regular file swapped in at stage 0 (`:379`) | mismatch → restored byte-identical, `refused` |
| failure (race, post-check) | live listener swapped in at stage 1 / first unlink (`:413`) | `listen()` false `refused` (bind arbitration), replacement same inode, still accepts |
| exhaustion / reconfiguration | free path, directory, symlink, live-at-classify, exit ownership | unchanged behaviour (existing `ControlSocketPathSafety` cases; local results below) |
| audio thread | — | no audio-path code touched; `listen()` is startup/main-thread only; seam compiled out of shipping builds (`LMMS_TESTING` only) |
| platform | POSIX `AF_UNIX` only | rename/link/lstat are POSIX; macOS uses the seam injector (link-restore has a rename fallback); the wrap injector is Linux-only by CMake gate, with the seam always also armed; Windows slots are documented empty bodies (named-pipe path has no stale-file race) |

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/5012.r2/logs`.
Builds from the worktree root; `ctest` always from `build/tests`.
No reported command was piped.

GREEN (round-2 code):

| Command | Log | EXIT |
|---|---|---|
| `cmake --build build --target ControlServerStaleSocketRaceTest zene -j4` | `build-2-green.log` | 0 |
| `ctest -R '^ControlServerStaleSocketRaceTest$' --output-on-failure` | `test-1-green.log` | 0 |
| `./ControlServerStaleSocketRaceTest` (verbose, cwd `build/tests`) | `test-2-green-verbose.log` | 0 (6 passed, 0 failed — all 4 slots incl. stage-1) |

Literal 4b vs the pre-fix base (`8e48d6bd35`), product files only:

| Command | Log | EXIT |
|---|---|---|
| `git diff 8e48d6bd35 -- include/ControlServer.h src/core/ControlServerSocket.cpp > .../5012.r2/logs/fix.patch` | — | 0 |
| `git apply -R .../logs/fix.patch` | — | 0 |
| `cmake --build build --target ControlServerStaleSocketRaceTest zene -j4` | `build-3-red-literal.log` | 0 |
| `ctest -R '^ControlServerStaleSocketRaceTest$' --output-on-failure` | `test-3-red-literal.log` | **8** — all 3 race slots fail at the `listen()` outcome assertion (old code bound over the wrap-injected replacement), unchanged-stale slot passes; no hook-install failure anywhere |
| `git apply .../logs/fix.patch` | — | 0 |
| `cmake --build build --target ControlServerStaleSocketRaceTest zene ControlServerDrainTest ControlShutdownHookTest -j4` | `build-4-green-restored.log` | 0 |
| `ctest -R '^(ControlServerStaleSocketRaceTest\|ControlServerDrainTest\|ControlShutdownHookTest)$' --output-on-failure` | `test-4-green-restored.log` | **0** (3/3) |

Gates and collateral:

| Command | Log | EXIT |
|---|---|---|
| `python3 .../feature_check.py <worktree>` | `feature-check-1.log` | 0 (all 8 rows PASS) |
| `ctest -R '^ControlSocketPathSafety$' --output-on-failure` | `test-5-pathsafety.log` | 8 — same six pre-existing local failures as round 1's baseline comparison, same reasons (stale case rechecked: instance listens, only the missing `qWarning` log line fails it); no `.zstale` claim litter in output |
| `git diff --cached --check` | — | 0 |

Round 1 history (commit `db12744009`, on this branch): its literal
reversed-product run failed at hook installation — that is the flaw this
round's test-side wrap injector and unconditional `listen()` remove.

## Self-check

- **Regression test fails with the product change reverted and passes
  with it (exit codes).** Yes: patch reversed to the pre-fix base,
  `test-3-red-literal.log` EXIT=8 with all three race slots failing on
  the behavioural assertion (`listen()` succeeded over the injected
  replacement); restored, `test-4-green-restored.log` EXIT=0. The wrap
  injector is test-side, so the reversed run exercises the old
  unlink-by-name behaviour instead of dying at hook installation.
- **Deterministic (no wall-clock, sleeps or races).** Injections are
  synchronous: product seam stages 0/1 and the Linux `--wrap=unlink`
  first-unlink interposer, all on the `listen()` thread. The
  post-check slot's replacement is installed either by stage 1 (before
  the claim unlink) or by the wrap (at that unlink) — either way before
  the product's unlink executes, by construction.
- **Fix at the cause and complete: callers and siblings checked.**
  `removeStaleSocketIfUnchanged`'s only caller chain is
  `removeClassifiedStaleSocket` ← `openBoundSocket` ← `listen()` (the
  sole bind path); the claim-name unlink is the only stale unlink left.
  Siblings: free-path bind (no claim taken, `bind()` arbitrates),
  failed-pin cleanup and `close()` (both inode-conditional, unchanged
  this round), Windows pipe (no analogue). Claim-name collision,
  too-long claim pathname, and triple-race restore are handled or
  stated above.
- **No collateral damage.** Unchanged stale sockets still recover
  (slot `:449` + Python stale case listens); free paths never take a
  claim; no new limit rejects legitimate callers (a near-`sun_path`
  stale path falls back to identity-only verification, never a longer
  probe buffer); no project/save format change; no control commands
  added (`commands_snapshot.json` untouched).
- **ALREADY-FIXED / FALSE-POSITIVE?** N/A — verdict FIXED; round 1's
  recheck-before-unlink was real but incomplete, as evidenced by the
  stage-1 slot passing only under the claim design.
- **Audio thread / undo.** Nothing added runs on the audio thread;
  `listen()` is startup code. The atomic counter is function-local in
  the claim candidate generator, taken only on the stale path. No undo
  surface touched.

## Other findings (not fixed here)

- `ControlSocketPathSafety` still fails six cases locally
  (`test-5-pathsafety.log`, EXIT=8) for the round-1-established
  pre-existing reason: Qt `qWarning` lines (typed JSON refusal, stale
  unlink log) do not reach stderr/the app log in this environment, on
  both base and fixed binaries (round-1 baseline equality, logs in the
  r1 run folder). Behaviour itself verified correct (refusals, intact
  files, stale recovery listens). Not touched — weakening the test is
  forbidden.
- Residuals (b)/(c) under Verdict evidence: third-binder-during-claim
  leaves the claimed entry at its claim name, and hostile claim-name
  pre-creation can force refusals. Both require an active same-directory
  writer inside a microsecond window; no honest concurrent starter
  (two Zene instances) can reach them, and the finding's scenario is
  closed.
