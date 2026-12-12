FALSE-POSITIVE

# gui-1211-session-dropped-loops-are-tempo-detected-3aa183147ae4: An undetected tempo takes the unstretched fallback

## Verdict evidence

The sweep expected an unconditional warp for a file the detector reported no tempo for. The product contract states the opposite: warping only ever uses a detected tempo, and an undetected tempo is reported, never guessed.

- `include/LoopImportWarp.h:32-33` — contract: "What could not be applied - no tempo or key detected ... is reported in `notes`, never guessed." (`follow_project` at `:26` says the clip leads "at its detected tempo".)
- `src/core/LoopImportWarp.cpp:50-52` — `if (!source->tempoFound)` early-returns with "no tempo was detected, so the clip keeps its source duration"; `setSourceTempo`/`WarpTempoMode::SourceTempo`/`PreservePitch` are set only on the success path at `:57-59`. The untouched default stretch (hence Re-Pitch checked in the sweep) is the pre-existing clip state this return leaves alone — not a warp applied wrongly.
- `src/core/LoopImportWarp.cpp:135-136` — `tempoFound` requires `found && isfinite(bpm) && bpm > 0`; with no detected tempo there is no source BPM to warp from, so any "follow" would have to invent one.
- `src/gui/ArrangerFileDrop.cpp:198-199` — the Auto-Warp tooltip: loops follow the project tempo "(their detected tempo and key are matched)" — detection-conditioned, not unconditional. Status text at `:100-103` (" No tempo or key detected." + " Kept unstretched.") is exactly what the sweep saw.
- `tests/src/core/LoopImportWarpTest.cpp:292-300` — `aLoopWithNothingToDetectStillImportsAndSaysWhatWasNotApplied` pins this behaviour: with `loop_mode=follow_project` on the no-tempo fixture it asserts `!tempo_followed`, non-empty notes and `rendersLinearly()`.
- `tests/src/core/LoopFixture.h:71-72` — the fixture is `steadyTone`: "A steady tone with no onset to measure a tempo from", the deterministic analogue of the sweep's undetected case.
- `src/core/ControlCommandsClipImportFile.cpp:194` — `clipLengthTicks` mirrors the same guard (`mode == FollowProject && loop.tempoFound`) for the preflight length check, keeping prediction and `applyTempo` in sync.
- `src/core/LoopImportWarp.cpp:191,213` — `saveLoopSource` writes `bpm` only when `tempoFound`; load re-derives `tempoFound` from a finite positive bpm. A guessed-BPM fallback would silently resurrect a tempo on old saves.

Siblings checked and consistent: `apply` gates on `analysed && followProject` (`src/core/LoopImportWarp.cpp:151`); Alt-drop flips `preferredMode()` per drop (`src/gui/ArrangerFileDrop.cpp:80-81`), and `tests/src/gui/LoopDropWarpTest.cpp:192` (`autoWarpOffKeepsTheLoopUnstretchedAndAltFlipsOneDrop`) already covers that comparison on a detectable loop — the sweep did not complete its Alt-drop. No product change is made; satisfying the sweep's expectation would require violating the Q050-093 never-guess contract and its pinned test.

## Commands run (EXIT codes from logs)

- `ctest -R 'LoopImportWarpTest|LoopDropWarpTest'` before building the test targets: EXIT=8 (test-1.log) — "Could not find executable ... Not Run"; binaries absent, so built first.
- `cmake --build build -j4 --target LoopImportWarpTest LoopDropWarpTest`: EXIT=0 (build-1.log).
- `ctest -R 'LoopImportWarpTest' --output-on-failure` (from build/tests): EXIT=0 (test-2.log) — 1/1 Passed.
- `./LoopImportWarpTest aLoopWithNothingToDetectStillImportsAndSaysWhatWasNotApplied -v2`: EXIT=0 (test-3.log) — the pin at LoopImportWarpTest.cpp:298-300 verified live (tempo_followed false, notes non-empty, rendersLinearly).
- `ctest -R 'LoopDropWarpTest' --output-on-failure`: EXIT=0 (test-4.log) — 1/1 Passed, including the Alt-flip case at LoopDropWarpTest.cpp:202.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`: EXIT=0 (feature-1.log) — all gates PASS.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1211-session-dropped-loops-are-tempo-detected-3aa183147ae4`: see Self-check below.

No product code changed, so there is no artificial RED/GREEN cycle: the pinned test passes on current code and would fail if an unconditional guessed warp were implemented (it asserts `!tempo_followed` + `rendersLinearly()`). Procedure step 4b (revert/reapply) does not apply to a no-change FALSE-POSITIVE verdict.

## Self-check

- FALSE-POSITIVE justified? Yes — contract at include/LoopImportWarp.h:32-33 ("never guessed"), early return at src/core/LoopImportWarp.cpp:50-52, and the pinned test at tests/src/core/LoopImportWarpTest.cpp:298-300 all show the observed behaviour is intended. The alternative (guessing a BPM) would also break saved-project meaning (src/core/LoopImportWarp.cpp:191,213) and the preflight guard (src/core/ControlCommandsClipImportFile.cpp:194).
- Regression test that fails without the fix? N/A for a no-change verdict; the existing pins (LoopImportWarpTest::aLoopWithNothingToDetectStillImportsAndSaysWhatWasNotApplied, LoopDropWarpTest::autoWarpOffKeepsTheLoopUnstretchedAndAltFlipsOneDrop) were run and pass (test-3.log, test-4.log), and they assert exactly the behaviour the sweep flagged as a defect.
- Old projects / collateral? No code change; nothing to regress.
- Realtime/undo/commands? Untouched; nothing new on the audio thread, undo stays one step, no new control commands.
- Registration/gates? No new files, no header changes. feature_check EXIT=0 (feature-1.log).
