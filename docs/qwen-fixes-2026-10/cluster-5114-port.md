FIXED

# cluster 5114-port — Port: The empty-project exit bypasses control-server cleanup

## Verdict evidence

The finding is **REAL** on this branch (worktree `kads-5114-port`,
branch `bugs/qwen-5114-port-port`).

- The control server is a stack `std::unique_ptr<ControlServer>` created and
  listening before the engine/project load: `src/core/main.cpp:1530-1545`.
- The render branch then exits with `exit(EXIT_FAILURE)` in three places
  reached after the server is listening, with no `close()`:
  - empty project (`Engine::getSong()->isEmpty()`, which is
    `TrackContainer::isEmpty()` via `Song : public TrackContainer`,
    `include/Song.h:108`, `src/core/TrackContainer.cpp:443`):
    `src/core/main.cpp:1560-1566` (pre-fix);
  - unknown `--capture-channel`
    (`busfreeze::armCapture` refuses when no channel matches,
    `src/core/MixerBusFreeze.cpp:274-292`):
    `src/core/main.cpp:1570-1576` (pre-fix);
  - refused surround export
    (`surroundexport::refusal`, `src/core/SurroundExport.cpp:123-142`):
    `src/core/main.cpp:1580-1587` (pre-fix).
- `exit()` runs no destructors, so the stack `unique_ptr` never destroyed
  the server and `ControlServer::close()`
  (`src/core/ControlServerSocket.cpp:472-527`, which unlinks the bound
  socket and removes the shutdown hook) never ran. The server's shutdown
  hook (`src/core/ControlServerSocket.cpp:465`) is only run by the
  forced-exit guard around `app->exec()`, which these early exits never
  reach — confirmed by control-flow inspection this session and by the
  manual reproductions below.
- The normal route already closes it (`src/core/main.cpp:2061-2064`);
  the listening-failure route `return`s (`src/core/main.cpp:1536-1542`),
  so its `unique_ptr` destructor runs `close()` — neither needed a change.
  The other `exit()` sites in the file (`fileCheck` at
  `src/core/main.cpp:324-340`, the FPE handler) run before the server
  exists and are not siblings.

Manual reproduction before the fix (newest binary `build/zene`, exit codes
and socket existence observed this session; full stdout/stderr in the log
folder):

- clip-less project + `--control-socket` + `render` → exit 1,
  "The project … is empty, aborting!", socket file left behind
  (`manual5114-clippless-nof.wav.out`, socket `srw-------` present).
- same project, `--channels surround` → still the empty-project sentence,
  exit 1, socket left behind.
- `tests/emptyproject.mmp` + `--capture-channel 424242` → exit 1,
  "Render refused: no mixer channel ch-424242 to capture", socket left.
- `tests/emptyproject.mmp` + `--channels surround` (stereo master) →
  exit 1, "Render refused: a surround export needs a surround master bus…",
  socket left.
- `tests/emptyproject.mmp` + socket, ordinary render → exit 0, socket
  removed by `main()`'s own `close()` (control case, already correct).
