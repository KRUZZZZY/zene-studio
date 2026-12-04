FIXED — cluster new-p20-65, "An empty control-socket path silently disables the socket" (branch `bugs/qwen-new-p20-65`).

## Evidence (pre-fix code, file:line)

The finding's line numbers had moved. On this branch the option is parsed in the second command-line
stage, and the defect is three statements in a row:

- `src/core/main.cpp:1315` — `else if( arg == "--control-socket" )`. The stage consumes the value
  (`++i`, `:1322`), refuses a MISSING value with `return usageError( "No control socket path specified" )`
  (`:1326`), and stores whatever argument it got: `controlSocket = QString::fromLocal8Bit( argv[i] )`
  (`:1329`; pre-fix `:1328`).
- `src/core/main.cpp:1348` (pre-fix `:1335`) — `lmms::setAgentInstance( true );` runs unconditionally, so
  an empty value still marked the whole process agent-driven.
- `src/core/main.cpp:1495` (pre-fix `:1481`) — `if( !controlSocket.isEmpty() )` guards `ControlServer`
  creation, so the empty value skipped the server. Nothing was printed: the process carried on, believing
  it was agent-driven, with no socket to drive it.

Reproduced on this branch before touching anything:

- ctest RED run, `logs/test-10-red-final.log`, EXIT 8 — the instance was "STILL RUNNING after 25.0s. It
  accepted the empty path, skipped the control server and carried on in agent mode with no socket: this is
  the defect", the refusal string was absent, and `zene-session-open.marker` existed (a session had
  started).
- Manual pre-fix run `timeout 8 build/zene --config <cfg> --control-socket ""` → EXIT 124 (killed while
  still running), its stderr has no line about the control socket at all
  (`logs/evidence-1-prefix-stderr.log`, 987 bytes, no "control socket" and no refusal text).

The contract the code broke is the sibling's: an option given without a path has always been refused
(`src/core/main.cpp:1326`). An empty argument is that same missing path, not "no socket requested".

## Fix

`src/core/main.cpp:1329-1343` — 14 added lines inside the option's own branch, after the value is read and
before agent mode is set:

```cpp
			controlSocket = QString::fromLocal8Bit( argv[i] );
			...
			if( controlSocket.isEmpty() )
			{
				fprintf( stderr, "\nNo control socket path specified.\n\nTry \"%s --help\" for "
					"more information.\n\n", argv[0] );
				return EXIT_FAILURE;
			}
```

- The message is the missing-argument refusal's own wording, so an empty value and a missing one answer
  the same sentence with the same exit code (1, `EXIT_FAILURE`).
- It is printed DIRECTLY, not through `usageError()`, because `usageError()` writes with
  `qCritical()` and this Qt build routes that away from stderr: measured here, the sibling
  (`--control-socket` with no argument) exits 1 with an EMPTY stderr (`logs/test-10-red-final.log`,
  "missing value: stderr does not carry ... it says: ''"). A refusal the caller cannot see is the same
  defect in a smaller size, and this file already prints its `--report` refusals and its listen failure
  the same direct way. The pre-existing silence of `usageError()` is listed under Other findings, not
  changed here.
- The check sits in the option's own branch, so it covers every occurrence of the option, whatever its
  position on the command line, and it runs before `setAgentInstance(true)`, the crash-reporter session
  and any server creation.

Siblings and callers checked: no product code builds a `--control-socket` argument for a child process
(`multi_grep` for `control-socket` under `src/` finds only `main.cpp`: the help text, comments, this
parse and the listen call), so no child can be refused by the new check; the missing-argument refusal
(`:1326`), `ControlServer::listen` and its failure message (`:1500-1506`) are untouched.

## Regression test

`tests/control-socket-empty-path.py`, registered as `ControlSocketEmptyPath` in `tests/CMakeLists.txt`
(same `PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE` guard as `ControlSocketPathSafety`,
`ControlOversizedRequestLine` and `ControlAbsentSocket`), shares the suite's
`control_socket_harness.Instance` launcher recipe and adds no skip. Four cases:

