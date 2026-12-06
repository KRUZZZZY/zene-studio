FIXED

# cluster new-p15-281: Bounce WAV access can fail for Unicode paths on Windows

new-p15-281: FIXED

## Decision: REAL (Windows)

- `src/core/BounceInPlace.cpp:533` (`openTrimWindow`, used by `BounceInPlace::trimWav`) and `:617`
  (`BounceInPlace::wavFrameCount`) opened the WAV with `sf_open(path.toLocal8Bit().constData(), SFM_READ, ...)`
  (line numbers before the fix).
- Qt 6 docs, `QString::toLocal8Bit()`: "On Unix systems this is equivalent to toUtf8() ... On Windows the system's
  current code page is used. If this string contains any characters that cannot be encoded in the local 8-bit
  encoding, the returned byte array is undefined." So on Windows a render or staged WAV whose path holds a character
  outside the ANSI code page (for example a non-ASCII user directory) cannot be opened by libsndfile, although Qt
  wrote it fine. `trimWav` then fails the bounce, and `wavFrameCount` reports -1 to `renderTracks`
  (`BounceInPlace.cpp:241`), `MixerBusFreeze.cpp:138` and `ControlCommandsRenderRealtime.cpp:309`.
- On Linux with Qt 6 the conversion is UTF-8, so the defect cannot occur naturally on this box (see the test seam below).

## Fix (at the cause)

`src/core/BounceInPlace.cpp`: a new anonymous-namespace helper, `openSoundFileForReading(QFile&, SF_INFO*)`, opens
the file through Qt and hands libsndfile the descriptor with `sf_open_fd(file.handle(), SFM_READ, info, SF_FALSE)`.
libsndfile never sees a narrowed path. Both read sites use it:
- `openTrimWindow` now takes the `QFile&`. `trimWav` owns `QFile sourceFile(source)`, which is declared before
  `in` and outlives it: `sf_close(in)` runs first, then the QFile closes the descriptor (`SF_FALSE`).
- `wavFrameCount` opens a local QFile the same way.

The codebase already uses this pattern: upstream `src/core/SampleDecoder.cpp:141` and `:279`,
`src/core/LibraryCellAudio.cpp:418`, and the write side of the same feature (`writeTrimmed`, which uses
`sf_open_fd(staged.handle(), SFM_WRITE, ...)` on a QSaveFile). The sibling write path already used a descriptor, so
the file is now consistent. Function signatures in `include/BounceInPlace.h` are unchanged; `openTrimWindow` is
cpp-local. Behaviour outside the bug does not change: the same SF_INFO is filled, and the same error strings and -1
are returned when the file cannot be opened. None of this code runs on the audio thread (offline render
post-processing), and no command, undo or saved data is touched.

## Regression test

`tests/src/core/BounceInPlaceTest.cpp`, slot `framesAndTrimOpenAPathOutsideAnyCodePage`. It writes the fixture WAV
under `render-Ωμέγα-日本語-ü.wav` (no single Windows ANSI code page covers Greek and Japanese together). It then
checks that `wavFrameCount(src) == 2048`, that `trimWav(src, "trimmed-Ωμέγα-日本語.wav", 512, 1024)` succeeds with
1024 frames, and that `wavFrameCount(target) == 1024`.
- On Windows (hosted MSVC CI) the real narrow API is exercised.
- On Linux, where toLocal8Bit is UTF-8, a test seam stands in for the Windows narrow-path API. The test executable
  defines `extern "C" sf_open`, which ELF symbol interposition puts in front of the shared libsndfile's. While the
  RAII guard `NarrowPathLikeWindows` is armed (only around the calls under test, not the fixture write), it refuses
  any name with a non-ASCII byte, as CreateFileA does with a '?'-mangled name. Otherwise it forwards with
  `dlsym(RTLD_NEXT, "sf_open")`. Everything is deterministic: no timing or threads.

An earlier candidate, a path with an embedded NUL, was discarded because it was not a discriminator. It failed both
with and without the fix (`test-3-red.log` and `test-4-green.log`, both `Actual (wavFrameCount(cut)): 2048`), since
QFile also cuts the name there.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-281.r1/logs)

