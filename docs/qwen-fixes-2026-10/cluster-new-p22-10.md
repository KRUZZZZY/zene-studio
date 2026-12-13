ALREADY-FIXED

# cluster new-p22-10: a NaN `editor_scale` is accepted by `readScale` because a range test alone lets it through

**Decision: ALREADY-FIXED on `bugs/qwen-new-p22-10`.** The finding is real in principle, but the guard it asks for
is already in this branch, with a regression test that I proved load-bearing by reverting it locally (RED below).
No product code is changed by this report.

## The code the finding points at

The historical line 167 is now line 170; the function `readScale` starts at line 165.

- `src/core/ControlCommandsDeviceParams.cpp:165-179` — `readScale`:
  - `:167` `if (!args.contains(QStringLiteral("editor_scale"))) { return true; }`
  - `:170` `if (!std::isfinite(scale) || scale < DeviceOptions::MinEditorScale || scale > DeviceOptions::MaxEditorScale)`
  - `:171-174` the refusal is `ControlErrorKind::InvalidArgs`, `"'editor_scale' is a zoom between 0.5 and 3"`.
  - `:176` `options->editorScale = static_cast<float>(scale);` — reached only for a finite value in [0.5, 3].
  - `:37` `#include <cmath>` (for `std::isfinite`).
