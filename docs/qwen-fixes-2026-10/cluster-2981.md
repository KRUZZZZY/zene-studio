FIXED

# Cluster 2981: negative playlist lengths accepted as default timing

## Verdict evidence
- REAL. `src/core/ControlCommandsSessionPerform.cpp` `playlistStep` set `step.linked = bars <= 0.0`, and `setPlaylist` passed `args.value("bars").toDouble(0.0)`, so an explicit `bars: -1` was indistinguishable from an omitted value and installed linked timing. The schema (`numberProperty()`, line ~301) only checks the type, so the handler is the only place that can refuse it.
- Fix: `setPlaylist` reads `bars` once, before any scene is touched, and returns `InvalidArgs` ("'bars' must not be negative") when it is `< 0`. An omitted `bars` (default 0) still links to the row's length; explicit `0` behaves as before (linked), so existing callers are unchanged. No command added; no audio-thread code touched.
- Siblings checked: the only other writer of `FollowAction::timeBars` in src is `playlistStep`; the project loader already clamps negative `timeBars` to 0 (`tests/src/core/SessionMalformedAttributeTest.cpp:482`), so saved data loads as before.
- Rejection happens before `sessionBlockXml`/`recordSessionEdit`, so no undo step is created on refusal.

## Regression test
`tests/src/core/SessionPerformTest.cpp` `aNegativePlaylistLengthIsRefused`: `bars:-1` is refused with `InvalidArgs`, the scenes' chains stay empty, and an omitted `bars` is still linked.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/2981.r1/logs)
- RED (test only, no fix): `cmake --build build --target zene SessionPerformTest -j4` > build-1.log EXIT=0; `cd build/tests && ctest -R SessionPerformTest --output-on-failure` > test-1.log EXIT=8: `FAIL! SessionPerformTest::aNegativePlaylistLengthIsRefused() '!negative.ok' returned FALSE`.
- GREEN (fix): build-2.log EXIT=0; test-2.log EXIT=0 (all SessionPerformTest cases pass).
- 4b revert: `git diff -- src/core/ControlCommandsSessionPerform.cpp > fix.patch && git apply -R fix.patch` EXIT=0; build-3.log EXIT=0; test-3.log EXIT=8 (`Totals: 14 passed, 1 failed`, the new test); `git apply fix.patch` EXIT=0; build-4.log EXIT=0; test-4.log EXIT=0.
- Gate: `feature_check.py <worktree>` > gate-1.log EXIT=0, RESULT: PASS (all 8 rows PASS).
- Only `SessionPerformTest` was run as the ctest family; wider session tests were not run.

## Self-check
- Test is deterministic: no timing, sleeps or threads. No skips added.
- New function CCN: none added; `setPlaylist` gained one branch.
- TSan not available locally; no concurrency touched (command handler, not the audio thread).

Delegation: none. Haiku was unavailable this session and the build/test runs were short, so I ran them myself.

### Self-check answers
- Red/green: reverted fix gives test-3.log EXIT=8 (new test fails); with fix test-2.log/test-4.log EXIT=0.
- Deterministic: the test calls the registry synchronously with fixed arguments (`bars:-1`, omitted); no clocks, sleeps or threads.
- Complete: `playlistStep` has the single caller `setPlaylist`; the loader already clamps negative `timeBars` (SessionMalformedAttributeTest.cpp:482); `set_playlist` is the only command that takes `bars`.
- No collateral damage: omitted and `0` bars behave exactly as before; positive values unchanged; the check only rejects `< 0`, which no valid caller could use; saved data is not touched.
- Verdict is FIXED, so no ALREADY-FIXED/FALSE-POSITIVE reference needed.
