FALSE-POSITIVE

# cluster new-p10-479-port: "Port: Invalid AAF rationals can produce invalid envelope points"

new-p10-479-port: FALSE-POSITIVE

This is the port of the accepted cluster `new-p10-479` (`bugs/qwen-new-p10-479`, commits
`fa2a7322bc`, `6a6d2ace6c` and `4514f156da`; none is an ancestor of this branch -
`git merge-base --is-ancestor 6a6d2ace6c HEAD` exited 1). The finding says a zero-denominator
automation-time rational is turned into NaN by LibAAF, that `std::clamp` does not remove the NaN, and
that the NaN then reaches `std::lround` in the builder (`src/core/AafImportBuild.cpp:92`) and becomes
an invalid envelope tick. The first step does not happen: LibAAF's own `aafRationalToDouble` maps a
zero denominator to **0**, and `aafRational_t` holds two `int32_t`, so the conversion cannot produce
NaN or an infinity for any input. `ratio()` (`src/core/AafImportRead.cpp:76-79`) is that macro
unchanged, so no non-finite value ever enters the model and the builder never sees one. **No product
code changed** in this port either: `src/core/AafImportRead.cpp` is identical between the accepted
branch and this line (`git diff --stat HEAD 6a6d2ace6c -- src/core/AafImportRead.cpp` is empty); the
newer line's differences in `AafImportBuild.cpp` and `AafImportModel.cpp` are the unrelated overflow
fixes for `new-p15-241`.

## Evidence (file:line, read this session)

1. `src/core/AafImportRead.cpp:76-79` is LibAAF's macro unchanged:

   ```
   double ratio(const aafRational_t& value)
   {
       return aafRationalToDouble(value);
   }
   ```

2. The header this build compiles against,
   `/home/kruzzzzy/.local/zene-deps/root/usr/include/libaaf/AAFCore.h:681-682`, defines:

   ```
   #define aafRationalToDouble( r ) \
       (( (r).denominator == 0 ) ? 0 : ((double)(r).numerator/(r).denominator))
   ```

   A zero denominator reads as the double 0. The operands are `int32_t`
   (`.../libaaf/AAFTypes.h:128-133`: `int32_t numerator; int32_t denominator;`), and the quotient of
   two int32 values with a non-zero divisor is finite (|value| <= 2^31), so neither NaN nor +/-inf
   can come out of it. The finding's "LibAAF converts [it] to NaN" is the false premise.

3. This is the header the built object actually uses: it is the only `libaaf.h` on the machine
   (`/usr/include/libaaf.h` does not exist), and `build/compile_commands.json` for
   `src/core/AafImportRead.cpp` carries `-DZENE_HAVE_LIBAAF` and
   `-isystem /home/kruzzzzy/.local/zene-deps/root/usr/include`. Log `01-evidence.log`.

4. Therefore `std::clamp` never receives an unorderable value:
   `src/core/AafImportRead.cpp:193-195` takes `linear = std::max(ratio(value[index]), 1e-6)` and
   stores `std::clamp(ratio(time[index]), 0.0, 1.0)`, which lands in [0, 1] for every finite input.
   `db` is finite too: `gainLinearToDb` (`src/core/ClipEdits.cpp:96-100`) returns -1000 for a
   non-positive gain and `20*log10` of a finite positive float otherwise, and the clamp holds it to
   [-60, 24].

5. The builder's `std::lround` (`src/core/AafImportBuild.cpp:92`) multiplies that fraction by
   `lengthTicks`, which `buildClip` keeps in [1, MaxSongLength]
   (`src/core/AafImportBuild.cpp:125-133`), so the product is finite and in range and the `int` cast
   is exact. The model's own contract for the field is the same (`include/AafImport.h:108-113`:
   "where it is as a fraction (0..1) of the clip's length").

6. The other time conversions on this path are guarded as well:
   `aafFramesFromEditUnits` returns 0 unless all three rates are positive
   (`src/core/AafImportModel.cpp:110-115`), `aafTicksFromFrames` rejects non-positive rates
   (`src/core/AafImportModel.cpp:117-128`), and the model's `sampleRate` is never 0 because
   `readComposition` keeps `AafDefaultSampleRate` (48000) for a missing or non-positive rate
   (`src/core/AafImportRead.cpp:319-320`).

## What changed in the port

The accepted fix is ported as-is (its own executable plus its registrations); no product code:

