ALREADY-FIXED

# cluster test-ControlRenderSurround

The finding JSON carried an empty title, so the subject is the test named by the cluster:
`ControlRenderSurround` (`tests/control-render-surround.py`). It failed at the base because
`usageError()` sent every CLI refusal through `qCritical`, which Qt 6.12 routes to the system
journal when stderr is not a console; the `--channels 9.1` and `exportstems --channels surround`
refusals then exited 1 with an empty captured stream. That bug was fixed on this branch by
cluster `testfix-ControlRenderSurround` (commit `6fee9dc6c3`, merged into the train this branch
is on), so this run is a re-verification, not a new fix.

## Evidence

- Fix present on this branch: `src/core/main.cpp:343-354` - `usageError()` writes the refusal
  to stderr itself with `fprintf( stderr, "\n%s.\n\nTry \"%s --help\" for more information.\n\n", ... )`
  instead of `qCritical().noquote()`. Registered at `tests/upstream-modifications.txt:6425`.
- Prior verdict and root-cause record: `docs/qwen-fixes-2026-10/cluster-testfix-ControlRenderSurround.md:1`
  (FIXED), cause at `src/core/main.cpp:342-347` pre-fix, contract note at `src/core/main.cpp:728-733`.
- Deterministic regression test present: `tests/control-render-surround.py:118-147` (`check_cli()`
  pins `QT_LOGGING_RULES="default.critical=false;default.warning=false"` so the check depends on
  the CLI's own sentence, not on Qt's message routing).

## Verification this session (re-verification of the already-fixed bug)

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/test-ControlRenderSurround.r1/logs`;
`ctest` always ran from `<worktree>/build/tests`.

| Step | Command | EXIT |
|---|---|---|
| Build zene (as-is, fix present) | `cmake --build build --target zene -j4` -> `build-1.log` | 0 |
| Test as-is | `ctest -R ControlRenderSurround --output-on-failure` -> `test-1.log` | 0 (1/1 passed) |
| Patch of product change | `git diff 6fee9dc6c3^..6fee9dc6c3 -- src/core/main.cpp > logs/fix.patch` | 0 |
| Revert product fix | `git apply -R logs/fix.patch` | 0 |
| Rebuild without fix | `cmake --build build --target zene -j4` -> `build-2-reverted.log` | 0 |
| **RED** (without fix) | `ctest -R ControlRenderSurround --output-on-failure` -> `test-2-red.log` | **8** (the two `--channels` items, empty captured stream) |
| Restore fix | `git apply logs/fix.patch` | 0 |
| Rebuild | `cmake --build build --target zene -j4` -> `build-3-restored.log` | 0 |
| **GREEN** (with fix) | `ctest -R ControlRenderSurround --output-on-failure` -> `test-3-green.log` | **0** (1/1 passed) |
| Family (first run) | `ctest -R ControlRender --output-on-failure` -> `test-4-family.log` | 8 - two tests Not Run: `ControlRenderJobTest`/`ControlRenderOutputPathTest` executables not built; all 5 built tests passed including ControlRenderSurround |
| Build family binaries | `cmake --build build --target ControlRenderJobTest ControlRenderOutputPathTest -j4` -> `build-4-family.log` | 0 |
| Family (second run) | `ctest -R ControlRender --output-on-failure` -> `test-5-family2.log` | 0 (7/7 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> `feature-check-1.log` | 0 (`RESULT: PASS`) |

No product files were changed in this run; the revert/re-apply cycle above only proved the
existing test still catches the bug. No control command, save format, limit or audio-thread
path is touched.

## Test matrix

| Path | Covered by |
|---|---|
| normal path (stereo render, 5.1 surround render, schema) | `ControlRenderSurround` socket checks, pass (`test-3-green.log`) |
| failure path (CLI refusal names the reason, non-zero exit, no file) | `check_cli()` three cases with Qt route pinned off: RED 8 / GREEN 0 (`test-2-red.log`, `test-3-green.log`) |
| exhaustion / reconfiguration | not applicable: no limit, no state, no reconfiguration |
| audio-thread constraints | not applicable: `usageError()` is CLI argument validation in `main()`, before the engine starts |
| supported platforms | `fprintf( stderr, ... )` + `QString::toUtf8()`: Qt 5.15 / MSVC / macOS safe; `QT_LOGGING_RULES` is Qt 5.2+ |

## Self-check

- **Verdict evidence.** ALREADY-FIXED: the `fprintf` refusal is at `src/core/main.cpp:343-354`
  on this branch (commit `6fee9dc6c3`, ancestor of HEAD `9e83f6734b`), and the empty-stream
  failure returns when that change is reverted (EXIT=8, `test-2-red.log`) and disappears with
  it restored (EXIT=0, `test-3-green.log`).
- **The regression test FAILS without the product change and PASSES with it.** RED: `git apply -R
  logs/fix.patch` (0), rebuild (0), `ctest -R ControlRenderSurround` -> EXIT=8 (`test-2-red.log`,
  "does not say '--channels takes'", empty captured stream). GREEN: `git apply logs/fix.patch`
  (0), rebuild (0), `ctest -R ControlRenderSurround` -> EXIT=0 (`test-3-green.log`).
- **Deterministic, no wall-clock/sleeps/races.** The seam is the child's environment:
  `QT_LOGGING_RULES="default.critical=false;default.warning=false"` (`tests/control-render-surround.py:129`),
  applied before either Qt output route, so the qCritical route is off on every parent.
- **Fix at the cause, siblings checked.** The prior fix changed the one emitting function
  `usageError()`; all its call sites are CLI argument validation, and the file's other refusals
  already print with `fprintf( stderr, ... )`. No control command added; the command snapshot
  cannot move. This run changed no product files.
- **No collateral damage.** Sentence, "Try ... --help" line and exit code unchanged; ControlRender
  family 7/7 passes on the fixed binary (`test-5-family2.log`, EXIT=0).
- **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
  <worktree> test-ControlRenderSurround` - result recorded below after the run;
  `feature_check.py` alone -> EXIT=0, `RESULT: PASS` (`feature-check-1.log`).

## Other findings

- The ambient hazard noted in the prior report stands: any remaining `qWarning`/`qCritical` an
  operator needs can land in the journal where stderr is not a console. `usageError()` was the
  last CLI refusal on that route in `src/core/main.cpp`; not changed here (out of scope).
