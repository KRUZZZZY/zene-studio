FALSE-POSITIVE

# cluster new-p23-62 — `socketHasLiveListener` "overflows sun_path for long socket paths"

BUG 3 from the patrol. The finding names `src/core/ControlServerSocket.cpp:127`; in this
tree the `memcpy` it quotes is at `src/core/ControlServerSocket.cpp:128`.

## Verdict: FALSE-POSITIVE

The `memcpy` is unguarded, as reported. But the probe cannot be reached with a path that
does not fit in `sun_path`: the one entry point into it rejects every path of 108+ bytes
*first*, so the finding's "when" (a socket file at a path of 108+ bytes) never reaches the
probe. The finding's own premise — "openBoundSocket has the check, but this probe does
not" — is true of those two functions in isolation and false of the call graph: both sit
behind the same guard in their only caller.

## Reachability, from the call graph (all in this session, this tree)

All five helpers are file-local: they live in `namespace {` at
`src/core/ControlServerSocket.cpp:56` closed at `:299`, so no other translation unit can
call them.

| symbol | definition | call sites in `src/` |
| --- | --- | --- |
| `socketHasLiveListener` (the probe) | `:118` | `:184` only |
| `classifySocketPath` | `:173` | `:241` only |
| `mayBindPath` | `:236` | `:408` only |
| `ControlServer::listen` | `:354` | `src/core/main.cpp:1482` only |

The guard is in `listen()` *before* the only call to `mayBindPath`:

```
388  const QByteArray nativePath = path.toLocal8Bit();
389  if (nativePath.size() >= static_cast<int>(sizeof(sockaddr_un::sun_path)))
390  {
391      return fail(ControlErrorKind::InvalidArgs,
392          QStringLiteral("the control socket path is too long (%1 bytes; the limit is %2)")
393              .arg(nativePath.size()).arg(sizeof(sockaddr_un::sun_path) - 1));
394  }
```

`return` at `:391`, and `mayBindPath(...)` is not called until `:408`. Windows never
builds a `sockaddr_un` at all (`ControlServerWin32.cpp:314` is a named pipe;
`ControlServerSocket.cpp:373` hands it to `listenWin32()` and returns).

### Why `size()` also covers the `strlen()` the probe uses

The guard measures `nativePath.size()`; the `memcpy` measures `strlen(nativePath)`. For
every `QByteArray`, `strlen(constData()) <= size()` (strlen stops at an embedded NUL), so
every path that passes `:389` has `strlen <= 107 < 108 == sizeof(sun_path)`. There is no
input — including one with an embedded NUL, where `size()` is the larger number — for which
the guard passes and the copy overruns. The guard is the conservative of the two measures.

### Siblings checked (DoD 3)

- `openBoundSocket` (`:65`), the bind half of the same pair: same check at `:70-74`
  (`nativePath.size() >= sizeof(address.sun_path)`), so the two agree.
- `ControlServer::close()` reaches the path only through `m_path`, which `adoptListener()`
  (`:427`) sets from the already-validated `path`.
- Windows sibling: `ControlServerWin32.cpp:336-341` refuses an over-long pipe name with
  the same `invalid_args` kind (there is no filesystem object and no `sun_path` there).
- No other product file builds a `sockaddr_un`: within `src/`, only
  `ControlServerSocket.cpp:67` and `:125`.

The guard predates the finding: `git log -S 'the control socket path is too long'` shows it
introduced with the control socket itself (`795c207ea6`), carried through `e6050eed96`, and
moved into this file by the `cbbaf315f9` split — never absent
(`logs/git-evidence-1.log`, EXIT=0).

## The finding's scenario, run (not just read)

`logs/demo-long-socket-path.sh` (log: `logs/demo-1.log`) builds a real AF_UNIX socket file
at a 177-byte path (bind at a short path, rename it in — the only way such a file can
exist, because `bind()` itself rejects the long path) and then starts the built binary:

```
long socket path length: 177 bytes (limit is 107)
socket file at the long path: exists=True is_socket=True inode=518216692
before: inode=518216692 size=0 mode=755 mtime=1796089330
zene EXIT=1
--- stderr ---
control socket: the control socket path is too long (177 bytes; the limit is 107)
after:  inode=518216692 size=0 mode=755 mtime=1796089330
socket file untouched: YES
```

This is the finding's "when": a socket file stands at a 108+ byte path. The outcome is the
guard's own message and an unchanged inode — nothing was lstat()ed and classified, nothing
was unlinked, and the probe (and its `memcpy`) never ran.

## Why there is no regression test

