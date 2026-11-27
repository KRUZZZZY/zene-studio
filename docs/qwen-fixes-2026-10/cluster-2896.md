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
seam. Fixture paths are chosen per host inside `stateSaveFixture()`: on POSIX the literals `C:\exports\state.xpf`, `D:/exports/state.xpf`,
`\\server\share\state.xpf` (relative names there, resolved inside a private temporary working directory); on Windows the same three shapes
(drive with backslashes, drive with slashes, `\\localhost\C$\...` admin-share UNC) derived from the QTemporaryDir via
`QDir::toNativeSeparators`, so planting never leaves the temp dir. Each file is planted first, so an accepted path ends in the "already
exists" refusal (Refused, content still `keep`: nothing written) while a path judged relative ends in InvalidArgs. The refusal side runs under
an explicit `PathStyleScope(ControlPathStyle::Posix)`, so the InvalidArgs assertions hold on every host; a save to the temp dir's own absolute
path (leading `/` on POSIX) must succeed under the Windows style. There is no QSKIP and no `#if` around the test body (round 2's QSKIP was
removed as a weakening; the only `Q_OS_WIN` branch is inside the fixture helper). No clock, sleep or thread.
Not verified: the Windows branch of the fixture (and the admin-share UNC path, which needs the host's admin shares enabled) was not compiled or run here.
(A first attempt put this slot in UndoHonestyStateTest; it SKIPped because this build tree has no instrument module, so it was moved.)

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/2896.r2/logs/`)

4b, handler-only reversal (round 3 logs in `/home/kruzzzzy/.config/kads/zene/state/runs/2896.r3/logs/`; `fix.patch` = `git diff 3436a808b --
src/core/ControlCommandsPluginState.cpp`; the new header/seam stay, so the SAME test builds):
- GREEN: `cmake --build build --target zene ControlPathRulesTest -j4 > build-green.log` EXIT=0; `ctest -R ControlPathRulesTest -V > test-green.log`
  (from build/tests) EXIT=0: 9 passed, 0 failed, 0 skipped, including `theStateSaveAcceptsWindowsAbsolutePaths`.
- `git apply -R fix.patch` EXIT=0; `cmake --build ... > build-revert.log` EXIT=0; `ctest -R ControlPathRulesTest -V > test-revert.log` **EXIT=8**:
  8 passed, 1 failed, 0 skipped; `FAIL! theStateSaveAcceptsWindowsAbsolutePaths() '!accepted[i].ok && accepted[i].errorKind == ControlErrorKind::Refused'
  returned FALSE. (C:\exports\state.xpf was not taken as absolute under the Windows rule)` at `ControlPathRulesTest.cpp(278)`.
- `git apply fix.patch` EXIT=0; `cmake --build ... > build-restore.log` EXIT=0; `ctest -R ControlPathRulesTest -V > test-restore.log` EXIT=0 (9 passed, 0 skipped).

Round 2 family run (product code unchanged since; round 3 is test-only): ControlPathRulesTest and UndoHonestyStateTest pass;
ReversibilityUndoDeviceTest fails two slots with `the LADSPA host plugin 'ladspaeffect' is not in this build` (`ReversibilityUndoDeviceTest.cpp:337`,
`:428`, `:529`), unrelated to state_save paths; not run on the base.

Gates (round 3): `python3 .../feature_check.py <worktree> > gates.log` EXIT=0, RESULT: PASS (all eight gates).

## Not verified

- No Windows host (the fixture's `Q_OS_WIN` branch is likewise uncompiled here): the Windows branch of the host style (`Q_OS_WIN`) was not compiled or run here; the Windows rule is proven through the style parameter.
- `plugin.state_save` was not driven end to end with a Windows path on Linux (it cannot be: the host style is POSIX).

## Other findings

- `src/core/ControlCommandsHandoff.cpp:174` `missingFolders()` seeds its prefix only for a leading `/`, so on Windows a drive path would
  be rebuilt without its drive-root handling (not an absoluteness check; left alone).

Delegation: Haiku ran the round-3 green, reverted-handler and restored build+ctest cycles and reported exit codes and slot results; I wrote the test change and report and ran the gates myself.

## Self-check
- Fails with the handler fix reversed / passes with it: the same `ControlPathRulesTest` builds both ways; EXIT=8 (`test-revert.log`, slot `theStateSaveAcceptsWindowsAbsolutePaths`) vs EXIT=0 (`test-green.log`, `test-restore.log`). Full-product reversal does not compile the test (header absent), which is why the handler-only reversal is the proof.
- Deterministic: string rules plus a command call under an explicit style seam; fixture files in a private temp dir; no clock, sleep or thread. No QSKIP anywhere in the test; round 2's skip was removed.
- Complete: the sites named by the finding were checked (see Verdict); `render.render` and the other siblings already use platform-aware checks; Handoff `missingFolders` noted below.
- No collateral: everything the old handler accepted (any leading `/`) is still accepted on every host; POSIX hosts behave exactly as before; Windows hosts additionally accept drive/UNC paths. No saved data, limits, commands, undo or audio-thread code touched. Round 3 changed only the test and this report.
- Not ALREADY-FIXED/FALSE-POSITIVE: the `plugin.state_save` half was still broken at base.
