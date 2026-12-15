ALREADY-FIXED

# Cluster 3074: absolute-path validation rejects Windows paths

## Evidence

- The finding's helper is `stemRequireAbsolutePath` (`src/core/ControlStemSupport.cpp:552`). It no longer tests for a leading `/`.
  - `src/core/ControlStemSupport.cpp:545-550` (`isWindowsAbsolutePath`) accepts `C:\…`, `C:/…`, `\\server\share…` and `//server/share…`, and refuses the drive-relative `C:x.wav` and a bare `C:`.
  - `src/core/ControlStemSupport.cpp:566-571` accepts the path when it is Windows-absolute, or when `QDir::isAbsolutePath` says so (the platform-aware Qt check the finding asks for). A drive-prefixed value is decided by the Windows helper first, because Qt 5 on Windows answers any `X:` prefix as absolute.
- The fix was already on this branch. `git log -L545,550:src/core/ControlStemSupport.cpp` lists `90a9e27f45` (Q050-035, "accept Windows drive and UNC absolute paths"), `deb3470c5c` and `62dfcdc472` (new-p15-42, incomplete UNC refused and split into helpers). Earlier reports: `docs/qwen-fixes-2026-10/cluster-Q050-035.md`, `docs/qwen-fixes-2026-10/cluster-new-p15-42.md`.
- Existing regression test: `tests/src/core/StemSplitPipelineTest.cpp:466` (`testValidatorAcceptsWindowsAbsolutePathsThroughJobStart`). It asserts that `C:\music\mix.wav`, `C:/music/mix.wav`, `\\server\share\mix.wav` and `//server/share/mix.wav` are accepted (lines 478-487), and that `mix.wav`, `C:relative.wav` and `C:` are refused (lines 471-476). It also checks that a Windows path reaches the engine's own missing-file refusal through the registered command (lines 489 onward).
- All callers of the helper go through the same function: `src/core/ControlCommandsStems.cpp:122` and `:181`, and `src/core/ControlCommandsStemModel.cpp:94`. There is no second `/`-only check.

## Commands run this session

Build:

```
cmake --build build --target StemSplitPipelineTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?
EXIT=0
```

Test, run from `build/tests`:

```
ctest -R StemSplitPipeline --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?
EXIT=0
Test #726: StemSplitPipelineTest ... Passed 5.90 sec
100% tests passed out of 1
```

Both are in `/home/kruzzzzy/.config/kads/zene/state/runs/3074.r1/logs/`. A Haiku assistant ran them and I read `test-1.log` myself.

No product code changed, so there is no red/green run.

## Self-check

- Red/green: not applicable. No fix was made, so there is no reverted-product run. The existing test passes (EXIT=0 above) on the unchanged code.
- Deterministic: the test calls `stemRequireAbsolutePath` on fixed strings, with no timing, sleeps, threads or filesystem reads. The missing-file cases use paths that cannot exist.
- Complete: callers are `ControlCommandsStems.cpp:122`, `:181` and `ControlCommandsStemModel.cpp:94`, all going through the one helper.
- No collateral damage: nothing changed, so saved projects load as before.
- ALREADY-FIXED proof: `src/core/ControlStemSupport.cpp:545-550` and `:566-571`, introduced by `90a9e27f45`.
- Verdict has evidence: the code lines above, plus the passing test from this session.
- No new test was added, because the existing test already covers the finding and passes.
- No product code, header or registration list changed. The audio thread, undo and control commands are untouched.

## Other findings

None.

Delegation: Haiku built `StemSplitPipelineTest` and ran its ctest, then reported the exit codes. I read the test log to check them.