- The guard was added by commit `7739b54219` ("cluster new-p22-8: refuse non-finite randomise/blend amount and
  editor_scale"), which is an ancestor of this branch's HEAD:
  `git merge-base --is-ancestor 7739b54219 HEAD` → EXIT=0, and it reached the branch through merge `d90354cc5b`.

## Why the test proves the fix, not just the current code

Existing regression test `DeviceToolsChainTest::aNonFiniteNumberIsRefusedNotWritten`
(`tests/src/core/DeviceToolsChainTest.cpp:438-478`), NaN `editor_scale` case at `:447-451`: it asserts
`plugin.options` with a NaN zoom is refused with `InvalidArgs` and that the stored zoom is unchanged.

I reverted only the `std::isfinite` clause (the pre-fix line), rebuilt and ran the test: it FAILED on exactly that
assertion, at `DeviceToolsChainTest.cpp:450`, `Actual 0` / `Expected 3` (ok instead of `InvalidArgs`) — ctest EXIT=8.
Restoring the file (byte-identical: `git hash-object` = `git rev-parse HEAD:…` = `894bbb33d360d5e9ca75424c10f0ef700bcf5b88`)
and rebuilding gives EXIT=0. So the guard is what makes the test pass.

Note on reachability: a JSON text line cannot carry a NaN literal (`QJsonDocument::fromJson`,
`src/core/ControlServer.cpp:537`), so the value reaches `readScale` through in-process `ControlRegistry::invoke`
(scripts, other commands), as cluster-new-p22-8 already established. I did not re-test a `1e400` wire line; that is
unverified and not needed for this verdict.

## Callers and siblings checked

`readScale` is in this file's anonymous namespace and is called only from `deviceOptions` (`:183`), the
`plugin.options` handler. Both write paths for `DeviceOptions::editorScale` reject NaN:

- `src/core/ControlCommandsDeviceParams.cpp:176` — the command path (guarded at `:170`).
- `src/core/DeviceOptions.cpp:113` — the saved-project path:
  `editorScale = ok && std::isfinite(scale) ? std::clamp(scale, MinEditorScale, MaxEditorScale) : 1.f;`
  A project file with a NaN zoom therefore reads as 1.0, as before.

Readers stay consistent (they only read a value that can no longer be non-finite):
`plugins/Vst3Effect/Vst3Effect.cpp:147`, `plugins/ClapEffect/ClapEffect.cpp:121`,
`plugins/ClapEffect/ClapHostGui.cpp:151` (its own `std::isfinite` guard), `plugins/Vst3Effect/Vst3EditorSession.cpp:339`
(NaN `> 0.0` is false → 1.0). `ControlCommandsNoteShape.cpp:316` has a different `readScale` for `filter.scale`
(a string `"in"`/`"out"`); no numeric range, not affected.

## Commands and exit codes

`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-10`,
`LOG` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-10.r1/logs`.

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cd WT && cmake --build build --target DeviceToolsChainTest -j4 > LOG/build-1.log 2>&1; echo EXIT=$?` | 0 | build-1.log: `Built target DeviceToolsChainTest` |
| 2 | `cd WT/build/tests && ctest -R DeviceToolsChainTest --output-on-failure > LOG/test-1-baseline.log 2>&1; echo EXIT=$?` | 0 | 1/1 passed, baseline with the fix |
| 3 | guard clause removed from `src/core/ControlCommandsDeviceParams.cpp:169-170` (original saved to `$TMPDIR/new-p22-10-scratch/`), then `cmake --build build --target DeviceToolsChainTest -j4` | 0 | build-2-reverted.log |
| 4 | `cd WT/build/tests && ctest -R DeviceToolsChainTest --output-on-failure` | **8** | test-2-reverted-RED.log: `FAIL! …aNonFiniteNumberIsRefusedNotWritten`, `Actual 0`, `Expected 3`, `Loc: [../../tests/src/core/DeviceToolsChainTest.cpp(450)]` |
| 5 | `cp` the saved original back; `git hash-object src/core/ControlCommandsDeviceParams.cpp` vs `git rev-parse HEAD:src/core/ControlCommandsDeviceParams.cpp` | 0 / equal | `894bbb33d360d5e9ca75424c10f0ef700bcf5b88` on both; `git status --porcelain` empty |
| 6 | `cd WT && cmake --build build --target DeviceToolsChainTest zene -j4` | 0 | build-3-restored.log: `Built target zene` |
| 7 | `cd WT/build/tests && ctest -R DeviceToolsChainTest --output-on-failure` | 0 | test-3-restored-GREEN.log: 1/1 passed |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT` | 0 | feature-check-1.log: 8 PASS, `RESULT: PASS` |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py WT new-p22-10` (before the report existed) | 1 | submit-check-1.log: 4 FAILs, all "no commit / no report yet" plus the ALREADY-FIXED claim rule |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Row 4: the existing test with only the `std::isfinite` clause removed returns ctest EXIT=8, failing at
  `tests/src/core/DeviceToolsChainTest.cpp:450` with `errorKind` 0 instead of 3. Row 7: restored, EXIT=0.
  The revert was local and uncommitted; the file was restored byte-identically (row 5).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The test injects the values itself:
  `std::numeric_limits<double>::quiet_NaN()` / `infinity()` into a `QJsonObject`, then calls the registry
  synchronously via `run(...)`; there are no timers, sleeps, threads or timing assertions. The only external state is
  the built `amplifier` module; it is present in this build and the observed runs show the case executing, not
  skipping (`PASS` of its sibling cases and `Totals: 12 passed, 1 failed, 0 skipped` in the RED run). The test file's
  pre-existing `QSKIP` guard at `:441` (no amplifier module) is not one I added.
- **The fix is at the cause and complete.** `readScale` rejects non-finite before the bounds test, which is the
  cause. Its only caller is `deviceOptions` (`:183`). The saved-data writer `DeviceOptions.cpp:113` already refuses
  non-finite. Readers listed above can no longer observe a non-finite zoom. No header or command was changed by this
  report.
- **No collateral damage.** Finite zooms behave exactly as before: below 0.5 and above 3 are still `InvalidArgs`
  (the existing `:424-426` case with 9.0 still passes in every run above); 0.5 and 3 stay accepted because
  `std::isfinite` is true for them and both comparisons at `:170` are false for them (read from the code, not a
  separate run). A project file with a NaN or out-of-range zoom loads as 1.0 exactly as
  before (`DeviceOptions.cpp:113` unchanged). No other caller is affected: this report changes no product code.
- **ALREADY-FIXED evidence.** `src/core/ControlCommandsDeviceParams.cpp:170` holds the guard
  (`!std::isfinite(scale) || scale < Min… || scale > Max…`), added by ancestor commit `7739b54219`; the regression
  test is `tests/src/core/DeviceToolsChainTest.cpp:438`, and rows 3-7 show it fails without that guard.

## Other findings

- The control socket cannot carry a NaN JSON literal (`src/core/ControlServer.cpp:537`), so any finding phrased as
  `"editor_scale": NaN` on the wire is reachable only in-process through `ControlRegistry::invoke`. Worth keeping in
  the finding templates; not a defect.
- No product code was modified, so no registration list entry was needed and `git status` is clean apart from this
  report.
