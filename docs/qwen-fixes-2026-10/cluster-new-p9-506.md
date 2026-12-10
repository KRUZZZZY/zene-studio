FIXED

# cluster new-p9-506 - Unvalidated project frame rates can overflow timecode conversion

## Finding
`src/core/VideoReference.cpp` (historical line 107; `timecode()` is at :150 today): the project loader
kept any `fps` text, and `timecode()` converted `ceil(fps)` to `int`, which is undefined behaviour for a
rate outside the integer range (e.g. `1e300`).

## Verdict: REAL
- Before this change `readAttachmentAttributes` stored `element.attribute("fps").toDouble()` unchecked
  (now `src/core/VideoReference.cpp:190`), and `timecode()` did
  `static_cast<int>(std::ceil(rate))` / `static_cast<int>(... * rate ...)` on it (`:156-157`).
- Reproduced (RED) on the unpatched product, from `$LOGS/test-1-red.log`:
  - `FAIL! : VideoTrackTest::wildFrameRatesDoNotOverflowTimecode() Compared values are not the same`
    `Actual (VideoReference::timecode(0.5, fps)): "00:00:00:00"` `Expected: "00:00:00:12"`
  - `FAIL! : VideoTrackTest::invalidSavedFrameRateIsNotUsed() 'loaded.fps == 0.0' returned FALSE. (fps '1e300' loaded as 1e+300)`
- After the fix:
  - `src/core/VideoReference.cpp:53-61`: `MaxFrameRate = 10000.0` and `knownFrameRate()` - a finite,
    positive rate no higher than the ceiling is kept; anything else is 0 (unknown).
  - `src/core/VideoReference.cpp:190`: loaded `fps` goes through `knownFrameRate()`, so a project can
    no longer store a rate no video can have.
  - `src/core/VideoReference.cpp:152-153`: `timecode()` uses the same check before any int conversion,
    so every caller is safe even when the rate does not come through the loader.

