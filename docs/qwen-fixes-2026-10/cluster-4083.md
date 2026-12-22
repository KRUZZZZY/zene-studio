FIXED

# Cluster 4083 — an empty Windows pipe name can report successful startup

## Verdict: REAL

The scout's chain is present verbatim in this tree:

1. `src/core/ControlServerWin32.cpp:90` — `kPipeNamespace` is `"\\\\.\\pipe\\"` (9 chars including the trailing backslash); the pipe-name component follows it.
2. `:330-341` (pre-fix) — `listenWin32()` validated only `startsWith(kPipeNamespace, CaseInsensitive)` and the 256-char maximum. Nothing required a non-empty component, so exactly `\\.\pipe\` passed both checks.
3. `:372-378` (pre-fix numbering) — success set `m_win32Listening.store(true)`, registered the shutdown hook, started the accept thread and returned `ControlErrorKind::None` without ever calling `CreateNamedPipeW`.
4. `:416-433` — pipe creation happens later on the accept thread; an empty name fails there asynchronously (`qWarning` + `break`), and `:491` clears `m_win32Listening` only then. The in-code comment at `:343-346` admits this failure "`listen()` cannot report, because it has already returned".
5. `src/core/ControlServerSocket.cpp:386-388` — `listen()` returns `true` on `None`, and `src/core/main.cpp:1505` prints `control socket listening on %s` and startup continues. argv reaches `listen()` verbatim (`main.cpp:1493` only checks the whole string is non-empty).

So `listen("\\\\.\\pipe\\", ...)` reported successful startup for a listener that could never accept a connection.

## Fix

`include/ControlPipePath.h` + `src/core/ControlPipePath.cpp` (new,
cross-platform, pure Qt — the `ControlSampleArray` pattern): the
empty-name and over-length shape checks live in
`control::pipePathShapeError()`, and `listenWin32()` refuses on its
non-empty result right after the prefix check, before any state is set
(`m_win32Listening`/`m_path`/hook):

```cpp
QString pipePathShapeError(const QString& path)
{
	if (path.size() <= kPipeNamespace.size())
	{
		return QStringLiteral("the control socket path names the pipe namespace "
			"without a pipe name (\"\\\\.\\pipe\\<name>\" needs a non-empty "
			"name); got \"%1\"").arg(path);
	}
	if (path.size() > kMaxPipeNameChars) { /* ...unchanged message... */ }
	return QString();
}
```

Round 2 (the send-back): round 1's helper lived inside the Win32-only
TU, so on Linux the regression slot could only scan source tokens —
and it passed with the comparison mutated from `<=` to `<`. The rules
now live in a TU compiled on every platform and called by
`listenWin32()` on Windows, so the slot executes the real function
everywhere (see Test matrix). Factoring them out also keeps
`listenWin32()` within the complexity budget the third added branch
would have broken (CCN 11, `submit-check-1.log` round 1).

Returning `InvalidArgs` is sufficient: the sole caller `listen()` (`ControlServerSocket.cpp:386-388`) turns any non-`None` kind into the typed stderr refusal + `false` via its `fail` lambda, so no caller change is needed. The comparison uses `kPipeNamespace.size()`, not a literal offset, so it stays correct for the case-insensitive prefix match at `:330`. Placement before `m_win32Listening`/`m_path`/the shutdown hook means a refusal leaks no thread, hook or state, and the BUG 15 retry contract documented at `:343-354` (close() before re-listen) is untouched.

Siblings checked: `listenWin32()` is reached only from `listen()`; the POSIX parallel `pathValidationError()` (`ControlServerSocket.cpp:356`) already refuses an empty path the same way. No synchronous `CreateNamedPipeW` probe was added — the finding allowed either, and the async creation-failure path (`:416-433`, BUG 15 comment) is unchanged; only the statically-invalid empty name is now refused synchronously.

## Test matrix

Regression slot `ControlShutdownHookTest::anEmptyPipeNameIsRefusedAtListenTime` (declared in `tests/src/core/ControlShutdownHookTest.cpp`, defined in `ControlShutdownHookTestParts1.h`), plus the exact `\\.\pipe\` case in `tests/control-named-pipe-smoke.py::check_startup_refusal`:

| path | assertion |
|---|---|
| failure (the bug) | every platform: `control::pipePathShapeError("\\\\.\\pipe\\")`, `("\\\\.\\PIPE\\")` and `("")` are non-empty (refused); Windows additionally: `listen("\\\\.\\pipe\\")` returns false, `lastErrorKind()` is `InvalidArgs`, `isListening()` is false, no shutdown hook registered |
| reconfiguration | Windows: after the refusal, the same server `listen()`s a valid `\\\\.\\pipe\\<name>` successfully (exactly one hook), and `close()` drops it to zero |
| normal path | every platform: a one-character name and a longest-legal (256-char) name pass the shape check; covered end-to-end by the existing smoke test (`control-named-pipe-smoke.py` over AF_UNIX on POSIX, real pipe on Windows CI) |
| exhaustion | every platform: a 257-char name is refused by the same function; pure validation — no allocation, thread or handle is taken on the refusal path |
| audio thread | not involved: `listenWin32()` runs on the server's thread at startup only |
| platform builds | Linux (local): the slot executes `control::pipePathShapeError` directly — the same function `listenWin32()` calls on Windows. Windows (CI): the slot additionally drives the real `listen()`, and the smoke test spawns the real binary with `--control-socket \\\\.\\pipe\\` |
| complexity gate | `listenWin32()` must stay CCN ≤ 10: the shape branches live in `pipePathShapeError()` (CCN 3) |

The smoke-test case is Windows-only (`os.name == "nt"` guard): on POSIX the same string is an ordinary relative AF_UNIX path, and `listenWin32()` compiles only under `Q_OS_WIN`. Before the fix the process instead prints `control socket listening on \\.\pipe\` and keeps running, so `wait_for_exit` times out — a deterministic failure with no timing decision. The C++ slot is deterministic on every platform: no sleeps, wall-clock reads or races decide any result.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/4083.r1/logs`. Every line below is copied from those logs; no pipe is reported.

