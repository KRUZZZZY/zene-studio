FIXED

# cluster testfix-ControlRenderSurround

## The finding

`base-green: test ControlRenderSurround fails on the fix base 050/m0-train-57 (listed in
baseline-failures.txt): fails (4 s) over the control socket; see the train bar log`.

The branch was exactly the base when I started: `git rev-parse HEAD` = `005dcb217181ec3...`,
`git log -1 050/m0-train-57` = `005dcb2171`, `git diff --stat 050/m0-train-57..HEAD` printed
nothing. So the failure is at the base, not a regression from my work.

## Verdict: REAL, and now fixed at the cause

Reproduced twice before touching the product, on the untouched base binary:

- `ctest -R ControlRenderSurround --output-on-failure` → **EXIT=8** (`logs/test-6.log`), the same
  two items twice, both with an EMPTY captured stream:

```
=== FAIL ===
  surround export through render.render and the CLI FAILED (2)
      the CLI's refusal of ['render', '/tmp/.../surround.mmp', '-o', '/tmp/.../cli-bad.wav', '--channels', '9.1'] does not say '--channels takes':
      the CLI's refusal of ['exportstems', '/tmp/.../surround.mmp', '-o', '/tmp/.../stems', '--channels', 'surround'] does not say '--channels surround is for':
```

- By hand, same binary: `zene --config cfg.xml render -o x.wav --channels 9.1` → `EXIT=1`,
  stderr **0 bytes**, stdout 0 bytes. The same command with `QT_FORCE_STDERR_LOGGING=1` →
  `EXIT=1` and the refusal on stderr (87 bytes). Exit code right, reason gone.

### Cause (file:line)

`src/core/main.cpp:342-347` at the base:

```cpp
int usageError(const QString& message)
{
	qCritical().noquote() << QString("\n%1.\n\nTry \"%2 --help\" for more information.\n\n")
				   .arg( message ).arg( qApp->arguments()[0] );
	return EXIT_FAILURE;
}
```

Every CLI argument refusal (`--channels`, `--tail-bars`, `--bit-depth`, `--output`, an unknown
option, …) goes through it, and the message therefore lives or dies with Qt's message routing.
This toolchain is Qt 6.12: a non-fatal Qt log line goes to the system journal when stderr is not a
console, and the child process a caller starts (`capture_output`, a log file, CI) has a pipe. The
product already states the contract and the hazard in the same file,
`src/core/main.cpp:728-733`:

> The message goes to stderr DIRECTLY, not through usageError()'s Qt message handler: where the
> toolchain's Qt writes its log to the system journal rather than to stderr (stderr is not a
> console there), the qCritical is swallowed and the operator is left with a non-zero exit and
> no word about the option that caused it.

The third case of the same check (`Render refused`, `src/core/main.cpp:1535`) prints with
`fprintf( stderr, ... )` and never failed: the two failures are exactly the two `usageError()`
cases. `docs/qwen-fixes-2026-10/cluster-new-p10-207-port.md:310-316` and
`docs/qwen-fixes-2026-10/cluster-3953.md:316-322` each hit the same failure and recorded it as a
pre-existing, product-wide condition (`zene --bogus-option` printed nothing and exited 1) that
they left alone as out of scope for their own bugs. This cluster is that bug, so it is fixed here.

### Fix

`src/core/main.cpp:342-354` - `usageError()` writes the refusal to stderr itself, with the same
sentence and the same "Try ... --help" line, exactly as the `--report` refusals and the
`Render refused` site already do. No other behaviour changes: same exit code, same text (Qt's
handler used to append one extra newline; the direct write keeps the `\n\n` the message already
carries), no new option, no control command.

Siblings checked: `qCritical` no longer appears anywhere in `src/core/main.cpp` (only in the two
comments); the file's other refusals (`--report` at `:728-742`, `Render refused` at `:1524` and
`:1535`, the capture-channel refusal) already print with `fprintf( stderr, ... )`, so they agree
with the new `usageError()`. All twelve `usageError()` call sites are CLI argument validation in
`main()` (`:357, 824, 959, 971, 978, 993, 1000, 1020, 1215, 1380`), none on the audio
thread, none inside the control registry. No `ControlCommands*` file, no command id, no
reversibility table, no undo path, no save format is touched - the command snapshot cannot move.

