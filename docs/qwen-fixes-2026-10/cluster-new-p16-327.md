FIXED

# Cluster new-p16-327: a refused loop edit cleared the existing rotation offset

## Evidence the bug was real

`src/core/ClipAudioLoop.cpp:116-142` (before the fix), `audioloop::withLoop()`:

- Line 118 unconditionally did `edits->audioLoopOffset = 0;` on the caller's `ClipEdits` before any validation.
- The negative-start refusal (old lines 128-131) and the past-the-end refusal (old lines 133-137, `frames <= 0 || !insideWindow(...)`) set `*error` and `return false` with no restore, so a refused edit left `audioLoopOffset` zeroed even though the existing loop was unchanged.
- Sibling `rotated()` (`src/core/ClipAudioLoop.cpp:174-195`) already had the correct shape: it builds a local `ClipEdits after` and only assigns `*edits = after` on success (old line 193).

Reach: the sole production caller, `setAudioLoop()` in `src/core/ControlCommandsClipEnvelope.cpp:209-213`, copies to a local `after`, returns early discarding it on failure, and checkpoints/sets only on success, so the persisted clip is masked. Direct callers of the exported `withLoop()` (`include/ClipAudioLoop.h:73`) holding a live `ClipEdits` are not: their offset is silently cleared by a refused edit. The existing direct tests at `tests/src/core/AudioClipLoopTest.cpp` (INT_MIN and -8 starts) started from offset 0, so they could not catch it.

## Fix (`src/core/ClipAudioLoop.cpp:116-144`)

`withLoop()` now stages the result in a temporary `ClipEdits after = *edits` (seeded from the caller's edits, not `clip.clipEdits()`, so unrelated caller-set fields are preserved), clears the offset and sets the loop fields on the temporary, and assigns `*edits = after` only on the two success paths: the `length<=0` clear path and the valid-loop path. Both refusal branches return false with `*edits` untouched. Success semantics are exactly as before: a new loop or a clear zeroes the offset; a clear zeroes start/frames.

Siblings checked and left unchanged, as they are already consistent:

- `rotated()` / `rotationLoop()` (`src/core/ClipAudioLoop.cpp:148-195`): mutate only a local copy seeded from `clip.clipEdits()` and assign `*edits` only on a turned rotation; a whole number of turns returns true with `edits` untouched, as documented in `include/ClipAudioLoop.h:74-79`.
- `setAudioLoop()` (`src/core/ControlCommandsClipEnvelope.cpp:209-213`): unchanged; its copy-then-discard-on-failure / checkpoint-only-on-success flow now matches `withLoop()`'s own contract.
- `withLandingLoop()` (`src/core/ControlCommandsSessionRecordLand.cpp:367-381`): takes `ClipEdits` by value and validates (size/rate/length) before clearing the offset; no refusal after mutation, so not the same pattern.

No header change, no new command, no serialization/undo/realtime change: `ClipEdits` is a plain value copy made on the control path before checkpointing, and the saved-project format is untouched.

## Regression test (`tests/src/core/AudioClipLoopTest.cpp:352`)

`aRefusedLoopEditLeavesEditsUntouched()` calls `audioloop::withLoop()` directly:

- Seeds a valid loop (16,32) via `withLoop`, then sets `audioLoopOffset = 12345` and an unrelated field (`gain = 0.5f`), and snapshots the full `ClipEdits`.
- Past-the-end request (48,32, as in `refusalsAreTyped`) returns false with an error, and the edits still equal the snapshot including the offset.
- Negative-start request (-8,8) returns false with an error, and the edits still equal the snapshot including the offset.
- Controls: a valid loop (0,32) is accepted, zeroes the offset, and preserves `gain`; a clear (length 0) zeroes start/frames/offset and preserves `gain`.

No rendering, sleeps, wall-clock timing or threads. Pre-fix failure observed: `Actual (pastEnd.audioLoopOffset): 0, Expected (before.audioLoopOffset): 12345` at `tests/src/core/AudioClipLoopTest.cpp(364)`.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-327.r1/logs)

| step | command | EXIT |
|---|---|---|
| RED build (test only) | `cmake --build build --target AudioClipLoopTest -j4 > build-1.log 2>&1` | 0 |
| RED run | `ctest -R AudioClipLoopTest --output-on-failure > test-1-red.log 2>&1` (from `build/tests`) | 8 (new test fails: offset 0 vs 12345 at test.cpp:364) |
| GREEN build | `cmake --build build --target AudioClipLoopTest zene -j4 > build-2-green.log 2>&1` | 0 |
| GREEN run | `ctest -R AudioClipLoopTest --output-on-failure > test-2-green.log 2>&1` (from `build/tests`) | 0 |
| 4b revert | `git diff -- src/core/ClipAudioLoop.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b RED build | `cmake --build build --target AudioClipLoopTest -j4 > build-3-reverted.log 2>&1` | 0 |
| 4b RED run | `ctest -R AudioClipLoopTest --output-on-failure > test-3-reverted.log 2>&1` (from `build/tests`) | 8 (same failure at test.cpp:364) |
| 4b reapply | `git apply fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target AudioClipLoopTest zene -j4 > build-4-reapplied.log 2>&1` | 0 |
| 4b GREEN run | `ctest -R AudioClipLoopTest --output-on-failure > test-4-reapplied.log 2>&1` (from `build/tests`) | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > feature-check-1.log 2>&1` | 0, RESULT: PASS (all 8 rows PASS) |

## Self-check

- **Fails without the fix, passes with it.** RED (test only, before any product change): build EXIT=0, ctest EXIT=8, `aRefusedLoopEditLeavesEditsUntouched` failed with offset 0 vs 12345 (`test-1-red.log`). 4b revert: build EXIT=0, ctest EXIT=8, same failure (`test-3-reverted.log`). With the fix (initial and re-applied): build EXIT=0, ctest EXIT=0 (`test-2-green.log`, `test-4-reapplied.log`).
- **Deterministic.** No clocks, sleeps, races or rendering in the new test: it builds the existing fixed staircase clip via `buildSong(160)`, seeds fields directly, and compares returned `ClipEdits` values. No test skip was added.
- **Cause and completeness.** The cause was in-place mutation before validation in `withLoop()`. The fix stages into a temporary seeded from `*edits` and assigns only on success, matching `rotated()`'s shape while preserving unrelated caller fields. Every `withLoop` caller was checked by search: the sole production caller `setAudioLoop()` (`ControlCommandsClipEnvelope.cpp:211`) and the direct test callers; siblings `rotated()`/`rotationLoop()` and `withLandingLoop()` were inspected and already assign only on success / validate before mutating (see above). No declaration changed, so no header-dependent targets needed a rebuild beyond `zene` and the test, both rebuilt EXIT=0.
- **Collateral.** Success paths are byte-for-byte the old semantics (offset zeroed on accept/clear; clear zeroes start/frames), so accepted loops, clearing, and serialization (`Clip::saveState/loadClipEdits` untouched) behave as before; the whole `AudioClipLoopTest` family passed (EXIT=0), including loop persistence, rotation, refusal-kind and trimmed-window tests. The only behaviour change is the intended one: a refusal no longer mutates the caller's edits.
- **Realtime, undo, commands.** `withLoop()` runs on the control path only (from `setAudioLoop()`); the change adds one `ClipEdits` value copy there and nothing on any audio/render thread. No journal/checkpoint change: `setAudioLoop()` still checkpoints only after success, one honest undo step. No control command was added.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable (verdict FIXED; RED evidence above shows the bug present on this branch before the fix).

## Other findings

None.