| Log | Command | EXIT |
|---|---|---|
| build-5.log | `cmake --build build --target zene BounceInPlaceTest -j4` (fix applied) | 0 |
| test-5-green.log | `cd build/tests && ctest -R BounceInPlace --output-on-failure` | 0 (100% tests passed out of 1) |
| — | `git diff -- src/core/BounceInPlace.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| build-6.log | rebuild without the fix | 0 |
| test-6-red.log | `ctest -R BounceInPlaceTest --output-on-failure` (RED) | 8: `FAIL! framesAndTrimOpenAPathOutsideAnyCodePage() Actual (BounceInPlace::wavFrameCount(src)): -1 Expected (kFixtureFrames): 2048`, Totals 11 passed, 1 failed |
| — | `git apply logs/fix.patch` | 0 |
| build-7.log | rebuild with the fix | 0 |
| test-7-green.log | `ctest -R BounceInPlaceTest --output-on-failure` (GREEN) | 0 (100% tests passed out of 1) |
| build-8.log / test-8-green.log | final rebuild and `ctest -R BounceInPlace` after a non-Linux-only test tweak | 0 / 0 |

After the RED/GREEN runs, only comments changed: the helper's doc comment in `BounceInPlace.cpp` was reworded to drop
an inaccurate NUL claim. There was no code change. The final verification after the commit is listed in the
Self-check.

## Gates

- `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` gave EXIT=1 (`gates-1.log`, `gates-2.log`)
  with no table. The script died at `feature_check.py:60`, where `base_listings` runs
  `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` because no cached baseline exists for this base.
  The session guard refused it: `bunny-guard: '... checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane`
  (exit 97). I did not work around the guard, so that combined step is **BLOCKED**.
- I ran the same gate commands the script runs directly in the worktree instead:
  - `bash tests/fork-sources-gate.sh`: EXIT 0
  - `bash tests/all-sources-reproduce.sh`: EXIT 0
  - `bash tests/no-upstream-regression-gate.sh`: EXIT 0
  - `tests/scripted/check-namespace`: EXIT 0
  - `bash tests/no-tautology-gate.sh`: EXIT 0
  - `python3 tests/doc-figures-gate.py`: EXIT 0
  - `bash tests/file-length-gate.sh --check`: EXIT 0, "PASS (check mode: no regressions; baseline not written)".
    `BounceInPlace.cpp` was already over 500 lines before this change. The test file is at 466 lines, under 500.
  - `bash tests/complexity-gate.sh --check`: EXIT 2, "complexity-gate: lizard is not installed". This gate is
    **unverified**. By inspection, the new functions are well under CCN 10: `openSoundFileForReading` has CCN 2, the
    test `sf_open` interposer has CCN 4, and the guard's constructor and destructor have CCN 1.

## Self-check

- Verdict backed by evidence: yes. The code lines and the Qt doc quote are above, and the RED/GREEN logs are listed.
- Test fails without the fix and passes with it: yes, `test-6-red.log` EXIT 8 and `test-7-green.log` EXIT 0.
- Every caller and sibling: both libsndfile read sites in `BounceInPlace.cpp` are fixed, and the write side already
  used a descriptor. Callers of `wavFrameCount` (`BounceInPlace.cpp:241`, `MixerBusFreeze.cpp:138`,
  `ControlCommandsRenderRealtime.cpp:309`) and of `trimWav` (`BounceInPlace.cpp:412`) keep the same contract.
  `ControlCommandsProject.cpp:184` has its own `wavFrameCount`, which reads through `readWavInfo`/QFileInfo rather
  than libsndfile.
- Registration: `tests/upstream-modifications.txt` has a new reason line for `src/core/BounceInPlace.cpp` and ends
  with a newline. There are no new product files.
- Realtime, undo and commands: not touched.
- Platforms: the helper uses only Qt5/Qt6-common API (`QFile::open`, `QFile::handle`). The test seam compiles only
  under `__linux__`. Elsewhere the guard is a no-op, and on Windows the real narrow API is what the test exercises.
  MSVC and macOS builds were not run here (**unverified**).
