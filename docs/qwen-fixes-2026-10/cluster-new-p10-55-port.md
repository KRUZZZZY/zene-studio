FIXED

# Cluster new-p10-55-port: a copied reference clip's shifted position could wrap past the tick range

Luna's patrol finding: `reference.copy_clips` adds a clip's position and the group's shift as `int`, so placing a group near the timeline limit can overflow and a later clip's shifted position wraps and is clamped to zero. This is a port of the fix already developed on branch `bugs/qwen-new-p10-55` (`9f3280bdb2`), re-applied to this branch's base (`5c7b1d510f`).

## Verdict: REAL

- At the branch base (`5c7b1d510f`), the arithmetic was `src/core/ControlCommandsReference.cpp:149` and `:154`:

```cpp
const int shift = position < 0 ? 0 : position - clips.first().attribute(QStringLiteral("pos")).toInt();
...
copy.setAttribute(QStringLiteral("pos"), std::max(0, copy.attribute(QStringLiteral("pos")).toInt() + shift));
```

- `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`), so `pos + shift` is 32-bit signed arithmetic: overflowing it is undefined behaviour, and `std::max(0, wrapped)` then turns the wrap into a clip at tick 0.
- The source position is unbounded by this app's model. `copy_clips` reads project-file XML: `ReferenceProject::clipsOf` hands out the document's elements (`src/core/ReferenceProject.cpp:167`), `clipsJson` reads `pos` with `toInt()` (`src/core/ReferenceProject.cpp:66-78`), and `placeClips` writes the shifted attribute straight back before any model clamp. The schema bounds only the command's `position` argument, `0..MaxSongLength` (`src/core/ControlCommandsReference.cpp:309`; `MaxSongLength = 9999 * 192 = 1,919,808`, `include/Song.h:81`). A `pos` in a file another tool wrote or a hand edit is not bounded, and `SampleClip::loadSettings` applies it via `movePosition` (`src/core/SampleClip.cpp:1126`), whose clamp is only at the low end (`src/core/Clip.cpp:297`).
- Reproduced before the fix: with the product change reverted the new slot fails with three clips where one is expected - the two-clip group was copied and the far clip came back at tick 0 (`test-3-red-after-reverse.log`, ctest EXIT=8, `Actual 3 / Expected 1` at `ArrangingSpacerReferenceTest.cpp(314)`).

## The fix (smallest correct change at the cause)

`src/core/ControlCommandsReference.cpp`:

- `shiftOf` (`:149`) computes the shift in `qint64`.
- `shiftedTick` (`:156`) sums a clip's document position and the shift in `qint64`; `furthestTick` (`:162`) returns the furthest shifted tick of the group.
- `placeClips` (`:171`) takes the 64-bit shift and writes each shifted position as a 64-bit value, keeping the existing low-end clamp to 0 (`:178`).
- `copyClips` (`:198-208`) computes the shift and furthest tick, and refuses the copy with `ControlErrorKind::Refused` when the furthest shifted tick exceeds `std::numeric_limits<tick_t>::max()`, before `track->addJournalCheckPoint()` so nothing is copied and no undo step is taken. The message names the tick and the largest tick.

Why refuse rather than clamp: a position is a `tick_t`, so no legitimate caller can produce a shifted position above `INT_MAX`; the only inputs that reach the check are the ones that used to wrap. Clamping to `INT_MAX` would leave a clip at 2,147,483,647 ticks, making `Song::length()` and every view/render range absurd. This matches the sibling overflow fix for `clip.move` (`docs/qwen-fixes-2026-10/cluster-new-p10-30.md`), which refuses an end past the largest tick before capturing anything. Positions below 0 still clamp to 0 as before.

## Regression test

`tests/src/core/ArrangingSpacerReferenceTest.cpp`:

- `aCopyThatWouldReachPastTheLargestTickIsRefused` (`:290`), with fixture helper `writeFarApartReference` (`:533`) and constant `FarClipPosition = 2146000000` (`:74`). The fixture is written as project XML text because no model call this app offers puts a clip past `MaxSongLength`; the reference reader accepts the document's stated position.
- The slot drives the command surface (`reference.open`, `reference.copy_clips`, `control.undo`; `ControlRegistry::setReady(true)` in `initTestCase`) and asserts in order:
  1. normal path: copying clip 0 alone with `position = MaxSongLength` lands exactly at `MaxSongLength`;
  2. failure path: copying the whole group (second clip at `FarClipPosition`) is REFUSED with `ControlErrorKind::Refused`, the message names the largest tick, and the target track still holds only the one earlier clip - nothing was copied and nothing wrapped to 0;
  3. undo: one `control.undo` removes that earlier clip, proving the refusal consumed no undo step.
- Determinism: no timing, sleeps or threads - fixed XML fixture and constant positions, synchronous `ControlRegistry::invoke`.

Test matrix:

| path | coverage |
| --- | --- |
| normal path | first clip alone placed at `MaxSongLength`; existing `theReferenceCopiesTracksAndClips` copies a clip at 192 to 384 |
| failure path (the bug) | whole group crossing `INT_MAX` is refused before placement; track unchanged, no wrap to 0 |
| exhaustion | not applicable - the copy allocates no bounded resource; the check is arithmetic on the chosen clips |
| reconfiguration | `position` absent keeps `shift == 0`, so the check cannot trigger for an unshifted copy; negative shifted positions still clamp to 0 |
| audio thread | change is in the control-command handler, not process/render code; no allocation, lock, wait or logging added to an audio path |
| supported platform | plain C++20 (`std::numeric_limits`, `qint64`, `std::max`, `<algorithm>`, `<limits>`), no Qt-6-only API or POSIX path; test uses `QTemporaryDir` + `QFile` |