- `tests/src/core/AafImportRationalTest.cpp` (125 lines): the characterization test
  `aZeroDenominatorRationalReachesTheModelAsZeroNotNaN`. It pins LibAAF's conversion through the
  product's own `ratio()` (`{7, 0}` and `{0, 0}` are 0.0; int32 extremes stay finite), and drives the
  real `readEnvelope()` through the include seam (same as `AafImportTest.cpp:63-71`) with a
  zero-denominator automation time and gain. It asserts both model points are finite, inside the
  model's 0..1 fraction and -60..+24 dB ranges, and read as `at = 0.0`, `gainDb = -60` (the floor)
  rather than NaN, while the sound second point is untouched (`at = 1.0`, `gainDb = 0`). A build
  without `<libaaf.h>` compiles no reader and asserts `!aafImportAvailable()` instead of skipping.
- `tests/CMakeLists.txt`: registers `src/core/AafImportRationalTest.cpp` next to the other AAF tests
  (a separate executable so `AafImportTest.cpp` stays inside the new-file cap).
- `tests/fork-sources.txt` and `tests/all-sources.txt`: register the new fork-NEW test source.
- `docs/qwen-fixes-2026-10/cluster-new-p10-479-port.md`: this report.

No skip was added anywhere.

## Test matrix (procedure step 3)

| path | what was run | result |
| --- | --- | --- |
| normal | `ctest -R '^(AafImportTest|AafImportOverflowTest|AafImportRationalTest)$'` (reader on the real AAF fixture, builder, commands, save/load round trip, overflow tests) | 3/3 PASS, EXIT=0 (`13-test-aaf-core-family.log`) |
| failure (the finding) | `AafImportRationalTest`: zero-denominator time and gain rationals through `ratio()` / `readEnvelope()` | PASS on the real code (EXIT=0); FAIL (EXIT=1, actual nan) with the finding's NaN premise injected into `ratio()` (`06`/`07` logs) |
| exhaustion | not part of this finding; the envelope-thinning path (`src/core/AafImportRead.cpp:187-192`) is untouched | not exercised here |
| reconfiguration | none: no option, setting or command changed | not applicable |
| audio thread | no product code changed, so nothing new can allocate, lock, wait or log on the audio path | not applicable |
| platforms | the case sits behind `#if __has_include(<libaaf.h>)`; no Qt-6-only API, no POSIX path arithmetic, `unsigned` casts for the enum flags | built and run here with GCC 16 / Qt 6.12 |

## Commands and EXIT codes

Log folder `L=/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-479-port.r2/logs`; worktree
`W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-479-port`.
Every command below was run from `$W` unless marked `build/tests`.

