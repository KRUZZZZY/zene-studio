FIXED

# testfix-ControlSocketPathSafety — the path decision must reach stderr

## What the finding was, and what was actually wrong

The patrol saw `ControlSocketPathSafety` fail on the fix base with, in its words, "no typed refusal, stale
socket not cleaned" for the regular-file / stale-socket / directory cases. The classifier was correct all
along (`mayBindPath`, `src/core/ControlServerSocket.cpp:237`): a regular file or a symlink is `refused`, a
directory is `invalid_args`, a stale socket is unlinked and announced. What was wrong is **where those two
lines went**: both were written with `qWarning`, so Qt's logging configuration decided whether a launcher
ever saw them. A muted or redirected warning is indistinguishable from "nothing was refused": the instance
exits 1, the file survives, the stale socket is replaced — and the log says nothing, which is exactly the
report's symptom.

Evidence, all from this session:

* `tests/control-socket-path-safety.py` was green on the base as built here: `ctest -R '^ControlSocketPathSafety$'`
  → 9/9 cases PASS, EXIT=0 (`logs/test-repro-1.log`, `logs/test-repro-2.log`).
* The same script, same harness, same binary, fails with the patrol's wording when Qt's warnings do not reach
  stderr — reproduced twice: `logs/probe_case.py` output in `logs/probeA.log` and a `runpy` invocation in
  `logs/runpy-1.log` both print `no typed refusal on stderr ...` and `the app log does not say the stale
  socket ... was unlinked`. In those runs the plain `control socket: <message>` line that `main.cpp` writes
  with `fprintf` is still on stderr while the typed line is not: the two lines have different writers, and
  that asymmetry is what identified the one that was being dropped.
* The deterministic form of the same condition is the documented Qt switch this tree already uses to bound a
  noisy log (`docs/050-features/Q050-481.3.md`): `QT_LOGGING_RULES='default.warning=false'`. Before the fix
  the typed refusal disappears (`typed refusal present: False`, `logs/probe_quiet.log`); the same probe after
  the fix has it (`True`, `logs/probe_after_quiet.log`).

## The fix (cause, not symptom)

`src/core/ControlServerSocket.cpp`

* `reportTypedError()` (`:326`, write at `:343-345`) now builds `control socket: <wire object>` and writes it
  to stderr with `std::fwrite` + `std::fflush`, instead of `qWarning`. `<cstdio>` added at `:35`.
* The stale-socket notice in `mayBindPath()` (`:271-277`) does the same, so "unlinking the stale socket file
  … left by an earlier instance" also survives muted logging.
* Both lines are byte-identical to the `qWarning` shape they replace, including the `control socket: `
  prefix: `logs/probe_env_start.log` (before) and `logs/probe_after_normal.log` (after) start with the same
  `control socket: {"error":{"kind":"refused",...` bytes.
* `docs/CONTROL-SOCKET-PATH-SAFETY.md` §3 gains one paragraph recording that these two contract lines are
  written directly, and why.

Completeness: `reportTypedError` is the single reporter for both transports — POSIX `listen()` and the
Windows named pipe, which reaches it through the same `fail()` lambda (`:374-379`, `:400`) — so the Windows
refusal path gets the same guarantee. The only other `qWarning` in the file was the stale notice; `main.cpp`'s
own human line (plain `fprintf`) is untouched.

## The regression test

New module `tests/control_socket_path_logging.py` (registered in `tests/fork-sources.txt`), two cases wired
into `tests/control-socket-path-safety.py:73,571-572`. It spawns the real binary with
`Instance(extra_env={"QT_LOGGING_RULES": "default.warning=false"})` — the `extra_env` seam the harness already
has — and asserts (a) a regular file still gets the typed `refused` line naming the path and stays
byte-identical, (b) a stale socket is still replaced, answers `control.ping`, and the unlink notice is on
stderr naming it. No sleeps, no wall-clock assertions; the only time bound is the `REFUSAL_TIMEOUT` wait for
process exit that every refusal case in this file already uses.

Why a separate module: `control-socket-path-safety.py` is at 489 of Gate 7's 500 code lines; the two cases
are 3 code lines there (492 now) and 72 in the new file.

Test matrix: normal free path (existing `case_free_path`, unchanged), failure — regular file / symlink /
directory / live socket (existing cases, unchanged) **plus the muted-logging variant (new)**, exhaustion —
over-cap request line (existing), reconfiguration — a second `listen()` is refused by `pathValidationError`
(`ControlServerSocket.cpp:354-357`, not touched by this fix, covered by `ControlShutdownHookTest`), audio
thread — nothing here runs per period: both writers are called only from `ControlServer::listen()`, which
`main.cpp` calls once before `Engine::init()`; no allocation on the audio thread, no new lock, no command,
no undo step. Supported platforms: the writer is shared by POSIX and the Windows pipe path and uses only
`<cstdio>`; the new *test* is POSIX-only like the file it extends (AF_UNIX fixtures), which is why it lives
there rather than in a new ctest.

## Commands and exit codes (copied from the logs)