| # | command (cwd) | fragment of the output | EXIT |
|---|---|---|---:|
| 1 | `cmake --build build --target ControlShutdownHookTest -j4` (test written, fix not applied) | `Built target ControlShutdownHookTest` | 0 (`build-1-red.log`) |
| 2 | `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure` | `FAIL! : ControlShutdownHookTest::anEmptyPipeNameIsRefusedAtListenTime() 'guardLine >= 0' returned FALSE. (listenWin32() has no empty pipe-name guard (kPipeNamespace.size() check))`, `Totals: 16 passed, 1 failed, 1 skipped` | 8 (`test-1-red.log`) |
| 2b | `python3 .../qwen/submit_check.py <worktree> 4083` (round-1 inline guard) | `FAIL gates (feature_check.py) - FAIL complexity ... listenWin32@314-386@src/core/ControlServerWin32.cpp (CCN 11)` | 1 (`submit-check-1.log`) |
| 3 | `cmake --build build --target ControlShutdownHookTest zene -j4` (fix applied) | `Built target ControlShutdownHookTest`, `Built target zene` | 0 (`build-2-green.log`) |
| 4 | `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure` | `100% tests passed out of 1` | 0 (`test-2-green.log`) |
| 5 | `QT_QPA_PLATFORM=offscreen python3 tests/control-named-pipe-smoke.py build/zene` (POSIX AF_UNIX half; the new case is `nt`-only) | `ControlNamedPipeSmoke: PASS` | 0 (`smoke-posix-1.log`) |
| 6 | `git diff -- src/core/ControlServerWin32.cpp > logs/fix.patch`, `git apply -R logs/fix.patch` | patch written and reversed | 0 (`DIFF_EXIT=0`, `REVERSE_APPLY_EXIT=0`) |
| 7 | `cmake --build build --target ControlShutdownHookTest -j4` (fix reversed) | `Built target ControlShutdownHookTest` | 0 (`REVERSED_BUILD_EXIT=0`) |
| 8 | `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure` (fix reversed) | `FAIL! : ...anEmptyPipeNameIsRefusedAtListenTime() ...`, `0% tests passed` | 8 (`REVERSED_TEST_EXIT=8`, `test-3-reversed.log`) |
| 9 | `git apply logs/fix.patch` | fix restored | 0 (`RESTORE_APPLY_EXIT=0`) |
| 10 | `cmake --build build --target ControlShutdownHookTest zene -j4` (restored) | `Built target ControlShutdownHookTest`, `Built target zene` | 0 (`RESTORED_BUILD_EXIT=0`, `build-4-restored.log`) |
| 11 | `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure` (restored) | `100% tests passed out of 1` | 0 (`RESTORED_TEST_EXIT=0`, `test-4-restored.log`) |
| 12 | `python3 .../qwen/feature_check.py <worktree>` | 8 rows, every one PASS | 0 (`gates-1.log`) |
| 13 | `cmake --build build --target ControlShutdownHookTest zene -j4` + `ctest -R '^ControlShutdownHookTest$'` (helper refactor of the guard) | `100% tests passed out of 1` | 0 (`build-5-helper-green.log`, `test-5-helper-green.log`) |
| 14 | `python3 .../qwen/feature_check.py <worktree>` (helper refactor) | 8 rows, every one PASS, `complexity no new item in your files` | 0 (`gates-2.log`) |
| 15 | `git diff be86a89e2 -- src/core/ControlServerWin32.cpp > logs/fix-vs-base-full.patch`, `git apply -R`, rebuild, ctest (final product change reversed against the base) | `Totals: 16 passed, 1 failed, 1 skipped`, `0% tests passed` | 8 (`REVERSED_TEST_EXIT=8`, `test-8-reversed-final.log`) |
| 16 | `git apply logs/fix-vs-base-full.patch`, rebuild, ctest (restored) | `100% tests passed out of 1` | 0 (`RESTORED_TEST_EXIT=0`, `test-9-restored-final.log`, `build-9-restored-final.log`) |

