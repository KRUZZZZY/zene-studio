FIXED

# Cluster 4089 — Windows close races with the accept thread's pipe-name read

## Verdict evidence (REAL, confirmed in this session)

Pre-fix code, read this session:

- `src/core/ControlServerWin32.cpp:398` — accept thread entry read the shared
  member unsynchronized: `const std::wstring name = m_pipeName.toStdWString();`
- `src/core/ControlServerWin32.cpp:432` — accept thread re-read it on the
  `CreateNamedPipeW` failure path via `qPrintable(m_pipeName)`.
- `src/core/ControlServerWin32.cpp:685` — `m_pipeName.clear();` in
  `closeWin32()` ran BEFORE the join at old `:690` (`m_acceptThread.join();`).
- `include/ControlServer.h:256` — `QString m_pipeName;` plain member, unlike
  the adjacent `std::atomic<bool> m_win32Quit`.
- `src/core/ControlServerWin32.cpp:377` — `m_acceptThread.start([this]() {
  win32AcceptLoop(); });` handed the thread only `this`, no copy.
- Contrast already in the tree: old `m_path.clear()` at `:713` was correctly
  deferred until after both joins — the intended ordering `m_pipeName` broke.

Trigger: close (directly, via the destructor at `ControlServer.cpp` `close()`,
or via the BUG 15 retry at `listenWin32` old `:354`) immediately after listen,
while the acceptor is copying the name or reporting a pipe-creation error.
`QString` read vs `clear()` write with no synchronization is a data race.

## Fix (both halves of the brief's remedy, cause-level)

1. Thread-owned copy: `win32AcceptLoop` now takes `QString pipeName` by value
   (`include/ControlServer.h:228`, defined
   `src/core/ControlServerWin32.cpp:401`); both reads use the parameter
   (`pipeName.toStdWString()` at `:403`, `qPrintable(pipeName)` on the error
   path). The sole caller captures by value at start
   (`src/core/ControlServerWin32.cpp:382`:
   `m_acceptThread.start([this, path]() { win32AcceptLoop(path); });` —
   thread creation is the happens-before edge, so the copy can never race).
2. Join-before-clear: `m_pipeName.clear()` moved to
   `src/core/ControlServerWin32.cpp:719`, after `m_acceptThread.join()`
   (`:696`) and the client joins, beside `m_path.clear()` (`:720`). The quit
   flag + `SetEvent` at `:687-688` are untouched and still signal first.

Siblings checked: the only caller of `win32AcceptLoop` is `:382` (grep);
`win32ClientLoop` never reads `m_pipeName` (grep: remaining hits are the
assignment at `:370`, the clear at `:719`, and comments). Idempotence kept:
`RestartableThread::join()` is a documented no-op when never started and
`clear()` on an empty `QString` is a no-op, so never-started servers and the
BUG 15 retry path (`listenWin32` calls `close()` first) behave exactly as
before. No audio-thread code touched (transport threads only, no new
allocation/lock/wait on the realtime path); no control command added; no
saved-data surface involved.

## Regression test

`tests/control-win32-pipe-race-check.py`, registered as ctest
`ControlWin32PipeRaceCheck` (all platforms with a python3; the Win32 TU
compiles to nothing on POSIX so the race itself cannot execute here — local
TSan does not run on this box either). The check is deterministic (no sleeps,
no timing): it strips comments/literals, brace-matches the three functions,
and asserts (1) the acceptor body contains no `m_pipeName` read, (2)
`closeWin32` clears `m_pipeName` only after `m_acceptThread.join()`, and
(3) `listenWin32` passes the name by value into a by-value parameter
(declaration + definition). It first runs its detectors over synthetic
racy/fixed snippets so a broken detector fails loudly instead of passing
vacuously. Registered in `tests/CMakeLists.txt` (after `ControlNamedPipeSmoke`)
with an `upstream-modifications.txt` reason; the check file is in
`tests/fork-sources.txt`. New helpers were refactored to CCN ≤ 10 after the
complexity gate flagged the first version (see gates below).