| # | command | EXIT | log |
|---|---------|------|-----|
| 1 | `cd build && cmake --build . --target zene -j4` | 0 | `build-2.log` |
| 2 | `cd build/tests && ctest -R '^ControlSocketPathSafety$' -V --output-on-failure` (test added, fix not applied) | **8** | `test-red-1.log` |
| 3 | `git diff -- src/core/ControlServerSocket.cpp > logs/fix.patch` | 0 | 46 lines |
| 4 | `git apply -R logs/fix.patch` | 0 | — |
| 5 | `cd build && cmake --build . --target zene -j4` | 0 | `build-3-reverted.log` |
| 6 | `cd build/tests && ctest -R '^ControlSocketPathSafety$' --output-on-failure` (fix reverted) | **8** | `test-red-2-reverted.log` |
| 7 | `git apply logs/fix.patch` | 0 | — |
| 8 | `cd build && cmake --build . --target zene ControlShutdownHookTest -j4` | 0 | `build-4-restored.log` |
| 9 | `cd build/tests && ctest -R '^ControlSocketPathSafety$' --output-on-failure` (fix restored) | **0** | `test-green-2-restored.log` |
| 10 | `cd build/tests && ctest -R '^(ControlShutdownHookTest\|ControlCrashReporter\|ControlShutdown\|ControlNegativeControl\|ControlSocketPathSafety\|ControlOversizedRequestLine\|ControlAbsentSocket\|ControlSurfaceHardening)$' --output-on-failure` | 8 | `test-family-2.log` — 7/8 pass; `ControlShutdownHookTest` fails on this session's long `TMPDIR` ("the control socket path is too long (123 bytes; the limit is 107)") |
| 11 | `cd build/tests && TMPDIR=/tmp ctest -R '^ControlShutdownHookTest$' --output-on-failure` | **0** | `test-shutdownhook-tmpdir-1.log` — same test, short temp dir, PASS |
| 12 | `cd build/tests && ctest -R '^ControlSocketIntegration$' --output-on-failure` on the **reverted** binary | 8 | `test-integration-reverted.log` — `FAIL: plugin.list is not broken down by format: {'ladspa': 10}`; fails identically with and without this fix (this build tree carries no VST/LV2 modules), so it is not a regression from this change |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1.log` (table below) |

Gates (`gates-1.log`): fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS,
check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS ("no new item in your files"),
file-length PASS ("no new item in your files"), RESULT: PASS, EXIT=0.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Rows 2, 6,
  9 above: the two new cases fail without the product change (`EXIT=8`, `test-red-1.log` /
  `test-red-2-reverted.log` — `no typed refusal on stderr`, `the app log does not say the stale socket … was
  unlinked`) and pass with it (`EXIT=0`, `test-green-2-restored.log`, 11/11 cases). The patch was produced by
  `git diff -- src/core/ControlServerSocket.cpp` (product file only) and reversed/restored with
  `git apply -R` / `git apply`, both EXIT=0.
* **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the harness's existing
  `extra_env`, injected as `QT_LOGGING_RULES=default.warning=false` (`tests/control_socket_path_logging.py:34`)
  — a Qt configuration value, not a delay or a race: the same value produced the same result in every run
  this session (muted before the fix: `logs/probe_quiet.log`; unmuted after: `logs/probe_after_quiet.log`).
  The cases wait for the process to exit and for the listening socket, both bounded by the file's existing
  `REFUSAL_TIMEOUT`, and assert on content, never on elapsed time.
* **The fix is at the cause and complete: every caller and sibling checked.** `reportTypedError` is the only
  writer of the typed refusal and is called from the single `fail()` lambda in `ControlServer::listen()`,
  which serves both the POSIX socket and the Windows named pipe (`listenWin32`), so both transports are
  covered by one change; the stale-socket notice is the only other contractual line in the file and was
  changed the same way. No other file writes these lines (`grep 'unlinking the stale socket'` matched only
  `ControlServerSocket.cpp:273` and the two assertions in the Python test).
* **No collateral damage.** No save format, project file, command, limit or undo step changed; the two lines
  are byte-identical to what was printed before (same prefix, same JSON), so every existing reader — including
  the nine pre-existing cases of this test — behaves exactly as before (they pass in both the red and green
  runs). `case_free_path` still asserts the absence of the typed line and of the unlink notice on a free path.
* **Realtime / undo / commands.** Nothing was added on the audio thread: `reportTypedError` and the notice
  are called once from `ControlServer::listen()` on the main thread before `Engine::init()`; no control
  command, no undo step, no `ControlCommandsSnapshot` change (no `ControlCommands*`/`ControlRegistry*` file is
  in the diff).
* **ALREADY-FIXED / FALSE-POSITIVE item.** Not applicable — the verdict is FIXED; the evidence for the
  defect is the file:line and log citations above.

## Other findings

* `ControlShutdownHookTest` fails in this session because the session `TMPDIR` makes its temp socket paths
  exceed `sun_path` (123 > 107 bytes). It passes with `TMPDIR=/tmp` (row 11) — an environment sensitivity of
  that test, not touched here.
* `ControlSocketIntegration` fails on this build tree for a plugin-format reason (`plugin.list` reports only
  `ladspa`), with and without this change (row 12).
* The `qWarning` → stderr loss also affects any other product line written with `qWarning` before the engine
  starts; only the two control-socket contract lines were in scope here.