Rows 6–11 are the required 4b proof for round 1; rows 15–16 repeat it
against the final helper-shaped product change and the base commit
`be86a89e2`: with the product change reversed the regression fails
(ctest exit 8); restored it passes (exit 0). Row 2 is the same failure
before the fix existed at all. (An intermediate reversal against the
round-1 commit, rows in `test-6-reversed2.log`, passed because that
state still contained the guard; it was discarded and replaced by
rows 15–16.)

## Round 2: the send-back, and what changed

The reviewer mutated `<=` to `<` in the guard and the round-1 Linux
slot still passed (source-token scan), and the manifest named the
Python smoke test while its commands ran the C++ slot. Both are fixed:
the shape rules now live in `include/ControlPipePath.h` +
`src/core/ControlPipePath.cpp` (pure Qt, compiled on every platform),
`listenWin32()` calls `control::pipePathShapeError()`, and the slot
executes that function on every platform (the Windows-only `listen()`
half is additional). Round-2 evidence (logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/4083.r2/logs`):

| # | command (cwd) | fragment of the output | EXIT |
|---|---|---|---:|
| R1 | `cmake --build build --target ControlShutdownHookTest zene -j4` (seam extracted, guard intact) | `Built target ControlShutdownHookTest` | 0, after one fix-up build (`build-1-green.log` EXIT=2: `LMMS_EXPORT` without `lmms_export.h`; `build-2-green.log` EXIT=0) |
| R2 | `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure` | `100% tests passed out of 1` | 0 (`test-1-green.log`) |
| R3 | mutate `<=` to `<` in `src/core/ControlPipePath.cpp:52`, rebuild, same ctest | `FAIL! : ...anEmptyPipeNameIsRefusedAtListenTime() '!control::pipePathShapeError(bareNamespace).isEmpty()' returned FALSE. (the bare namespace (empty pipe name) was accepted)`, `Totals: 16 passed, 1 failed` | 8 (`test-2-mutant.log`) |
| R4 | restore `<=`, rebuild both targets, same ctest | `100% tests passed out of 1` | 0 (`build-4-restored.log`, `test-3-restored.log`) |
| R5 | `git diff --cached -- <product files> > logs/fix.patch`, `git apply -R`, rebuild | full reversal also removes the new header the test includes: `fatal error: ControlPipePath.h: No such file or directory` | 2 (`build-6-reversed.log`) — a compile error, not a test failure; discarded |
| R6 | `git diff --cached -- src/core/ControlServerWin32.cpp src/core/CMakeLists.txt > logs/fix-wiring.patch`, `git apply -R`, rebuild | wiring reversal only: `undefined reference to lmms::control::pipePathShapeError` | 2 (`build-7-reversed-wiring.log`) — likewise a link error, not a behavioural failure; discarded in favour of R3/R4, which reverse the exact behaviour the finding names |
| R7 | `cmake --build build --target ControlShutdownHookTest zene -j4`, same ctest, plus `QT_QPA_PLATFORM=offscreen python3 tests/control-named-pipe-smoke.py build/zene` | `100% tests passed`; `ControlNamedPipeSmoke: PASS` | 0, 0 (`build-8-final.log`, `test-4-final.log`, `smoke-2.log`; `smoke-1.log` EXIT=2 was a wrong-cwd invocation by me, rerun as `smoke-2.log`) |
| R8 | `feature_check.py` | first run: `fork-sources`/`all-sources-reproduce` FAIL (appended entries out of sorted order); after re-seating in `ControlPathRules` order: 8 rows PASS | 1 then 0 (`gates-1.log`, `gates-2.log`) |

The red/green pair for the manifest is R3 (EXIT=8) and R4/R7
(EXIT=0), same test, same commands, differing only in the comparison.

## Collateral damage

- The guard sits inside `#if defined(Q_OS_WIN)` in the Win32 TU; the extracted helper compiles on POSIX but is called only from `listenWin32()`, so POSIX behaviour is unchanged. No saved data, project file, model, undo step, command or render path is touched; no new control command was added.
- The only newly-refused input is the bare namespace itself (and, by construction, nothing else: any path longer than the namespace has a non-empty component). Every legitimate `\\.\pipe\<name>` caller is unaffected, including the test pipes in `ControlShutdownHookTest` and the session SDK.
- `zene` was rebuilt with the final tree (rows 3, 10, R7), so the product target compiles the change, not only the test.

## Not verified here (stated, not hidden)

- The Windows half cannot be compiled or executed on this box: no MSVC, no MinGW, no Qt for Windows. `src/core/ControlServerWin32.cpp` is therefore CI-only evidence, exactly as `docs/CONTROL-NAMED-PIPE.md` records for this transport. The validation logic itself is now executed on Linux through `control::pipePathShapeError` (rows R2–R4); what remains CI-only is the `listenWin32()` wiring (prefix check + refusal) and the end-to-end `listen()`/binary branches.
- No local TSan on this box; not applicable here — the change is a pure size comparison on the calling thread before any thread exists.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Round 2, same test and commands: mutation `<=`→`<` in `src/core/ControlPipePath.cpp` (row R3) gives ctest exit 8 with `the bare namespace (empty pipe name) was accepted`; restored (rows R4, R7) gives exit 0. Round 1 showed the same pair against the base (rows 15–16), and before the fix existed it failed the same way (row 2, exit 8). A whole-patch reversal is a compile/link error for a new-file seam (rows R5–R6), so the behavioural mutation is the honest red.
- **No test was weakened.** No skip, expected-failure or xfail was added anywhere; the Windows-only smoke case is left out on POSIX by an `os.name` guard (the case cannot run there), and row 5/R7 show the full POSIX half of that script passing. `feature_check.py` reports `no-tautology: PASS` (rows 12, 14, R8).
- **The test is deterministic.** Every platform: it calls `control::pipePathShapeError` with fixed strings and asserts synchronously. Windows additionally calls `listen()` and asserts the refusal state synchronously. No sleeps, wall-clock reads or races decide any result.
- **Fix at the cause and complete.** The cause was validation accepting a name `CreateNamedPipeW` can never create. The guard refuses it at the same validation site as the prefix and length refusals, through the same `refuse`/`InvalidArgs` contract the sole caller already turns into the typed startup refusal. The POSIX sibling already refuses its empty case; the async creation-failure path is untouched.
- **No collateral damage.** See above: POSIX behaviour unchanged, `zene` rebuilt, no data/command/undo/realtime surface involved, and the only newly refused string is the bare namespace.
- **ALREADY-FIXED / FALSE-POSITIVE item:** not applicable — the verdict is FIXED; the missing guard was present in the base (row 2) and is executed by the mutated build (row R3).
