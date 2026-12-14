FALSE-POSITIVE

# Cluster new-p9-10: "A project file can supply a negative audio-loop start"

## Verdict and evidence

A project file cannot supply a negative `audioLoopStart`, so `engaged` and `fold` never see one.

- `src/core/Clip.cpp:713-718` (`loadClipEdits`): `loopfrom` is read as
  `std::max<qlonglong>(0, ...)`, so it is never below 0. The start is only read when `loopframes > 0`, and
  `loopframes` is itself clamped to `>= 0` (line 713).
- `loopfrom` is read at that one place only. The other writers of `audioLoopStart` are:
  - `ClipAudioLoop.cpp:133`, `withLoop`, which refuses `start < 0` at lines 122-126.
  - `ClipAudioLoop.cpp:158`, the rotation loop, whose `first >= 0` is checked at line 144.
  - the clear path at line 115, which writes 0.
- `fold` (`ClipAudioLoop.cpp:98`) returns `std::max<int64>(0, position)` for any position before the loop's end,
  so it cannot return a negative frame. A negative start is the only way past that guard, and it is unreachable.
- The finding's example (`loopfrom=-100`, `loopframes=200`) loads with start 0.

## Contract test

I added `AudioClipLoopTest::aProjectFileCannotSupplyANegativeLoopStart` (`tests/src/core/AudioClipLoopTest.cpp`).
It restores a clip from an element with `loopfrom=-100` and `loopframes=200`, and asserts start == 0, frames == 200
and `engaged`. It also asserts that `fold` is `>= 0` for several positions. It passes with no product change, because
there is no bug to fix. No product file is touched, so there is no RED run and no fix.patch.

| Command | EXIT | Result |
|---|---|---|
| `cmake --build build --target zene AudioClipLoopTest -j4 > logs/build-1.log 2>&1` | 0 | built |
| `cd build/tests && ctest -R AudioClipLoopTest --output-on-failure > logs/test-1.log 2>&1` | 0 | 1/1 passed |
| `cd build/tests && ctest -R AudioClipLoopTest -V > logs/test-2.log 2>&1` | 0 | `PASS : AudioClipLoopTest::aProjectFileCannotSupplyANegativeLoopStart()`; 14 passed, 0 failed |

## Other findings

- Overflow, not negative start. A loaded `loopfrom` near `LLONG_MAX` makes `start + frames` in `engaged`
  (`ClipAudioLoop.cpp:83`) and `fold` (line 97) overflow a signed 64-bit value, which is undefined behaviour. After that,
  `SamplePlayHandle::snapshotAudioLoop` narrows the value to `int` (lines 205-208). This is a different defect from the
  one reported. It is the subject of cluster new-p10-4, so I did not fix it here.

Delegation: Haiku built `zene` and `AudioClipLoopTest` and ran the test (exit codes confirmed by me from the logs).

## Gates

`python3 .../feature_check.py <worktree> > logs/gate-1.log 2>&1` exited 1 before printing a table. The script runs
`git -C .../gate-baselines/tree checkout -q --detach <sha>` for its baseline, and the sandbox guard refused that command
(`bunny-guard: ... is not allowed`). I did not work around it, so the gate table is unverified for this change.
The change is one new test function in an existing, already-registered test file and no product file.

## Self-check

- **Test fails with the fix reverted and passes with it:** not applicable. The verdict is FALSE-POSITIVE and no product
  file changed. The contract test passes on the unchanged code (`logs/test-2.log`, EXIT 0, 14 passed). Reverting the
  `std::max(0, ...)` clamp at `Clip.cpp:716` would make its `audioLoopStart == 0` assertion fail, but I did not run that.
- **Deterministic:** yes. It uses a fixed XML element (`loopfrom=-100`, `loopframes=200`) and fixed `fold` positions,
  with no timing, sleeps or threads, and it does no render.
- **Fix at the cause and complete:** no fix. All writers of `audioLoopStart` were checked (`Clip.cpp:716`,
  `ClipAudioLoop.cpp:115`, `:133`, `:158`) and none can store a negative start. The signed-overflow variant is listed
  under Other findings.
- **No collateral damage:** no product file changed, so saved data loads as before.
- **FALSE-POSITIVE evidence:** `src/core/Clip.cpp:716` (the clamp), `src/core/ClipAudioLoop.cpp:98` (`fold` never
  returns below 0 for positions before the end) and `src/core/ClipAudioLoop.cpp:122-126` (`withLoop` refuses a negative start).
- **Gates:** `feature_check.py` could not run here (see Gates above): it is unverified, not passed.