- **? The regression test fails with the product change reverted and passes with it:** yes.
  `git apply -R logs/fix.patch` gave EXIT 0, and `ctest -R BounceInPlaceTest` then gave EXIT 8 (`test-6-red.log`,
  failing only `framesAndTrimOpenAPathOutsideAnyCodePage`, with `wavFrameCount(src)` returning -1 instead of 2048).
  `git apply logs/fix.patch` gave EXIT 0, and the same ctest then gave EXIT 0 (`test-7-green.log`).
- **? Deterministic:** yes. The test has no wall-clock timing, sleeps, threads or races. The seam is the
  Linux-only `extern "C" sf_open` interposer, armed by the RAII guard `NarrowPathLikeWindows` around the calls under
  test. The injected values are the non-ASCII file names `render-Ωμέγα-日本語-ü.wav` and `trimmed-Ωμέγα-日本語.wav`
  and the fixed 2048-frame fixture.
- **? Fix at the cause and complete:** the cause is the narrowed path handed to libsndfile. Both libsndfile read sites
  in `BounceInPlace.cpp` now pass a Qt-opened descriptor, and the write sibling (`writeTrimmed`) already did. The
  callers listed above keep their contract: same return values, same error strings. Other files that have the same
  pattern are listed under Other findings and are out of this cluster's scope.
- **? No collateral damage:** no project or saved-data format is touched, and no limit or check was added. A path
  that opened before still opens, because QFile opens the same name. Only the handoff to libsndfile changed. All 12
  `BounceInPlaceTest` cases pass (`test-9-final.log`).
- **? ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable; the verdict is FIXED.
- **Final verification after commit c01e76f82f** (run by DeepSeek; its sandbox could not write the log folder, so the
  logs were written to its own tmp dir and copied into the log folder):
  - `cmake --build build --target zene BounceInPlaceTest -j4`: EXIT 0 (`build-9.log`)
  - `ctest -R BounceInPlace --output-on-failure`: EXIT 0, 100% tests passed out of 1 (`test-9-final.log`)
  - `tests/fork-sources-gate.sh`: EXIT 0
  - `tests/no-upstream-regression-gate.sh`: EXIT 0
  - `tests/all-sources-reproduce.sh`: EXIT 0
- **Completion check:** `python3 .../submit_check.py <worktree> new-p15-281` gave EXIT 1 (`submit-check-1.log`). Every
  row passes except `FAIL gates (feature_check.py)`. That FAIL comes from the guard refusal described under Gates
  (`feature_check.py:60`, baseline `git checkout --detach` refused with exit 97). It is not a gate finding, and I
  cannot clear it from this lane without working around the guard. Every individual gate the script wraps passes,
  except complexity, which cannot run here because lizard is not installed.

## Other findings (not fixed here)

The same `toLocal8Bit()` / `QFile::encodeName()` path handoff to libsndfile exists elsewhere. On Windows,
`QFile::encodeName` is also the ANSI code page. Locations:
- `src/core/BrowserMetadata.cpp:150`
- `src/core/BrowserPeakCache.cpp:164`
- `src/core/ClipConsolidate.cpp:152`
- `src/core/ControlCommandsMeterFile.cpp:215`
- `src/core/ControlCommandsRenderRealtime.cpp:152`
- `src/core/ControlStemSource.cpp:67`
- `src/core/MasteringJob.cpp:71`

## Delegation

- Sonnet (2 starts): wrote the first test pair and its RED run, then reworked the test into the Linux narrow-path
  seam and ran the full RED/GREEN cycle with the fix reverted and restored.
- Haiku (2 starts): ran GREEN, the first 4b proof (which exposed that the NUL test was not a discriminator) and the
  gate script, then ran the final build, test and each individual gate.
- DeepSeek: final post-commit build and test verification.
- Me: the diagnosis, the fix design and edit, review of the diffs and logs, the report and the commit.
