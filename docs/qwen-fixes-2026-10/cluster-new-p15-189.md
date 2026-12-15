FIXED

# new-p15-189 - extreme warp/pitch settings overflow the baked output size

## Verdict evidence (REAL)
- `src/core/SessionAudioBake.cpp` (before): `stretched()` did `static_cast<std::size_t>(std::max(1.0, std::round(frames / speed)))` and `repitched()` did `static_cast<std::size_t>(std::ceil(frames / ratio)) + 8` with no range check. Converting a double outside size_t's range is undefined behaviour (or yields a huge `std::vector` length).
- Reachable: project load clamps `warpbpm` to (0, 4096] (`src/core/SessionModelPrivate.h:91-97`), so the finding's "load" path is bounded for warp - but the command path is not: `session.set_cell` -> `applySlotShape` (`src/core/ControlCommandsSession.cpp:214`) stores any number (schema `numberProperty()`, line 503), e.g. `warp_bpm` 1e300 gives speed ~1e-298. Also `transpose`/`detune` are unbounded ints on load (`src/core/SessionClip.cpp:229-230`), so `transpose=-12000` gives pitch ratio 2^-1000 and `frames/ratio` ~1e304; `transpose` large positive gives an infinite ratio.
- Caller: `variant()` (`src/core/SessionAudioCells.cpp:222-223`) already treats an empty bake as "play the file as it is", so a refusal is clean; `prepare()` has a `catch (...)`, but that does not cover the UB cast.

## Fix (`src/core/SessionAudioBake.cpp`)
`quotient()` (NaN for a non-finite / non-positive factor) and `boundedFrames()` (0 unless finite and <= 2^30 frames) are applied before every size_t cast in `stretched()` and `repitched()`; `bakeClip()` returns an empty vector when the stretch is refused. Rounding (`round` for stretch, `ceil` for repitch) is unchanged for sane inputs. No audio-thread code touched (the bake runs off-thread); no commands added.

## Regression test
`tests/src/core/SessionAudioCellPlaybackTest.cpp` `extremeSettingsAreRefusedNotOverflowed` (warp_bpm 1e300 through `bakeParamsFor`, speed 1e-300, pitch 2^-1000, infinite pitch -> empty; speed 0.5 still bakes 2000 frames). Uses `bakeClip`/`bakeParamsFor`, which exist on the base.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-189.r1/logs)
- `git diff -- src/core/SessionAudioBake.cpp > fix.patch; git apply -R fix.patch` EXIT=0 / EXIT=0
- RED build: `cmake --build build --target SessionAudioCellPlaybackTest -j4 > build-1.log` EXIT=0
- RED run: `cd build/tests && ctest -R SessionAudioCellPlaybackTest --output-on-failure > test-1.log` EXIT=8: `FAIL! extremeSettingsAreRefusedNotOverflowed() 'bakeClip(...).empty()' returned FALSE (SessionAudioCellPlaybackTest.cpp:297)`, 16 passed 1 failed
- `git apply fix.patch` EXIT=0
- GREEN build: `cmake --build build --target zene SessionAudioCellPlaybackTest -j4 > build-2.log` EXIT=0
- GREEN run: `ctest -R SessionAudioCellPlayback --output-on-failure > test-2.log` EXIT=0 (100% tests passed out of 1)
- Gates: `feature_check.py <worktree> > gates-1.log` EXIT=0, RESULT: PASS (all 8 gates).

## Self-check
- Test fails without the fix, passes with it: see RED EXIT=8 / GREEN EXIT=0 above.
- Registration: `SessionAudioBake.cpp` is already in tests/fork-sources.txt:2295; the test file already has a tests/upstream-modifications.txt entry (line 4969); no new files.
- Old projects load as before: no loader change; sane settings keep identical lengths (test asserts 2000 frames at speed 0.5; existing warp tests pass).
- Deterministic: the test calls pure functions with fixed injected BakeParams values; no timing, sleeps or threads.
- Callers/siblings: the only caller of `bakeClip` is `variant()` (SessionAudioCells.cpp:222), which already falls back to the original on an empty result; both size_t casts in the file (`stretched`, `repitched`) and the non-finite pitch case are covered.
- Limit hits no legitimate caller: 2^30 frames is ~6.2 hours at 48 kHz of output; larger bakes would need 8 GiB.
- Unverified: ctest family beyond `SessionAudioCellPlayback*` (only that one test matched); TSan not run (no new shared state; pure functions).

## Other findings
- `transpose`/`detune` are not range-checked on load or in `session.set_cell` (only the bake now refuses the extremes).

Delegation: Haiku ran the red/green builds and test runs (checked against logs and `git status`); I wrote the fix, test and report.