| # | command (output to `$L/<log>`) | EXIT | log / result |
| --- | --- | --- | --- |
| 1 | evidence dump: `AAFCore.h:674-692`, `AAFTypes.h:126-136`, `ls /usr/include/libaaf.h`, registration ranges | 0 | `01-evidence.log` |
| 2 | `cmake --build build --target zene -j4` (re-runs CMake so the new test target exists) | 0 | `02-build-zene-reconfigure.log` |
| 3 | `cmake --build build --target AafImportRationalTest -j4` | 0 | `03-build-AafImportRationalTest.log` |
| 4 | `cd build/tests && ctest -R '^AafImportRationalTest$' --output-on-failure` | 0 | `04-test-AafImportRational-green.log` (1/1 passed) |
| 5 | `./build/tests/AafImportRationalTest` | 0 | `05-test-rational-direct-green.log` (3 passed, 0 failed, 0 skipped, 0ms) |
| 6 | probe patch: `ratio()` temporarily returns `std::nan("")` for a zero denominator; `git diff -- src/core/AafImportRead.cpp > $L/probe-nan.patch` | 0 | `probe-nan.patch` |
| 7 | `cmake --build build --target AafImportRationalTest -j4` (probe applied) | 0 | `06-build-with-probe.log` |
| 8 | `./build/tests/AafImportRationalTest` (probe applied) | 1 | `07-test-with-probe-red.log` (`FAIL! ... Actual (ratio(aafRational_t{7, 0})): nan ... Expected (0.0): 0`, 1 failed) |
| 9 | `git apply -R $L/probe-nan.patch`; `git diff --stat -- src include plugins` | 0 / 0 | `08-restore-check.log` (empty product diff) |
| 10 | `cmake --build build --target AafImportRationalTest -j4` (restored) | 0 | `09-build-restored.log` |
| 11 | `./build/tests/AafImportRationalTest` | 0 | `10-test-rational-restored-green.log` (3 passed, 0 failed) |
| 12 | `cd build/tests && ctest -R '^AafImportRationalTest$' --output-on-failure` | 0 | `11-test-rational-ctest-green.log` (1/1 passed) |
| 13 | `cmake --build build --target AafImportTest AafImportOverflowTest -j4` | 0 | `12-build-aaf-siblings.log` |
| 14 | `cd build/tests && ctest -R '^(AafImportTest|AafImportOverflowTest|AafImportRationalTest)$' --output-on-failure` | 0 | `13-test-aaf-core-family.log` (3/3 passed) |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W` (before staging the new test: `git ls-files` did not derive the untracked file) | 1 | `14-feature-check.log` (fork-sources and all-sources-reproduce FAIL: untracked new path) |
| 16 | `git add tests/src/core/AafImportRationalTest.cpp tests/CMakeLists.txt tests/fork-sources.txt tests/all-sources.txt` | 0 | staged for the recipe's `git ls-files` |
| 17 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W` | 0 | `15-feature-check-2.log` (`RESULT: PASS`, 8/8 rows PASS) |
| 18 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $W new-p10-479-port` | 0 | `16-submit_check.log` (`RESULT: PASS - submit`, all six mechanical checks PASS) |

Run 15 is not a product failure: `tests/all-sources.txt` is derived from `git ls-files` in its own
header recipe, so an untracked new test file is not yet derivable. Staging the explicit paths made
the recipe reproduce and all eight gate rows pass in run 17. No manifest was hand-edited to bypass a
gate and no gate limit or baseline was changed.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  There is no product change to revert: the verdict is FALSE-POSITIVE. I proved the ported test is
  not vacuous the other way round: with the finding's premise injected into `ratio()` (uncommitted
  probe patch `probe-nan.patch`, `git diff` EXIT=0), `AafImportRationalTest` fails `EXIT=1`
  (`07-test-with-probe-red.log`, `Actual (ratio(aafRational_t{7, 0})): nan`); after
  `git apply -R probe-nan.patch` (EXIT=0, empty product diff in `08-restore-check.log`) and rebuild
  (`09`, EXIT=0) it passes `EXIT=0` (`10`, `11`, `13` logs).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses).** It injects values directly: two `aafRational_t` arrays and one `aafiAudioGain`
  struct handed to the reader's own `readEnvelope()`, reached through the include seam
  (`tests/src/core/AafImportRationalTest.cpp:51-63`, the same pattern `AafImportTest.cpp` uses). No
  file is read, no thread is started, no timer is waited on; the run takes 0-1 ms.
- **The fix is at the cause and complete: every caller and sibling checked.** There is no fix to
  place. Envelope times and gains come only from `ratio()` (the sole `aafRationalToDouble` use in the
  worktree is `src/core/AafImportRead.cpp:78`), and the other conversions on the path are guarded
  (`aafFramesFromEditUnits` and `aafTicksFromFrames` in `AafImportModel.cpp`, `gainLinearToDb` in
  `ClipEdits.cpp`, `readComposition`'s sample-rate default in `AafImportRead.cpp`). Both ends of the
  finding - `readEnvelope` in the reader and `editsFor`/`buildClip` in the builder - were read in
  full on this line.
- **No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it.** No product file, header,
  project format or saved data changed; the commit is one test file, its registrations, and this
  report. `AafImportTest` (reader on the real fixture, builder, one-undo-step import and the
  save/load round trip) still passes in the family run (`13`, 3/3 passed), and the new case adds no
  limit or check to any product path.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** `libaaf/AAFCore.h:681-682` (zero denominator -> 0),
  `libaaf/AAFTypes.h:128-133` (two `int32_t` operands, so no NaN/inf is representable),
  `src/core/AafImportRead.cpp:76-79` (the product uses that macro unchanged),
  `src/core/AafImportRead.cpp:193-195` (the value is clamped into [0, 1]),
  `src/core/AafImportBuild.cpp:92,125-133` (finite, in-range tick),
  `include/AafImport.h:108-113` (the model's documented 0..1 fraction). The dependency header is the
  one the build resolves (`01-evidence.log`).

## Other findings (not fixed here; separate defects)

1. `readEnvelope` reads `automation->value[index]` / `automation->time[index]` up to `pts_cnt - 1`
   (`src/core/AafImportRead.cpp:187-195`) and trusts `pts_cnt` to match the arrays LibAAF allocated.
   A malformed file whose `pts_cnt` overstates its arrays would read out of bounds - a count/array
   mismatch, not a non-finite value, and no input this session shows it.
2. `readEnvelope` stores `ratio(automation->time[index])` clamped to 0..1, but an AAF's gain-curve
   time is a position, not a fraction of the clip - the clamp keeps the value "valid" while the
   curve's shape may be wrong for a file whose times are not normalised. Changing it would change
   imported curve shapes, which is out of scope here.