| Case | Asserts |
| --- | --- |
| `--control-socket ''` | exit 1; the refusal string on stderr; no "control socket listening on"; no crash-reporter session marker; no socket file anywhere under the instance's own directory |
| `--control-socket` with no argument (sibling) | exit 1, nothing started (its message is not asserted: `usageError`'s `qCritical` is swallowed on this toolchain, see above) |
| a real path (method control) | the same binary still binds, prints the listening line, writes its session marker — so case 1's silence is the empty path's doing, not a broken launcher |
| the option repeated: a real path, then `''` | refused exactly like case 1 |

### Test matrix

| Path | Covered by | Status |
| --- | --- | --- |
| normal (a non-empty path) | the test's method-control case; `ControlSocketPathSafety`, `ControlOversizedRequestLine`, `ControlAbsentSocket` | pass (`test-12-family-final.log`) |
| failure (empty path) | case 1 | RED → GREEN |
| sibling (option with no argument) | case 2 | pass in both states |
| reconfiguration (the option given twice) | case 4 | RED → GREEN |
| exhaustion | n/a — the option carries one value and no pool, queue or limit is involved |
| audio-thread constraints | n/a — argument parsing in `main()`, before `QCoreApplication` usage and before the engine exists; no per-period code, no allocation or lock added anywhere |
| supported platforms | plain `fprintf` + `QString::fromLocal8Bit`, no Qt-6-only API; the test is registered where its siblings are (python3 + UNIX, it spawns the binary and uses AF_UNIX), so it does not run on Windows here and nothing is claimed for that platform |

Determinism: no clock reading, sleep or thread decides an assertion. The one bound (25 s) converts a
process that should have exited immediately into a FAIL; the pre-fix binary runs until killed, so the
bound is a failure bound, not a timing assertion. The marker, listening-line and socket-file checks are
file probes on the instance's own temp world.

## Commands and EXIT codes

| # | Command (cwd) | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene -j4` (worktree, registers the new ctest) | 0 | `build-1.log` |
| 2 | `ctest -R ControlSocketEmptyPath --output-on-failure` (build/tests) — RED on the unfixed binary | 8 | `test-2-red.log` |
| 3 | `cmake --build build --target zene -j4` (worktree, with the fix) | 0 | `build-2.log` |
| 4 | `ctest -R ControlSocketEmptyPath --output-on-failure` (build/tests) — GREEN | 0 | `test-3-green.log` |
| 5 | `ctest -R 'ControlSocket\|ControlAbsentSocket\|ControlOversizedRequestLine'` (build/tests) | 8 — 4 of 5 pass; `ControlSocketIntegration` fails on `plugin.list is not broken down by format: {'ladspa': 10}` (pre-existing, row 9) | `test-4-family.log` |
| 6 | `git diff -- src/core/main.cpp > …/logs/fix.patch` (worktree) | 0 | `fix.patch` |
| 7 | `git apply -R …/logs/fix.patch` (worktree) | 0 | — |
| 8 | `cmake --build build --target zene -j4` (worktree, product change reverted) | 0 | `build-3-reverted.log` |
| 9 | `ctest -R 'ControlSocketEmptyPath\|ControlSocketIntegration'` (build/tests) — test FAILS with the fix reverted, and `ControlSocketIntegration` fails identically (so its red is not this change) | 8 | `test-5-reverted.log` |
| 10 | `git apply …/logs/fix.patch` (worktree) | 0 | — |
| 11 | `cmake --build build --target zene -j4` (worktree) | 0 | `build-4-restored.log` |
| 12 | `ctest -R ControlSocketEmptyPath` (build/tests) — GREEN again | 0 | `test-6-restored-green.log` |
| 13 | `build/zene --config <cfg> --control-socket ""` (scratch dir) — fixed behaviour by hand: the refusal on stderr, exit 1, no marker | 1 | `test-7-manual.log` |
| 14 | `python3 …/feature_check.py <worktree>` (worktree) — the gates | 0 | `gates-1.log` |

The final test file (four cases) was then re-proved with the same reverse cycle, after the case 4
addition:

| # | Command (cwd) | EXIT | Log |
| --- | --- | --- | --- |
| 15 | `git diff -- src/core/main.cpp > …/logs/fix.patch` then `git apply -R …/logs/fix.patch` (worktree) | 0, 0 | `fix.patch` |
| 16 | `cmake --build build --target zene -j4` (worktree, reverted) | 0 | `build-5-reverted-final.log` |
| 17 | `ctest -R ControlSocketEmptyPath` (build/tests) — RED, both empty-path cases fail at their bound | 8 | `test-10-red-final.log` |
| 18 | `git apply …/logs/fix.patch` (worktree) | 0 | — |
| 19 | `cmake --build build --target zene -j4` (worktree) | 0 | `build-6-restored-final.log` |
| 20 | `ctest -R ControlSocketEmptyPath` (build/tests) — GREEN, 4 cases | 0 | `test-11-green-final.log` |
| 21 | `ctest -R 'ControlSocket\|ControlAbsentSocket\|ControlOversizedRequestLine'` (build/tests) | see Self-check | `test-12-family-final.log` |

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → EXIT 0
(`gates-1.log`):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Registration in the same commit: `tests/control-socket-empty-path.py` and this report in
`tests/fork-sources.txt`; `src/core/main.cpp` (upstream-inherited) in `tests/upstream-modifications.txt`
with the reason; the ctest in `tests/CMakeLists.txt`. No control command was added, so
`commands_snapshot.json` and the `ControlCommandsSnapshot` canary are untouched.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `logs/test-10-red-final.log`, EXIT 8, the message is "the instance was STILL RUNNING after 25.0s ...
   this is the defect" plus "the session marker ... exists". Restored: `logs/test-11-green-final.log`,
   EXIT 0 (4 cases, 0.53 s). The same cycle held for the three-case version before case 4 was added
   (`test-5-reverted.log` EXIT 8, `test-6-restored-green.log` EXIT 0). The product patch was reversed and
   reapplied with `git apply`, each step's EXIT recorded above.
2. **Deterministic.** No sleep, clock read, thread or engine period decides an assertion. The 25 s bound
   only turns "still running" into a FAIL; every other check is a file probe (marker, socket file, exit
   code, stderr text) on the instance's own temp world.
3. **Fix at the cause; callers and siblings checked.** The check is in the option's own parse branch, so
   it covers every occurrence and every position, and runs before `setAgentInstance(true)` and the
   session. The sibling (no argument) still refuses through `usageError` (`:1326`) and case 2 pins that it
   still exits 1 with nothing started; the listen failure path is unchanged (`:1500-1506`). No product
   code builds a `--control-socket` command line for a child (`multi_grep` under `src/` finds only
   `main.cpp`), so the new check cannot reach a child process. The fixed behaviour by hand: exit 1, the
   refusal on stderr, no marker (`test-7-manual.log`).
4. **No collateral damage.** The check only fires when the option is present with an empty value, a
   combination that previously did nothing useful. Projects, saved data, the save format, the undo stack
   and the audio thread are untouched: the change is three statements in `main()`'s argument parsing,
   before the engine exists. No limit or threshold was added, so no other caller can be hit. The family
   run is 4 of 5 with the final test (`test-12-family-final.log`); the one red,
   `ControlSocketIntegration`, fails identically with the fix reverted (`test-5-reverted.log`) on
   `plugin.list is not broken down by format: {'ladspa': 10}` and is listed under Other findings.
5. **ALREADY-FIXED / FALSE-POSITIVE do not apply.** The verdict is FIXED: the pre-fix binary accepts the
   empty path and runs on (RED runs above), and the committed code refuses it at `src/core/main.cpp:1338`.
6. **Portability.** `fprintf` and `QString::fromLocal8Bit` only; no Qt-6-only API, no `windows.h`
   identifier, no POSIX-only path test. The ctest is registered under the guard its siblings use, so it
   is absent (not false-green) on Windows.

Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
new-p20-65` → EXIT 0 (`submit-check-1.log`): commits on the branch PASS, working tree clean PASS, report
PASS, tests added or changed PASS, gates PASS — `RESULT: PASS - submit`.

## Other findings

- `usageError()`'s `qCritical` output is invisible on this toolchain: `zene --bogus-option` and
  `zene --control-socket` (no argument) both exit 1 with an empty stderr. Pre-existing and product-wide
  (already recorded in `docs/qwen-fixes-2026-10/cluster-new-p10-207-port.md`); not changed here, and the
  new refusal prints directly so the fixed path is visible.
- `ControlSocketIntegration` fails on this build tree: `FAIL: plugin.list is not broken down by format:
  {'ladspa': 10}`. It fails the same way with the product change reverted (`test-5-reverted.log`), so it
  is an environment/plugin-scan issue, not this change; not edited.
- The first parsing stage does not consume the option's value, so a value that spells an action keyword is
  also read as that action: `zene --control-socket master` exits 1 with no message here (measured,
  `test-8-sibling-master.log`). Pre-existing; an empty path does not reach that collision.
- The early-returning actions (`dump`, `compress`, `upgrade`, `makebundle`) return from the second stage
  before the `--control-socket` branch, so they ignore the option for ANY value. Pre-existing and out of
  this finding's scope; the empty path is not what makes them ignore it.