## Callers and siblings checked
- `VideoReference::timecode` callers: `src/gui/VideoWindow.cpp:117` (a clip's fps, from load or probe).
  The other fps arithmetic - `src/gui/VideoWindow.cpp:163` (`0.5 / fps`) and
  `src/core/VideoDecoder.cpp:182` (`1.0 / fps`) - only divides, so a non-finite rate yields 0/NaN, not
  undefined behaviour; the loader now never stores such a rate anyway.
- fps sources: project XML (`readAttachmentAttributes`, used for the legacy `<video>` element and for
  every `<clip>` child) and `VideoProbe` (`src/core/VideoDecoder.cpp:56`) fed into an attachment at
  `src/core/ControlCommandsVideo.cpp:169`. The probe path does not pass through the loader, which is
  why `timecode()` itself now guards the conversion.
- `video.render_frames` already validates its own `fps` against `(0, 240]`
  (`src/core/ControlCommandsVideoRender.cpp:59,85`); the attachment ceiling of 10000 is far above any
  real video rate, so it does not conflict with that contract.
- `timecode()` is also called with `fps` from the video window's test (`VideoTrackTestParts1.h:317`);
  normal rates are unchanged.

## Regression tests
In the existing family, `tests/src/core/VideoTrackTest.cpp` (slot declarations) and
`tests/src/core/VideoTrackTestParts1.h`:
- `wildFrameRatesDoNotOverflowTimecode()` (`:44-51`): `timecode(0.5, 1e300)` and
  `timecode(0.5, +inf)` must read as the unknown rate (`00:00:00:12`), and `timecode(0.5, 60.0)`
  must still be `00:00:00:30`.
- `invalidSavedFrameRateIsNotUsed()` (`:69-93`): loads `<video fps="1e300|inf|nan|-5">` and requires
  the stored rate to be 0 with a sane timecode, then requires a real `29.97` to load unchanged.

No skip was added. Both files were already registered (`tests/fork-sources.txt:844` and `:3177`), as
was `src/core/VideoReference.cpp` (`:2345`), so no registration file changed.

## Commands and exit codes
`LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-506.r1/logs`

Baseline before editing (target exists and the family was green):
```
cmake --build build --target VideoTrackTest -j4 > $LOGS/build-0-baseline.log 2>&1; echo EXIT=$?                  # EXIT=0
cd build/tests && ctest -R '^VideoTrackTest$' --output-on-failure > $LOGS/test-0-baseline.log 2>&1; echo EXIT=$?  # EXIT=0
```

RED (test added, product unchanged):
```
cmake --build build --target VideoTrackTest -j4 > $LOGS/build-1-red.log 2>&1; echo BUILD_EXIT=$?                    # BUILD_EXIT=0
cd build/tests && ctest -R '^VideoTrackTest$' --output-on-failure > $LOGS/test-1-red.log 2>&1; echo CTEST_EXIT=$?   # CTEST_EXIT=8
```

GREEN:
```
cmake --build build --target zene VideoTrackTest -j4 > $LOGS/build-2-green.log 2>&1; echo BUILD_EXIT=$?             # BUILD_EXIT=0
cd build/tests && ctest -R '^VideoTrackTest$' --output-on-failure > $LOGS/test-2-green.log 2>&1; echo CTEST_EXIT=$?  # CTEST_EXIT=0
cd build/tests && ctest -R '^VideoTrackTest$' -V > $LOGS/test-2-green-verbose.log 2>&1; echo CTEST_EXIT=$?           # CTEST_EXIT=0
```
`test-2-green-verbose.log`: `PASS : VideoTrackTest::wildFrameRatesDoNotOverflowTimecode()`,
`PASS : VideoTrackTest::invalidSavedFrameRateIsNotUsed()`.

Proof that the test catches the bug (step 4b):
```
git diff -- src/core/VideoReference.cpp > $LOGS/fix.patch; echo DIFF_EXIT=$?                                  # DIFF_EXIT=0
git apply -R $LOGS/fix.patch; echo REVERT_EXIT=$?                                                             # REVERT_EXIT=0
cmake --build build --target zene VideoTrackTest -j4 > $LOGS/build-3-reversed.log 2>&1; echo BUILD_EXIT=$?     # BUILD_EXIT=0
cd build/tests && ctest -R '^VideoTrackTest$' --output-on-failure > $LOGS/test-3-reversed.log 2>&1; echo CTEST_EXIT=$?  # CTEST_EXIT=8
git apply $LOGS/fix.patch; echo APPLY_EXIT=$?                                                                 # APPLY_EXIT=0
cmake --build build --target zene VideoTrackTest -j4 > $LOGS/build-4-reapplied.log 2>&1; echo BUILD_EXIT=$?    # BUILD_EXIT=0
cd build/tests && ctest -R '^VideoTrackTest$' --output-on-failure > $LOGS/test-4-reapplied.log 2>&1; echo CTEST_EXIT=$? # CTEST_EXIT=0
```

Gates:
```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-506 \
  > $LOGS/gate-feature-check.log 2>&1; echo GATE_EXIT=$?                                                      # GATE_EXIT=0
```
`RESULT: PASS` - all eight gates PASS; complexity and file-length say "no new item in your files".

Sibling video family (VideoReference commands and project round-trip):
```
cmake --build build --target VideoClipsTest -j4 > $LOGS/build-5-videoclips.log 2>&1; echo BUILD_EXIT=$?            # BUILD_EXIT=0
cd build/tests && ctest -R '^VideoClipsTest$' --output-on-failure > $LOGS/test-5-videoclips.log 2>&1; echo CTEST_EXIT=$?  # CTEST_EXIT=0
```

## Self-check
- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `CTEST_EXIT=8` (`$LOGS/test-3-reversed.log`, same two FAIL! lines as RED). Re-applied:
  `CTEST_EXIT=0` (`$LOGS/test-4-reapplied.log`). The first RED run, before any fix, was also
  `CTEST_EXIT=8` (`$LOGS/test-1-red.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values).**
  `timecode()` is a pure static function called with literal doubles (`1e300`, `+inf`, `60.0`), and the
  loader test injects an in-memory `QDomElement` with the attribute strings `1e300`, `inf`, `nan`,
  `-5`, `29.97`; a valid `duration` attribute keeps the loader from probing. No file, thread, timer or
  FFmpeg call is involved.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and
  stays consistent.** The cause was an unchecked double-to-int conversion of an untrusted rate; it is
  guarded at the conversion (`VideoReference.cpp:152-153`) and at the storage boundary
  (`:190`). Every fps source (project XML, decoder probe) and every fps consumer
  (`VideoWindow.cpp:117,163`, `VideoDecoder.cpp:182`, `ControlCommandsVideo.cpp:91,169`) is listed
  above; only the two int conversions in `timecode()` could be undefined, and both now use a bounded
  rate.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers that legitimately exceed it.** A valid saved rate is parsed to the
  same double and kept unchanged (the test pins `29.97`); rates of 0 or below already meant "unknown"
  to `timecode()` (it used 25), and still do. The 10000 ceiling is far above any real video rate and
  above `video.render_frames`' own `(0, 240]` limit, so no legitimate caller is rejected.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it.** Not applicable - the verdict is FIXED, reproduced above on the unpatched product.

## Files committed
- `src/core/VideoReference.cpp`
- `tests/src/core/VideoTrackTest.cpp`
- `tests/src/core/VideoTrackTestParts1.h`
- `docs/qwen-fixes-2026-10/cluster-new-p9-506.md` (this report)

## Other findings
- `VideoReference::timecode` still converts `seconds` to `long long` without a range check
  (`src/core/VideoReference.cpp:155`): non-finite or > `LLONG_MAX` seconds is the same class of
  undefined behaviour on the sibling argument. Song time is bounded in practice, so this cluster did
  not touch it; a follow-up should guard it the way the fps argument is guarded.
- A loaded `duration` is only checked for finiteness and `>= 0` (`src/core/VideoReference.cpp:192`), so
  `1e300` survives and reaches `endTick()` -> `TempoMap::tickAtSeconds` (`src/core/TempoMap.cpp:306`),
  whose double-to-`tick_t` narrowing is already a known separate issue (see
  `docs/qwen-fixes-2026-10/cluster-new-p16-308.md`). The existing family test
  `invalidSavedDurationIsReprobed` covers `-1`, `nan` and `inf` but not `1e300`.
