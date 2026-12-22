BLOCKED

Blocked step: the gates (procedure step 5). The bug itself is fixed and proven (RED EXIT=8 / GREEN EXIT=0 below, round 4), but
`feature_check.py` is refused by this session's git guard, so the completion check keeps one FAIL (`gates`) that I cannot clear without
working around the guard. Output (`gates-1.log`, EXIT=1):

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568d9...']' returned non-zero exit status 97.
```

Missing capability: running `feature_check.py`, which checks out its baseline tree (outside this worktree), from this lane. Round 3 ran the
same gates with EXIT=0 (all eight PASS); product code has not changed since, only the train merge f807ab3ac8 came in.
Bug verdict: FIXED (evidence below).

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

## Commands and results, round 4 (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/2896.r4/logs/`)

`fix.patch` = `git diff 3436a808b6 -- src/core/ControlCommandsPluginState.cpp` (handler change only; the new header/seam stay so the SAME test
builds both ways). Build commands run from the worktree, ctest from `build/tests`:
- `cmake --build build --target zene ControlPathRulesTest -j4 > build-1-green.log 2>&1` EXIT=0; `ctest -R ControlPathRulesTest -V > test-1-green.log 2>&1`
  EXIT=0: `Totals: 9 passed, 0 failed, 0 skipped`.
- `git apply -R fix.patch` EXIT=0; `cmake --build ... > build-2-red.log` EXIT=0; `ctest -R ControlPathRulesTest -V > test-2-red.log` **EXIT=8**:
  `Totals: 8 passed, 1 failed, 0 skipped`; `FAIL!  : ControlPathRulesTest::theStateSaveAcceptsWindowsAbsolutePaths() '!accepted[i].ok &&
  accepted[i].errorKind == ControlErrorKind::Refused' returned FALSE. (C:\exports\state.xpf was not taken as absolute under the Windows rule)`
  at `ControlPathRulesTest.cpp(278)`.
- `git apply fix.patch` EXIT=0; `cmake --build ... > build-3-restore.log` EXIT=0; `ctest -R ControlPathRulesTest -V > test-3-restore.log` EXIT=0
  (`Totals: 9 passed, 0 failed, 0 skipped`).
- Family: `ctest -R "ControlPathRules|UndoHonestyState|PluginState" --output-on-failure > test-4-family.log` EXIT=8: ControlPathRulesTest and
  UndoHonestyStateTest passed; ReverbSCPluginStateTest "Not Run" because its executable was not built in this tree (only `zene ControlPathRulesTest`
  were built); unrelated to this change, not run.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1` EXIT=1, refused by the guard (see top).
- Completion check: `python3 .../submit_check.py <worktree> 2896 > submit-1.log 2>&1` EXIT=1: all rows PASS except `gates (feature_check.py)`.

Round 3 changes (already committed in 6d6ac18c5a, which answers the round-3 checkpoint): the QSKIP and its `#if` are gone; the refusal side runs
under an explicit `PathStyleScope(ControlPathStyle::Posix)`; the fixture paths are chosen per host in `stateSaveFixture()`
(`ControlPathRulesTest.cpp:113-130`); all assertions kept. No src/ or include/ change in rounds 3 or 4.

## Not verified

- No Windows host (the fixture's `Q_OS_WIN` branch is likewise uncompiled here): the Windows branch of the host style (`Q_OS_WIN`) was not compiled or run here; the Windows rule is proven through the style parameter.
- `plugin.state_save` was not driven end to end with a Windows path on Linux (it cannot be: the host style is POSIX).

## Other findings

- `src/core/ControlCommandsHandoff.cpp:174` `missingFolders()` seeds its prefix only for a leading `/`, so on Windows a drive path would
  be rebuilt without its drive-root handling (not an absoluteness check; left alone).

Delegation: Haiku ran the round-4 green / reverted-handler / restored build+ctest cycle and the family run and reported exit codes and slot results (I checked the Totals and FAIL! lines in the logs myself). I ran the gate script and the completion check myself (two short commands) and wrote the report; no Sonnet start was needed because rounds 3-4 required no new code.

## Self-check
- Fails with the handler fix reversed / passes with it: the same `ControlPathRulesTest` builds both ways; round 4: EXIT=8 (`test-2-red.log`, slot `theStateSaveAcceptsWindowsAbsolutePaths`, line 278) vs EXIT=0 (`test-1-green.log`, `test-3-restore.log`). Full-product reversal does not compile the test (header absent), which is why the handler-only reversal is the proof.
- Deterministic: string rules plus a command call under an explicit style seam; fixture files in a private temp dir; no clock, sleep or thread. No QSKIP anywhere in the test; round 2's skip was removed.
- Complete: the sites named by the finding were checked (see Verdict); `render.render` and the other siblings already use platform-aware checks; Handoff `missingFolders` noted below.
- No collateral: everything the old handler accepted (any leading `/`) is still accepted on every host; POSIX hosts behave exactly as before; Windows hosts additionally accept drive/UNC paths. No saved data, limits, commands, undo or audio-thread code touched. Rounds 3 and 4 changed only the test and this report.
- Gates: not run to completion, the guard refuses `feature_check.py` (see top); round 3's run was EXIT=0.
- Not ALREADY-FIXED/FALSE-POSITIVE: the `plugin.state_save` half was still broken at base.