### The regression test, and why it needed a seam

The driver `tests/control-render-surround.py` already asserted the contract ("a non-zero exit, the
reason on stderr, no output file"), but its result depended on the host: with the UNFIXED binary,
`ctest -R ControlRenderSurround` passed five times early in this session (`logs/test-1.log`,
`logs/test-2.log`, `logs/test-3.log`, `logs/test-4.log`, `logs/test-9-reverted.log`) and failed
four times later (`logs/test-5-direct.log`, `logs/test-6.log`, `logs/test-7-red.log`,
`logs/test-11-reverted-1.log`). Measured cause of the flip: the same unfixed binary printed the
refusal (87 bytes on stderr) when started from one parent and nothing when started from another;
`QT_LOGGING_TO_CONSOLE=0` did NOT pin it, while `QT_LOGGING_RULES=default.critical=false` silenced
the Qt route in both parents (Qt applies the rules before either output route).

`tests/control-render-surround.py:119-146` - `check_cli()` now starts the three CLI children with
`QT_LOGGING_RULES="default.critical=false;default.warning=false"`, so the check is about the CLI's
own sentence and not about Qt's routing. No wall-clock, no sleep, no race: one environment value
and one exit code. The driver is the regression test the finding names; it is registered as
`ControlRenderSurround` in `tests/CMakeLists.txt:8998-9005` and already listed in
`tests/fork-sources.txt:2645`.

### RED / GREEN, with the exact commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-ControlRenderSurround.r1/logs`.
`ctest` always ran from `<worktree>/build/tests`.

| Step | Command | EXIT |
|---|---|---|
| Patch of the product change | `git diff -- src/core/main.cpp > .../logs/fix.patch` | 0 (`DIFF_EXIT=0`) |
| Revert it | `git apply -R .../logs/fix.patch` | 0 (`REVERT_EXIT=0`) |
| Rebuild (no fix) | `cmake --build build --target zene -j4` → `build-3-reverted.log` | 0 (`BUILD_EXIT=0`) |
| **RED** | `ctest -R ControlRenderSurround --output-on-failure` → `test-12-pinned-red.log` | **8** (`TEST_EXIT=8`), the two `--channels` items |
| Restore the fix | `git apply .../logs/fix.patch` | 0 (`APPLY_EXIT=0`) |
| Rebuild | `cmake --build build --target zene -j4` → `build-4-restored.log` | 0 (`BUILD_EXIT=0`) |
| **GREEN** | `ctest -R ControlRenderSurround --output-on-failure` → `test-13-pinned-green.log` | **0** (`TEST_EXIT=0`), 1/1 |
| Repeat RED (other parent) | `git apply -R .../logs/fix.patch`; build `build-5-reverted-again.log`; `ctest -R ControlRenderSurround` twice → `test-15-reverted-bash-{a,b}.log` | 0, 0, **8, 8** |
| Repeat GREEN | `git apply .../logs/fix.patch`; build `build-6-final.log`; `ctest -R ControlRenderSurround` twice → `test-14-fixed-bash-{a,b}.log` | 0, 0, **0, 0** |
| Family | `cmake --build build --target ControlRenderJobTest ControlRenderOutputPathTest -j4` (`build-7-family.log`), then `ctest -R ControlRender --output-on-failure` → `test-17-family.log` | 0, **0** (7/7) |
| CLI siblings | `ctest -R 'MmpzV2CliRefusal\|ControlStemExportVerb' --output-on-failure` → `test-18-cli-siblings.log` | **0** (2/2) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → `feature-check-1.log` | **0** (`RESULT: PASS`) |

Honest note on the first attempt: the first revert/rebuild/test cycle (`git apply -R` → 0,
`build-3-reverted.log` → 0, `test-9-reverted.log`) came back **EXIT=0**, i.e. the test passed
without the fix. That is the ambient dependence described above, not a working fix: the same
binary failed four other times. That is exactly why the test now pins the Qt route, and the cycle
repeated afterwards (`test-12` RED 8 / `test-13` GREEN 0) is the one the manifest cites.

## Test matrix

| Path | Covered by |
|---|---|
| normal path (stereo render, 5.1 render, schema) | `ControlRenderSurround`'s existing socket checks, unchanged, pass (`test-17-family.log`) |
| failure path (CLI refusal must name the reason, non-zero exit, no file) | `check_cli()`'s three cases, with the Qt log route off: RED 8 / GREEN 0 |
| exhaustion / reconfiguration | not applicable: no limit, no state, no reconfiguration in this change |
| audio-thread constraints | not applicable: `usageError()` is CLI argument validation in `main()`, before the engine starts; nothing added on a render or process path |
| supported platforms | `fprintf( stderr, ... )` and `QString::toUtf8()` - Qt 5.15 / MSVC / macOS safe, no Qt-6-only API, no `windows.h` name; `QT_LOGGING_RULES` is Qt 5.2+ |

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  RED: `git apply -R fix.patch` (0), `cmake --build build --target zene -j4` (0),
  `ctest -R ControlRenderSurround` → **EXIT=8** (`test-12-pinned-red.log`), twice more from the
  other parent → 8, 8 (`test-15-reverted-bash-a/b.log`). GREEN: `git apply fix.patch` (0), rebuild
  (0), `ctest -R ControlRenderSurround` → **EXIT=0** (`test-13-pinned-green.log`), twice more → 0,
  0 (`test-14-fixed-bash-a/b.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam).** The seam is
  the child's environment: `QT_LOGGING_RULES="default.critical=false;default.warning=false"`
  (`tests/control-render-surround.py:128-129`), which Qt applies before either output route, so the
  qCritical route is off on every parent. Everything else the check reads is a process exit code,
  the captured stderr and the presence of the output file. Measured: the unfixed binary printed the
  message from one parent and nothing from another while `QT_LOGGING_TO_CONSOLE=0` changed nothing;
  with the rules, the three runs of the unfixed binary all failed (test-12, test-15a, test-15b)
  and the three of the fixed binary all passed (test-13, test-14a, test-14b).
- **The fix is at the cause and complete: every caller and sibling was checked.** The cause is the
  one function `usageError()` (`src/core/main.cpp:342`); all twelve of its call sites are CLI
  argument validation; `qCritical` is now absent from `src/core/main.cpp`; the other refusals in
  the file already print with `fprintf( stderr, ... )` (`:728-742`, `:1524`, `:1535`), so the
  refusal channel is now consistent for the whole CLI. No control command is added and no
  `ControlCommands*`/reversibility file changes, so there is no sibling command set to reconcile.
- **No collateral damage.** The sentence, the "Try ... --help" line and the exit code are the same;
  only the channel changed (Qt's handler used to add one trailing newline). No project format,
  saved data, limit, threshold or caller contract changes, so every caller that printed a usage
  error before prints the same one, now also when stderr is a pipe. Old projects load and render as
  before: `ControlRender` family 7/7 and the CLI sibling tests 2/2 pass on the fixed binary.
- **Verdict evidence.** REAL, not ALREADY-FIXED and not FALSE-POSITIVE: the base `usageError()`
  (`src/core/main.cpp:342-347`) sends the refusal through `qCritical`, the file's own contract note
  (`src/core/main.cpp:728-733`) says that loses the message where stderr is not a console, and the
  test's empty capture (`test-6.log`, `test-12-pinned-red.log`) is that loss. No earlier commit on
  this branch fixed it (HEAD was the base).

- **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
  <worktree> testfix-ControlRenderSurround` -> `RESULT: PASS - submit`, **EXIT=0**
  (`logs/submit-check-2.log`): every mechanical item PASS, the five ASK items above answered here.
  The gates run inside it as well as on their own (`logs/feature-check-1.log`, **EXIT=0**).

## Other findings (not fixed here)

- The ambient dependence itself is a product-wide hazard: with Qt 6.12 and no console on stderr,
  any remaining `qWarning`/`qCritical` an operator needs lands in the journal. `usageError()` was
  the last CLI refusal on that route; `ProjectRenderer.cpp:172` still uses `qWarning` for the
  in-process renderer (the CLI path prints the same sentence with `fprintf` at
  `src/core/main.cpp:1535`).
- `repro-1.log` and `test-1.log` in the log folder predate this session; I did not produce them.
