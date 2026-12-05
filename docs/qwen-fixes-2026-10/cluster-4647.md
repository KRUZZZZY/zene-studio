ALREADY-FIXED

# Cluster 4647: Bounce rejects valid absolute paths on Windows

## Evidence
- The old check `outPath.startsWith(QLatin1Char('/'))` is gone. `src/core/BounceInPlace.cpp:188` now calls `BounceInPlace::isAbsoluteOutputPath(outPath)`.
- `src/core/BounceInPlace.cpp:342-345` defines it as `QDir::isAbsolutePath(outPath)`, which is platform-aware (drive-letter and UNC paths on Windows).
- Declared at `include/BounceInPlace.h:164`.
- The sibling caller `src/core/MixerBusFreeze.cpp:92` uses the same helper, so both paths agree.
- The fix is commit `c75b15093a` ("fix(bounce): accept platform absolute output paths (cluster 4647)"), an ancestor of this branch HEAD. It changed `include/BounceInPlace.h`, `src/core/BounceInPlace.cpp` and `tests/src/core/BounceInPlaceTest.cpp`.
- Existing test: `tests/src/core/BounceInPlaceTest.cpp:210-219` (`outputPathAbsoluteSyntaxFollowsThePlatform`). On Windows it asserts `C:/Bounces/track.wav` and `\\server\share\track.wav` are accepted. On other platforms it asserts `/tmp/track.wav` is accepted and `relative/track.wav` is refused.
- Linux cannot exercise the Windows branch of that test. Only the Q_OS_WIN assertions cover drive-letter and UNC paths, and they were not run here.

## Commands (this session)
- `cmake --build build -j4 --target zene BounceInPlaceTest > logs/build-1.log 2>&1` EXIT=0
- `cd build/tests && ctest -R BounceInPlace --output-on-failure > logs/test-1.log 2>&1` EXIT=0 (1/1 passed, BounceInPlaceTest)
- Steps 4/4b (RED/GREEN and revert/reapply) were not run: no new product change was made, so there is nothing to revert. The fix was proven by the earlier commit's test.

## Other findings
- Other `startsWith(QLatin1Char('/'))` path checks exist in `src/core/ControlCommandsPluginState.cpp:97` and `src/core/ControlServerSocket.cpp:343`. They are outside this bug's bounce path and were not changed or investigated.

Delegation: Haiku ran the build and ctest (both EXIT=0). Searching, the verdict and this report were done by me.

## Self-check
- Regression test fails without the fix / passes with it: not re-run this session; no product change was made. `BounceInPlaceTest` passes on HEAD (ctest EXIT=0, logs/test-1.log). The earlier fix commit `c75b15093a` added `isAbsoluteOutputPath`, which does not exist before it, so the test cannot compile without the fix. The Windows branch is not exercised on this Linux box.
- Determinism: `outputPathAbsoluteSyntaxFollowsThePlatform` (`tests/src/core/BounceInPlaceTest.cpp:210`) is a pure string check on fixed literals. It has no timing, sleeps, threads or I/O.
- Complete fix: both callers of the helper, `BounceInPlace.cpp:188` and `MixerBusFreeze.cpp:92`, use `QDir::isAbsolutePath`. No `startsWith('/')` remains in the bounce path. Unrelated `startsWith('/')` checks elsewhere are listed above under Other findings.
- No collateral damage: Linux and macOS behaviour is unchanged, since `QDir::isAbsolutePath` accepts `/...` and refuses relative paths. The check only validates a new output path, so no saved data is affected.
- ALREADY-FIXED evidence: `src/core/BounceInPlace.cpp:188` and `src/core/BounceInPlace.cpp:342-345` (`return QDir::isAbsolutePath(outPath);`).