Honest limit: the runtime race on Windows (suspended-acceptor + detector, per
the brief's test plan) was NOT executed in this session — this box is Linux
and the TU is empty here. What is proved locally is that both race sites are
gone by construction (thread-owned copy + join-before-clear) and that the
check fails without the fix and passes with it (below).

## Commands run (all output in the run log folder; EXIT as recorded)

RED (before fix):
- `cmake --build build --target zene -j4` → `logs/build-red-1.log` EXIT=0
- `ctest -R '^ControlWin32PipeRaceCheck$' --output-on-failure --no-tests=error`
  (from `build/tests`) → `logs/test-red-ctest-1.log` EXIT=8: Failed, all three
  invariants reported.
- `python3 tests/control-win32-pipe-race-check.py .` → `logs/test-red-1.log`
  EXIT=1 (direct run of the first version).

GREEN (with fix):
- `cmake --build build --target zene ControlServerDrainTest -j4` →
  `logs/build-green-1.log` EXIT=0
- `cmake --build build --target ControlShutdownHookTest -j4` →
  `logs/build-green-2.log` EXIT=0 (family member initially not built; its
  "Not Run" in `logs/test-green-1.log` was that omission, fixed by this build)
- `ctest -R '^(ControlWin32PipeRaceCheck|ControlServerDrainTest|ControlShutdownHookTest)$' --output-on-failure --no-tests=error`
  → `logs/test-green-2.log` EXIT=0, "100% tests passed out of 3".

Procedure 4b (test catches the bug), run twice — first with the initial test
version, then again after the complexity refactor so the proof covers the
shipped test:
- `git diff -- src/core/ControlServerWin32.cpp include/ControlServer.h > logs/fix.patch`
  EXIT=0; `git apply -R logs/fix.patch` EXIT=0; rebuild EXIT=0
  (`logs/build-4b-red.log`, then `logs/build-4b2-red.log`).
- Without fix: `logs/test-4b-red.log` EXIT=8; final version:
  `logs/test-4b2-red.log` EXIT=8 — `ControlWin32PipeRaceCheck` Failed with all
  three messages while `ControlServerDrainTest` and `ControlShutdownHookTest`
  Passed (67%).
- `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0
  (`logs/build-4b-green.log`, then `logs/build-4b2-green.log`).
- With fix: `logs/test-4b-green.log` EXIT=0; final version:
  `logs/test-4b2-green.log` EXIT=0, "100% tests passed out of 3".

Gates:
- `python3 .../feature_check.py <worktree>` first run EXIT=1
  (`logs/feature-check-1.log`): complexity NEW flags on the new test's helpers
  (`strip_comments_and_strings` CCN 24, `main` CCN 12) — refactored, test
  behaviour unchanged (re-proved by the 4b2 cycle above). Second run EXIT=0
  (`logs/feature-check-2.log`): all eight rows PASS, complexity and
  file-length "no new item in your files".

## Self-check

Answers to the `submit_check.py` ASK items, with the evidence above:

1. **RED/GREEN exit codes.** With the product change reverted
   (`git apply -R logs/fix.patch`, EXIT=0) and rebuilt (EXIT=0), the family
   ctest exits 8 with `ControlWin32PipeRaceCheck` Failed and both siblings
   Passed (`logs/test-4b2-red.log`; same shape in `logs/test-4b-red.log` for
   the pre-refactor test version). With the change reapplied
   (`git apply logs/fix.patch`, EXIT=0) and rebuilt (EXIT=0), the same command
   exits 0, "100% tests passed out of 3" (`logs/test-4b2-green.log`).
2. **Deterministic.** The test uses no wall-clock timing, sleeps or races. Its
   seam is static and total: comments/literals are blanked, the three function
   bodies are brace-matched, and the two race invariants are checked by
   position/membership; synthetic racy and fixed snippets are run through the
   same detectors first (`self_test()`), so a broken detector fails loudly.
   The Windows runtime race itself cannot execute on this Linux box (the TU
   compiles to nothing on POSIX and local TSan is unavailable) — that limit is
   stated in the report body rather than papered over.
3. **At the cause, complete.** Both read sites now use the thread-owned
   by-value parameter (entry copy and `CreateNamedPipeW` error path — the
   second read is the one a partial fix would leave racing), and
   `closeWin32` clears `m_pipeName` only after both joins, mirroring
   `m_path`. The sole caller (`listenWin32` start lambda) and the declaration
   (`include/ControlServer.h:228`, inside the `Q_OS_WIN` guard) were changed
   together; grep confirms `win32ClientLoop` never read the member and no
   other caller exists. Never-started and BUG 15 retry paths stay idempotent
   (`RestartableThread::join()` no-op, `QString::clear()` on empty no-op);
   the quit flag/`SetEvent` order is unchanged.
4. **No collateral damage.** Transport-lifecycle only: no protocol, command,
   limit or saved-data change; no check added that could reject a legitimate
   caller (the new test asserts source invariants, it does not gate runtime
   behaviour). The POSIX build is token-identical in effect (all Win32
   changes sit inside `#if defined(Q_OS_WIN)`), `zene` rebuilt EXIT=0, and the
   POSIX family (`ControlServerDrainTest`, `ControlShutdownHookTest`) passes
   with the fix. Existing projects/load paths are untouched.
5. **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable — verdict is FIXED on
   pre-fix code read this session (`ControlServerWin32.cpp` old `:398`, `:432`,
   `:685` vs join at old `:690`).