The finding's fix (`return true` before the `memcpy`) changes no observable behaviour,
because the code it guards is unreachable with an over-long path. A test for it would pass
on the unmodified tree, which the brief counts as a wrong test, and its GREEN would be the
only colour obtainable. I changed no product code: `git diff --stat` is empty
(`logs/git-evidence-1.log`). The mechanical stand-in for "tests added or changed" is the
claim-only closure: FALSE-POSITIVE cited at `ControlServerSocket.cpp:389-394` plus the
single-call chain above.

## Commands run this session, with exit codes

| command | EXIT | log |
| --- | --- | --- |
| `bash logs/demo-long-socket-path.sh > logs/demo-1.log` | 0 (the script; `zene` inside exited 1 as recorded) | `logs/demo-1.log` |
| `cd build/tests && ctest -R 'ControlSocketPathSafety\|ControlServerDrainTest\|ControlSocketIntegration' --output-on-failure` | 8 (one test passed; one binary was not built; one needs a plugin — see Other findings) | `logs/test-1.log` |
| `cmake --build build --target ControlServerDrainTest -j4` | 0 | `logs/build-1.log` |
| `cd build/tests && ctest -R 'ControlServerDrainTest\|ControlSocketPathSafety' --output-on-failure` | 0 (2/2 passed) | `logs/test-2.log` |
| `git log -S 'the control socket path is too long' --oneline -- src/core/ControlServerSocket.cpp src/core/ControlServer.cpp` | 0 | `logs/git-evidence-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | `logs/gates-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-62` | 0 (`RESULT: PASS - submit`) | `logs/submit-1.log` |

The gates, verbatim from `logs/gates-1.log`:

```
feature-check kads-new-p23-62 (base 005dcb217, 1 changed files; logs in .../build/feature-check)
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

And the completion check, verbatim from `logs/submit-1.log`: every mechanical row PASS
(`commits on the branch`, `working tree clean`, `report ...`, `tests added or changed -
claim-only closure: independent QA must verify its cited code/contract`, `gates
(feature_check.py)`), `RESULT: PASS - submit`, EXIT=0. The five ASK items are answered
below.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it
   (exit codes)."** No product change exists to revert: `git diff --stat` is empty
   (`logs/git-evidence-1.log`, EXIT=0). The verdict is FALSE-POSITIVE, so the required
   artifact is a code reference, not a red/green pair; a red for this code is not
   constructible (see "Why there is no regression test").
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** No test was
   added. The runtime evidence is a single-process start-up refusal with no timing
   dependence: the inode before and after the run is compared byte for byte
   (`logs/demo-1.log`), and the refusal string is the guard's constant.
3. **"The fix is at the cause and complete: every caller and sibling checked."** No fix was
   made. Every caller was checked: `socketHasLiveListener` has one call site (`:184`),
   `classifySocketPath` one (`:241`), `mayBindPath` one (`:408`), `ControlServer::listen`
   one (`src/core/main.cpp:1482`); all are behind the guard at `:389-394`. The siblings —
   `openBoundSocket` (`:70-74`) and the Windows pipe-name check
   (`ControlServerWin32.cpp:336-341`) — already carry the same refusal.
4. **"No collateral damage."** No file under `src/`, `include/` or `plugins/` changed
   (submit_check's claim-only path). `ControlSocketPathSafety` — the suite that drives a
   live socket, a stale socket, a regular file and a directory through the real binary —
   passes in this tree (`logs/test-2.log`, EXIT=0), as does `ControlServerDrainTest`.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
   intended contract that shows it."** `src/core/ControlServerSocket.cpp:389-394` refuses
   `nativePath.size() >= sizeof(sockaddr_un::sun_path)` with `invalid_args` and returns
   before `mayBindPath` is called at `:408`; the probe's only call is `:184`, three frames
   below it. Nothing in `src/` calls these helpers directly (namespace at `:56-299`).
   Reinforced at runtime by `logs/demo-1.log`.

## Other findings (not fixed here)

- `ControlSocketIntegration` fails in this build tree for an environment reason unrelated
  to this finding: `The plugin "tripleoscillator" wasn't found or could not be loaded!
  Reason: "Plugin not found."` (`logs/test-1.log`). Only `zene` and the tests were built
  here; the plugin binaries are not. The test drives command dispatch and plugin
  discovery, not the socket path guard.
- `ControlServerDrainTest` was registered but had never been built in this tree
  (`ctest` reported `Not Run`, `Could not find executable .../build/tests/`
  `ControlServerDrainTest`). After building the target it passes. Worth knowing for other
  lanes that assume the test tree is fully built.
