FALSE-POSITIVE

Cluster new-p19-2: "Rescans may race with cache readers" (Luna BUG 10, `src/core/ControlCommandsPluginScanEdit.cpp:315` historical).

## Verdict

No product change is made. On this branch the scan-cache readers
(`plugin.scan_cache_get_state`, `plugin.scan_cache_list`, `plugin.scan_cache_lookup`)
and the writers (`plugin.rescan`, `plugin.scan_cache_quarantine_add` /
`_remove`) cannot run concurrently: every command handler is marshalled onto
the UI thread and executed serially there, and the synchronous rescan never
pumps the event loop, so no reader can interleave with it. The one scan that
does yield between files — the background rescan — runs each chunk as a
UI-thread timer turn, publishes each new cache record deliberately between
turns (the documented contract, asserted by the end-to-end test), and
`plugin.rescan` is already refused `busy` while it is active. The
synchronization the finding asks for ("serialize scan-cache operations")
already exists; it is UI-thread confinement plus that `busy` guard, not a
mutex. A regression test of this path would pass with and without any new
code, so none was added.

## Evidence

1. **All handlers run on the UI thread, serially.** `include/ControlRegistry.h:108`:
   "Handlers always run on the UI thread." Enforcement:
   `ControlRegistry::runOnUiThread` (`src/core/ControlRegistry.cpp:219-230`)
   runs the handler inline when already on the app thread, and otherwise posts
   it with `Qt::BlockingQueuedConnection` and blocks the caller until it
   finishes. `dispatch()` wraps every handler in that hop
   (`src/core/ControlRegistry.cpp:274-297`). A client on another thread
   therefore waits; it does not execute alongside.
