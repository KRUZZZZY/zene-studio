FIXED

# Cluster 2896 — Valid Windows absolute paths are rejected

## Verdict and evidence

REAL, and fixed for the one place still affected. Of the sites the finding names:

- `src/core/ControlCommandsPluginState.cpp:97` (`plugin.state_save`) tested `path.startsWith('/')`, so `C:\exports\state.xpf`
  and `\\server\share\state.xpf` were refused with "'path' must be an absolute path". **Still broken on this branch; fixed here.**
- `src/core/ControlCommandsProject.cpp:250` (`render.render`) already uses `QFileInfo(*out).isAbsolute()` — nothing to do.
- Siblings checked: `plugin.state_load` and `openFileInInstrument` (`ControlCommandsPluginState.cpp:178`, `:267`) use `QFileInfo::isAbsolute()`;
  `ControlCommandsMasteringRun.cpp:188` (cluster 5653), `ControlCommandsMeterFile.cpp:187-191` and
  `ControlStemSupport.cpp:545-577` already accept drive/UNC paths. `ControlCommandsRenderStems.cpp` and `BounceInPlace.cpp` have no `'/'` test any more.

## The fix

New `include/ControlPathRules.h` + `src/core/ControlPathRules.cpp`: `controlIsAbsoluteFilePath(path, ControlPathStyle)` and a host-style
overload. POSIX style = leading `/` (exactly the old rule, so Linux/macOS behaviour is unchanged, and Qt resource paths `:/x` stay refused).
Windows style = `X:\`/`X:/` drive path, or `\\server\share` / `//server/share` with non-empty server and share; drive-relative `C:x`,
`\\server`, `\x` and `/x` are refused. `plugin.state_save` now calls the host-style overload. A style parameter (rather than a bare
`QFileInfo::isAbsolute()` as the finding suggests) is used because `QFileInfo` cannot be asked about Windows paths on a Linux host, so it
could not be regression-tested here; on Windows hosts the host style is Windows. No control command added; nothing on the audio thread.

## Regression test

`tests/src/core/ControlPathRulesTest.cpp` (registered in `tests/CMakeLists.txt`), pure string rules, no filesystem/clock:
`windowsDriveAndUncPathsAreAbsolute`, `windowsRelativeFormsAreRefused`, `posixRuleIsUnchanged`, `hostFormUsesHostStyle`.

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/2896.r1/logs/`)

RED (helper present with the Windows branch temporarily stubbed to the old `startsWith('/')` rule):
- `cmake --build build --target zene ControlPathRulesTest -j4 > build-red2.log` — EXIT=0
- `ctest -R ControlPathRulesTest --output-on-failure > test-red.log` (from build/tests) — EXIT=8; 4 passed, 2 failed:
  `windowsDriveAndUncPathsAreAbsolute` (`ControlPathRulesTest.cpp:46` returned FALSE for `C:\exports\state.xpf`) and
  `windowsRelativeFormsAreRefused` (`:61`, `/exports/state.xpf` accepted as Windows-absolute by the stub).
  (An earlier build, `build-red.log`, EXIT=2, failed only on `-Werror=unused-function` from the stub; fixed the stub.)

GREEN (real fix):
- `cmake --build build --target zene ControlPathRulesTest UndoHonestyStateTest -j4 > build-green.log` — EXIT=0
- `ctest -R 'ControlPathRulesTest|UndoHonestyStateTest' --output-on-failure > test-green.log` — EXIT=0, 2/2 passed
  (UndoHonestyStateTest is the family that covers the plugin-state commands).

4b (product diff reverted: `git diff -- include/ControlPathRules.h src/core/ControlPathRules.cpp src/core/ControlCommandsPluginState.cpp
src/core/CMakeLists.txt > fix.patch` EXIT=0; `git apply -R fix.patch` EXIT=0):
- `cmake --build build --target ControlPathRulesTest -j4 > build-revert.log` — **EXIT=2**: `ControlPathRulesTest.cpp:33: fatal error: ControlPathRules.h:
  No such file` — the regression test cannot even build without the fix.
- `ctest -R ControlPathRulesTest > test-revert.log` — EXIT=0, but that ran the stale binary left by the earlier green build
  (the build had failed), so it is NOT evidence; the behavioural red evidence is the stub run above.
- `git apply fix.patch` EXIT=0; `cmake --build build --target zene ControlPathRulesTest -j4 > build-reapply.log` EXIT=0;
  `ctest -R ControlPathRulesTest > test-reapply.log` EXIT=0 (1/1 passed).

Gates: `python3 .../feature_check.py <worktree> > gates-2.log` — EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length). The first run (`gates.log`, EXIT=1) failed
only because I had put the three new registry lines out of byte order; re-sorted.

## Not verified

- No Windows host: the Windows branch of the host style (`Q_OS_WIN`) was not compiled or run here; the Windows rule is proven through the style parameter.
- `plugin.state_save` was not driven end to end with a Windows path on Linux (it cannot be: the host style is POSIX).

## Other findings

- `src/core/ControlCommandsHandoff.cpp:174` `missingFolders()` seeds its prefix only for a leading `/`, so on Windows a drive path would
  be rebuilt without its drive-root handling (not an absoluteness check; left alone).

Delegation: Haiku ran the RED, GREEN, reverted-fix and re-apply/gate builds and ctest runs and reported exit codes (I re-read the green ctest log and the gate logs myself); I wrote the fix, test and registrations.

## Self-check
(filled in after submit_check, below)