- same empty project without `--control-socket` → exit 1 with the same
  sentence (the fix's `if (controlServer)` guard preserves this).

## Fix

`src/core/main.cpp` (3 changed hunks, +10 lines): each of the three
refusals now calls `if (controlServer) { controlServer->close(); }`
between the existing `crashreporter::endSession()` /
`safestart::endSession()` calls and `exit(EXIT_FAILURE)`. Nothing else
changes: same refusal sentences, same exit code, same marker clearing,
same project loading. `close()` is idempotent
(`src/core/ControlServerSocket.cpp:472`), unlinks only the socket this
instance bound (inode check, lines 506-525), and removes the shutdown
hook — so a later normal shutdown cannot double-close. No header change,
no new files, no control command added, nothing on the audio thread
(the calls run once on the main thread at process exit), no undo path.

Registration: `src/core/main.cpp` is an inherited file, so one line was
appended to `tests/upstream-modifications.txt` (ends with newline).
`tests/fork-sources.txt` unchanged (no new product file).

## Regression tests

Added to the existing `tests/src/core/MainCliStartupTest.cpp`
(target `MainCliStartupTest`, already registered in
`tests/CMakeLists.txt:589` and linked to this build's `zene` with
`ZENE_SOURCE_DIR`, tests/CMakeLists.txt:2741-2745):

- `emptyProjectRenderExitRemovesTheControlSocket` — clip-less project,
  `--control-socket`, `render`: asserts EXIT_FAILURE, the
  "is empty, aborting!" sentence, socket file gone, both session markers
  gone.
- `refusedRenderExitsRemoveTheControlSocket` — the capture-channel and
  surround siblings: asserts EXIT_FAILURE, the refusal sentences, socket
  files gone.
- `emptyProjectWithoutSocketAndNormalRenderStillWork` — control case:
  bare empty render still exits EXIT_FAILURE with its sentence; ordinary
  render with a socket still exits success, leaves no socket, and writes
  the output WAV.

Deterministic: process exit + file existence only, no sleeps, no timing,
no network. Socket paths live under the test's `QTemporaryDir` home.

Test matrix: normal path (ordinary render + socket) ✓; failure paths
(empty project, bad capture channel, surround on stereo master) ✓;
no-socket path (guard branch) ✓; exhaustion/reconfiguration — not
applicable (no state, no loop; `close()` is idempotent); audio-thread —
not applicable (main-thread exit path only); platforms — POSIX socket
removal is the asserted behaviour; Windows named pipes have no file to
unlink and `closeWin32()` runs through the same `close()` call, so the
fix is platform-neutral (this box is Linux, unverified on Windows/MSVC).

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/5114-port.r2/logs`.

| Step | Command | EXIT |
|---|---|---|
| Build RED (tests only) | `cmake --build build -j4 --target zene MainCliStartupTest > …/build-red-5114.log 2>&1` | 0 |
| RED run | `cd build/tests && TMPDIR=/tmp ctest -R '^MainCliStartupTest$' --output-on-failure > …/test-red-5114.log 2>&1` | 8 (2 new FAILs: empty-project and capture socket left; control case PASS) |
| Build GREEN | `cmake --build build -j4 --target zene MainCliStartupTest > …/build-green-5114.log 2>&1` | 0 |
| GREEN run | `cd build/tests && TMPDIR=/tmp ctest -R '^MainCliStartupTest$' --output-on-failure > …/test-green-5114.log 2>&1` | 0 (Passed) |
| 4b save+reverse | `git diff -- src/core/main.cpp > …/fix-5114.patch && git apply -R …/fix-5114.patch` | 0 / 0 |
| 4b build reversed | `cmake --build build -j4 --target zene MainCliStartupTest > …/build-4b-reversed-5114.log 2>&1` | 0 |
| 4b test reversed | `cd build/tests && TMPDIR=/tmp ctest -R '^MainCliStartupTest$' --output-on-failure > …/test-4b-reversed-5114.log 2>&1` | 8 (same 2 FAILs) |
| 4b restore | `git apply …/fix-5114.patch` | 0 |
| 4b build restored | `cmake --build build -j4 --target zene MainCliStartupTest > …/build-4b-restored-5114.log 2>&1` | 0 |
| 4b test restored | `cd build/tests && TMPDIR=/tmp ctest -R '^MainCliStartupTest$' --output-on-failure > …/test-4b-restored-5114.log 2>&1` | 0 (Passed) |
| Integration control (reversed) | `git apply -R …/fix-5114.patch`; build `zene`; `TMPDIR=/tmp ctest -R '^ControlSocketIntegration$' > …/test-integration-control-5114.log 2>&1` | 8 — same `plugin.list` FAIL without the fix (pre-existing, see below) |
| Neighbours build | `cmake --build build -j4 --target zene MainCliStartupTest ControlShutdownHookTest ControlServerDrainTest > …/build-final-5114.log 2>&1` | 0 |
| Neighbours run | `cd build/tests && TMPDIR=/tmp ctest -R '^(ControlShutdownHookTest\|ControlServerDrainTest\|ControlShutdown\|ControlSocketPathSafety\|ControlSocketEmptyPath\|MainCliRenderTracksTest)$' --output-on-failure > …/test-neighbours-5114.log 2>&1` | 0 (6/6 Passed) |
| Gates | `python3 …/feature_check.py <worktree> > …/feature-check-5114.log 2>&1` | 0 (PASS table; 3 changed files) |

Note on `TMPDIR=/tmp`: this session's `TMPDIR` is the long
run path; `QTemporaryDir` under it makes the pre-existing
`failedControlSocketStartupClearsBothSessionMarkers` fail at
`QLocalServer::listen` with error 25 (path too long, confirmed this
session: fails with the run `TMPDIR`, passes with `TMPDIR=/tmp`,
`baseline-qlocal*.log`). That test is untouched by this change; the
`/tmp` prefix is used for every ctest run above so the family verdict is
comparable. The first family run also showed
`ControlShutdownHookTest`/`ControlServerDrainTest` as "Not Run" because
those binaries had not been built in this tree; after building them they
pass (neighbours run above).

## Collateral-damage check

- Only the three post-listen `exit()` sites change; the missing-socket run
  still exits 1 with the same sentence (control test), ordinary renders
  still succeed and write output (control test + neighbour
  `MainCliRenderTracksTest`), and `close()` unlinks only this instance's
  bound inode, so it cannot delete another instance's socket.
- No saved-data or project-loading behaviour changes; no limits added.
- `ControlSocketIntegration` fails identically with and without the fix
  (`FAIL: plugin.list is not broken down by format: {'ladspa': 10}`,
  `test-integration-control-5114.log` vs `test-family-5114.log`) — a
  pre-existing environment/plugin-inventory issue on this box, not caused
  by this change. Listed under Other findings; not fixed here.

## Self-check

- REAL with file:line evidence above (`src/core/main.cpp:1530`,
  `src/core/main.cpp:1560` pre-fix, `src/core/ControlServerSocket.cpp:472`).
- Regression test fails without the fix and passes with it (RED exit 8,
  GREEN exit 0, and the independent 4b reverse/reapply pair exit 8 then 0).
- All siblings of the changed pattern checked: the other two post-listen
  `exit()` sites fixed; listen-failure `return` and normal `close()` route
  verified already-correct; pre-server `exit()` sites verified out of scope.
- No collateral damage: control cases in the new tests + neighbour family
  (6/6) pass; `ControlSocketIntegration` failure proven pre-existing.
- Realtime/undo/commands: main-thread exit path only; no audio-thread
  code, no undo, no new control command.
- Registration and gates: `feature_check.py` exit 0, all PASS (see table);
  `tests/upstream-modifications.txt` appended with trailing newline.
- No skip/xfail added to any test; no existing test weakened (the only
  test-file change is additive).

## Other findings

- `ControlSocketIntegration` (test #1015) fails on this box with and
  without this fix: `plugin.list is not broken down by format:
  {'ladspa': 10}`. Behavioural/inventory issue unrelated to socket
  cleanup; left for its own lane.
- The shell `TMPDIR` for this run is long enough to break
  `QLocalServer` name lengths in `MainCliStartupTest`'s pre-existing
  socket-occupier case; runs here used `TMPDIR=/tmp` for comparability.
  Not a product defect.
