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
overload that `plugin.state_save` (`ControlCommandsPluginState.cpp:98-101`) now calls. A leading `/` is absolute in EVERY style (the rule
the handler always had, so nothing that was accepted is refused: round 1's Windows style wrongly dropped it, reviewer point 1, fixed).
The Windows style adds `X:\`/`X:/` drive paths and `\\server\share` / `//server/share` UNC paths (non-empty server and share); drive-relative
`C:x`, a lone `\\server`, `\x` and Qt resource paths `:/x` stay refused. On a POSIX host the style is POSIX, i.e. exactly the old behaviour.
A style parameter is used rather than a bare `QFileInfo::isAbsolute()` because Qt cannot be asked about Windows paths on a Linux host.
`controlSetHostPathStyleOverride()` is a test seam (atomic, never set outside tests, nothing on the audio thread).
No control command added.

## Regression tests (`tests/src/core/ControlPathRulesTest.cpp`, registered in `tests/CMakeLists.txt`)

Pure rule slots: `windowsDriveAndUncPathsAreAbsolute`, `windowsKeepsTheLeadingSlashRule` (the corrected expectation: `/exports/state.xpf`
is absolute under the Windows style), `windowsRelativeFormsAreRefused`, `posixRuleIsUnchanged`, `overrideSeamSwitchesTheHostStyle`, `hostFormUsesHostStyle`.

Handler-connected slot `theStateSaveAcceptsWindowsAbsolutePaths` (reviewer point 2): drives the real `plugin.state_save` through
`ControlRegistry` on an effect the test builds into an instrument track's chain (no plugin module needed), under the Windows style via the
seam. Each Windows path (`C:\exports\state.xpf`, `D:/exports/state.xpf`, `\\server\share\state.xpf`) is planted as a file in a private
temporary working directory, so an accepted path ends in the "already exists" refusal (Refused, file content still `keep`: nothing is
written) while a path judged relative ends in InvalidArgs; under the host rule the same paths are still InvalidArgs; a leading-`/` path
saves OK under the Windows rule. No clock, sleep or thread. Skipped on Windows hosts (there a drive path is genuinely absolute).
(A first attempt put this slot in UndoHonestyStateTest; it SKIPped here because this build tree has no instrument module, so it was moved.)

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/2896.r2/logs/`)

4b, handler-only reversal (`fix.patch` = `git diff 3436a808b -- src/core/ControlCommandsPluginState.cpp`, base-to-working-tree; the new
header/seam stay, so the SAME test builds):
- GREEN: `cmake --build build --target zene ControlPathRulesTest -j4 > build-green2.log` EXIT=0; `ctest -R ControlPathRulesTest --output-on-failure > test-green2.log` (from build/tests) EXIT=0;
  `ctest -V` (`test-verbose2.log`): 9 passed, 0 failed, 0 skipped, including `theStateSaveAcceptsWindowsAbsolutePaths`.
- `git apply -R fix.patch` EXIT=0; `cmake --build ... > build-revert2.log` EXIT=0; `ctest -R ControlPathRulesTest > test-revert2.log` **EXIT=8**:
  8 passed, 1 failed, 0 skipped; `FAIL! theStateSaveAcceptsWindowsAbsolutePaths() '!accepted[i].ok && accepted[i].errorKind == ControlErrorKind::Refused'
  returned FALSE. (C:\exports\state.xpf was not taken as absolute under the Windows rule)` at `ControlPathRulesTest.cpp(241)`.
- `git apply fix.patch` EXIT=0; `cmake --build ... > build-restore2.log` EXIT=0; `ctest -R ControlPathRulesTest > test-restore2.log` EXIT=0.

Family: `cmake --build build --target UndoHonestyStateTest ReversibilityUndoDeviceTest -j4 > build-family.log` EXIT=0;
`ctest -R 'ControlPathRulesTest|UndoHonestyStateTest|ReversibilityUndoDeviceTest' > test-family.log` EXIT=8: ControlPathRulesTest and
UndoHonestyStateTest pass; `ReversibilityUndoDeviceTest` fails two slots with `the LADSPA host plugin 'ladspaeffect' is not in this build`
(`ReversibilityUndoDeviceTest.cpp:337`, `:428`, `:529` - plugin.load of a module that is absent from this targeted build tree; unrelated to
state_save paths; I did not run it on the base to confirm it fails there too).

Gates: `python3 .../feature_check.py <worktree> > gates.log` EXIT=0, RESULT: PASS (all eight gates).

Round 1 logs are in `.../2896.r1/logs/` (RED stub run EXIT=8, original green).

## Not verified

- No Windows host: the Windows branch of the host style (`Q_OS_WIN`) was not compiled or run here; the Windows rule is proven through the style parameter.
- `plugin.state_save` was not driven end to end with a Windows path on Linux (it cannot be: the host style is POSIX).

## Other findings

- `src/core/ControlCommandsHandoff.cpp:174` `missingFolders()` seeds its prefix only for a leading `/`, so on Windows a drive path would
  be rebuilt without its drive-root handling (not an absoluteness check; left alone).

Delegation: Haiku ran the green, reverted-handler and restored build+ctest cycles and reported the exit codes and failing slot (I re-ran `ctest -V` myself to confirm 0 skips, and ran the family and gates myself); I wrote the fix, tests and report.

## Self-check
- Fails with the handler fix reversed / passes with it: the same `ControlPathRulesTest` builds both ways; EXIT=8 (`test-revert2.log`) vs EXIT=0 (`test-green2.log`, `test-restore2.log`). Full-product reversal does not compile the test (header absent), which is why the handler-only reversal is the proof.
- Deterministic: string rules plus a command call under an explicit style seam; fixture files in a private temp dir; no clock, sleep or thread.
- Complete: the sites named by the finding were checked (see Verdict); `render.render` and the other siblings already use platform-aware checks; Handoff `missingFolders` noted below.
- No collateral: everything the old handler accepted (any leading `/`) is still accepted on every host; POSIX hosts behave exactly as before; Windows hosts additionally accept drive/UNC paths. No saved data, limits, commands, undo or audio-thread code touched.
- Not ALREADY-FIXED/FALSE-POSITIVE: the `plugin.state_save` half was still broken at base.