## Commands and exit codes (all run this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-55-port.r2/logs`

| Step | Command | Log | EXIT |
|---|---|---|---:|
| Build test before fix (test-only change) | `cmake --build build --target ArrangingSpacerReferenceTest -j4` | `build-1.log` | 0 |
| RED before fix | `cd build/tests && ctest -R ArrangingSpacerReferenceTest --output-on-failure` | `test-1-red.log` | 8 (FAIL: 15 passed, 1 failed, 1 pre-existing skip; Actual 3, Expected 1 at test line 314) |
| Build with fix | `cmake --build build --target zene ArrangingSpacerReferenceTest -j4` | `build-2.log` | 0 |
| GREEN with fix | `cd build/tests && ctest -R ArrangingSpacerReferenceTest --output-on-failure` | `test-2-green.log` | 0 (1/1 passed) |
| Step 4b diff | `git diff -- src/core/ControlCommandsReference.cpp > .../logs/fix.patch` | `fix.patch` | 0 |
| Step 4b reverse apply | `git apply -R .../logs/fix.patch` | `step4b-1-reverse.log` | 0 |
| Rebuild without fix | `cmake --build build --target zene ArrangingSpacerReferenceTest -j4` | `build-3-red-after-reverse.log` | 0 |
| RED after reverse | `cd build/tests && ctest -R ArrangingSpacerReferenceTest --output-on-failure` | `test-3-red-after-reverse.log` | 8 (FAIL: 15 passed, 1 failed, 1 pre-existing skip) |
| Step 4b reapply | `git apply .../logs/fix.patch` | `step4b-2-reapply.log` | 0 |
| Rebuild restored | `cmake --build build --target zene ArrangingSpacerReferenceTest -j4` | `build-4-green-after-reapply.log` | 0 |
| GREEN restored | `cd build/tests && ctest -R ArrangingSpacerReferenceTest --output-on-failure` | `test-4-green-after-reapply.log` | 0 (1/1 passed) |
| Reference test listing | `cd build/tests && ctest -N -R Reference` | `list-reference-tests.log` | 0 (only `ArrangingSpacerReferenceTest` is built in this tree; the other three Reference-named targets are not built here) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 (`RESULT: PASS`, all eight gates PASS) |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted: `git apply -R .../fix.patch` EXIT=0, rebuild `build-3-red-after-reverse.log` BUILD_EXIT=0, ctest `test-3-red-after-reverse.log` TEST_EXIT=8 (`Actual 3 / Expected 1` at `ArrangingSpacerReferenceTest.cpp(314)`). Restored: `git apply .../fix.patch` EXIT=0, rebuild `build-4-green-after-reapply.log` BUILD_EXIT=0, ctest `test-4-green-after-reapply.log` TEST_EXIT=0. Also the initial pre-fix run `test-1-red.log` EXIT=8 and post-fix `test-2-green.log` EXIT=0.
- **The test is deterministic.** No wall-clock timing, sleeps, threads or timers: fixed XML fixture (`writeFarApartReference`, positions 0 and `FarClipPosition = 2,146,000,000`) and synchronous `ControlRegistry::invoke`; `Engine::init(true)` and `ControlRegistry::setReady(true)` are the existing test seams.
- **The fix is at the cause and complete; every caller and sibling checked.** `placeClips` is static to `ControlCommandsReference.cpp` and has exactly one caller, `copyClips` in the same file - both updated together; no header changed. Sibling commands in the changed command file, checked one by one: `reference.copy_clips` is the fixed command (64-bit shift, refusal before checkpoint); `reference.open`, `reference.close` and `reference.get_state` only read/parse/open the reference and do no tick arithmetic; `reference.copy_tracks` copies clips at their own saved positions with no shift; `reference.copy_devices` edits a chain document and does no tick arithmetic. All remain consistent. `pasteAt` in `src/core/ControlCommandsRange.cpp:327` is the same arithmetic-overflow class but a different command family and is left untouched.
- **No collateral damage.** No save/load format, schema, description, snapshot or command list changed; old projects load exactly as before. Any position that fits today is placed exactly as before (first-clip normal path and existing `theReferenceCopiesTracksAndClips` pass). A copy with no `position` (shift 0) cannot trigger the check because every `pos` read with `toInt()` is at most `INT_MAX`. `zene` was rebuilt (`build-4-green-after-reapply.log` BUILD_EXIT=0).
- **Realtime and undo.** The changed code is a control-command handler, not audio process/render code; no allocation, lock, wait or logging was added to an audio path. The check runs before `target->addJournalCheckPoint()`, and the test proves the refusal consumed no undo step: one `control.undo` removes the earlier accepted clip. No control command was added.
- **Gates.** `feature_check.py` `gate-1.log` GATES_EXIT=0, `RESULT: PASS`; all eight gates PASS, including complexity and file-length (no new item in changed files).
- **Verdict.** FIXED, not ALREADY-FIXED/FALSE-POSITIVE: at `5c7b1d510f` the code still summed in `int` and the RED run shows the wrapped clip at 0.
- **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-55-port` -> `submit-check-1.log` EXIT=0, `RESULT: PASS - submit`; the sibling-command ASK is answered above for all six `reference.*` commands.

## Other findings (not fixed here)

- `src/core/ControlCommandsRange.cpp:327` (`pasteAt`) sums `tick_t` values in `tick_t` (`position + copied.offset`), where a clip near the largest tick inside a selected range can overflow the same way. Same class, different command family; proposed as a narrow follow-up unit rather than fixed here.
- Pre-existing and untouched: `theReferenceCopiesDevices` in the same test file QSKIPs because this build tree's test binary cannot find the `amplifier` plugin (`Plugin not found`). I added no skip.