2. **Every reachable surface funnels through that one dispatch.**
   - POSIX control socket: `ControlServer` is created on the app thread
     (`src/core/main.cpp:1484`, `std::make_unique<ControlServer>(registry)`),
     its `QSocketNotifier` activations run there, and `dispatchLine` calls
     `m_registry->invoke(...)` (`src/core/ControlServer.cpp:565`). Two
     clients' lines are processed one activation at a time.
   - Windows named pipe: `win32Dispatch` posts work to the server's own
     thread under a semaphore (`src/core/ControlServerWin32.cpp:640-675`,
     "the control surface has always been served from one thread"), then the
     registry hops it to the UI thread as above.
   - Collaboration peers reach the same `dispatchLine` via
     `CollabSession::handlePeerRequest` (`src/core/CollabSessionSync.cpp:161`),
     and `CollabHost::drainRequests` additionally refuses to run a queued
     peer request while a nested event loop is active
     (`src/core/CollabHost.cpp:324-325,339` — "a peer's command never runs
     inside another command").
   - OSC goes through `registry->invoke` (`src/core/OscBridge.cpp:375`) on the
     app thread (`OscServer` is parented to `QCoreApplication::instance()`,
     `src/core/OscServer.cpp:62`).
   - The GUI quarantine dialog calls `ControlRegistry::invoke`
     (`src/gui/PluginQuarantineMenu.cpp:61-64`), same path.
   - No product code calls the scan read/edit handler functions directly:
     they are referenced only by the registration lambdas
     (`src/core/ControlCommandsPluginScan.cpp:350,376,406`;
     `src/core/ControlCommandsPluginScanEdit.cpp:374,404,442`).
     `invokeInProcess` has exactly one production caller, for
     `plugin.param_set` (`plugins/ModularSynth/ModularSynthView.cpp:161`),
     not for any scan command.
3. **The synchronous rescan cannot be interleaved.** `handleRescan` calls
   `factory->discoverPlugins()` inline (`src/core/ControlCommandsPluginScanEdit.cpp:325`).
   The scan path contains no `processEvents`, no `QEventLoop`, and no
   `exec()` — verified by counting occurrences in `PluginFactory.cpp`,
   `PluginFactoryScanDetail.h`, `PluginFactoryBackgroundScan.cpp`, and both
   scan command files: all zero. While it runs, the UI thread is inside the
   handler; another client's handler waits in the blocking hop (item 1).
4. **Scan-versus-scan is already serialized.** `handleRescan` refuses with
   typed `busy` while a background run is active
   (`src/core/ControlCommandsPluginScanEdit.cpp:313-319`), and
   `startBackgroundScan` refuses a second run
   (`src/core/PluginFactoryBackgroundScan.cpp:96-104`). The cache is re-read
   at the top of each synchronous scan (`m_scanCache.load()`,
   `src/core/PluginFactory.cpp:244`), so a quarantine edit can never be
   half-applied by two scans.
5. **The background run's mid-run visibility is the intended contract, and
   is still serialized.** Chunks are `QTimer` turns on the UI thread
   (`src/core/PluginFactoryBackgroundScan.cpp:302-306`); the pool worker is
   handed only a path, calls `QLibrary::load()`, and reports back with a
   queued call naming its run (`:254-264`) — it never touches the factory or
   cache. Records are stored live as they are taken
   (`include/PluginFactory.h:230-232`, `backgroundScanSink()` at
   `src/core/PluginFactory.cpp:222-226`), so a reader between turns sees a
   consistent prefix of the run — exactly what
   `tests/control-plugin-scan-background.py` asserts (the cancelled run's
   newly scanned candidate is in `plugin.scan_cache_list` afterwards,
   lines 443-457). The design record states the same contract:
   `docs/PLUGIN-SCAN-CACHE.md:221-225` ("records are stored live as they are
   taken, so the Modules list shows them mid-run"; "`plugin.rescan` is
   refused while a run is active"). A quarantine edit made mid-run takes
   effect on the next run by design — the run snapshots the list when it
   plans (`src/core/PluginFactoryBackgroundScan.cpp:207-218`), documented at
   `docs/PLUGIN-SCAN-CACHE.md:222-223`. That is a deferred effect, not a
   torn read.
6. **Readers never observe storage while it is being mutated, even within
   one handler.** `PluginScanCache::records()` returns a sorted by-value
   copy (`src/core/PluginScanCache.cpp:333-343`); `quarantineEntries()`
   returns a copy (`include/PluginScanCache.h:164`); the lookup handler
   copies every field it reports while on the UI thread
   (`src/core/ControlCommandsPluginScan.cpp:271-284`). The audio thread
   never touches any of this (`include/PluginScanCache.h:103-105`;
   `docs/PLUGIN-SCAN-CACHE.md:201-207`).

## Residual risk (disclosed, not fixed here)

- Confinement rests on the scan path never pumping the event loop. The one
  place third-party code runs inside the synchronous scan is
  `QLibrary::load()` / symbol resolution during `dlopen`
  (`src/core/PluginFactoryScanDetail.h:157-191`). A plug-in whose static
  initializer spun a nested Qt event loop could in principle let another
  command dispatch re-entrantly while `m_files` is being mutated. No
  in-tree plug-in does this, the design explicitly accepts main-thread-only
  execution (`docs/PLUGIN-SCAN-CACHE.md:192-207`), and the registry has no
  re-entrancy guard for any command — adding one just for the scan cache
  would move the whole control surface, outside this cluster. Flagged for
  the owner.
- `PluginFactory::instance()` itself is an unlocked singleton
  (`src/core/PluginFactory.cpp:107-113`), but its construction site is the
  UI/GUI thread per `docs/PLUGIN-SCAN-CACHE.md:195-200`, and the background
  worker never calls it. Not part of this finding's scenario (two socket
  clients).

## Commands run and EXIT codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p19-2.r1/logs/`
(`001`-`006`; feature-check logs also under
`<worktree>/build/feature-check/`).

| Step | Command | EXIT |
| --- | --- | --- |
| Build scan-cache test | `cmake --build build --target PluginScanCacheTest -j4` (log `001-build-PluginScanCacheTest.log`) | 0 |
| Scan-cache test, before verdict | `ctest -R PluginScanCacheTest --output-on-failure` from `build/tests` (log `002-test-PluginScanCacheTest-before.log`) | 0 (1/1 passed) |
| Whole scan family, first run | `ctest -R PluginScan --output-on-failure` from `build/tests` (log `003-test-PluginScan-family.log`) | 8 — `PluginScanWorkerTest` "Not Run": its binary had not been built yet; the other three passed |
| Build missing test binary | `cmake --build build --target PluginScanWorkerTest -j4` (log `004-build-PluginScanWorkerTest.log`) | 0 |
| Whole scan family, rerun | `ctest -R PluginScan --output-on-failure` from `build/tests` (log `005-test-PluginScan-family2.log`) | 0 (4/4 passed: PluginScanCacheTest, PluginScanWorkerTest, ControlPluginScanCommands, ControlPluginScanBackground) |
| Gates before report | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (log `006-feature-check-pre.log`) | 0 (all PASS, 0 changed files) |
| Gates after report | same command (log `007-feature-check-post.log`) | 0 (all PASS, 1 changed file: this report) |

No `zene` rebuild was needed for a verdict-only change; the built test
binaries exercise the current product code. TSan does not run on this box
(procedure note); the argument above is a confinement proof, not a race
detector result.

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p19-2.md` (this report)

No product code, test, registration or header changed.

## Self-check

- **Regression test fails with the product change reverted and passes with
  it (exit codes):** not applicable — there is no product change to revert.
  The verdict is FALSE-POSITIVE: the existing tests
  (`PluginScanCacheTest`, `PluginScanWorkerTest`, `ControlPluginScanCommands`,
  `ControlPluginScanBackground`) pass on this branch (log
  `005-test-PluginScan-family2.log`, EXIT=0) and would pass identically
  under any added lock, because the handlers cannot overlap. Procedure
  step 2 (not real → report with evidence) applies.
- **Test is deterministic (seam or injected values):** not applicable, no
  test added. The ends-to-end background test cited above
  (`tests/control-plugin-scan-background.py`, run as part of the family)
  uses the engine's own `pace_ms` seam, not sleeps, to observe mid-run
  state.
- **Fix at the cause and complete; every caller and sibling checked:** no
  fix was made. The surfaces walked for this verdict: POSIX control socket,
  Windows named-pipe transport, collaboration peer requests, OSC bridge,
  GUI quarantine dialog, `invokeInProcess`, and direct handler calls. All
  reach the scan handlers only through `ControlRegistry::dispatch` →
  `runOnUiThread`, or not at all. Sibling commands in the same files
  (`plugin.scan_start` / `scan_status` / `scan_cancel`,
  `plugin.scan_cache_quarantine_add` / `_remove`) share the same dispatch
  and the same `busy` guard pair; `plugin.rescan` is also a
  collaboration-local id (`src/core/CollabPolicy.cpp:68-69`), so a peer
  never makes the host run it, and reads are routed `Local`
  (`src/core/CollabPolicy.cpp:219,261`).
- **No collateral damage:** nothing changed in product code, so old
  projects, saved caches, limits and callers are unaffected by definition.
- **FALSE-POSITIVE evidence (file:line):**
  `include/ControlRegistry.h:108` (handlers always on UI thread);
  `src/core/ControlRegistry.cpp:219-230,274` (blocking marshalling);
  `src/core/ControlServer.cpp:565` and `src/core/main.cpp:1484` (POSIX
  socket on the app thread into `invoke`);
  `src/core/ControlServerWin32.cpp:640-675` (Windows single dispatch
  thread); `src/core/CollabHost.cpp:324-325,339` (no peer command inside
  another); `src/core/ControlCommandsPluginScanEdit.cpp:313-319,325`
  (busy guard, inline synchronous scan);
  `src/core/PluginFactoryBackgroundScan.cpp:16-20,207-218,254-264,302-306`
  (UI-thread chunks, worker isolation, planned quarantine snapshot);
  `src/core/PluginScanCache.cpp:333-343` (by-value reader copy);
  `docs/PLUGIN-SCAN-CACHE.md:201-207,221-225` (thread contract and
  deliberate live publication).
- **Gates row:** `feature_check.py` runs green before the report (log
  `006-feature-check-pre.log`, EXIT=0) and after it (log
  `007-feature-check-post.log`, EXIT=0, 1 changed file). `submit_check.py`
  is run last, after the commit; its verdict is recorded in the session
  log and any FAIL it raises is addressed before submission.
