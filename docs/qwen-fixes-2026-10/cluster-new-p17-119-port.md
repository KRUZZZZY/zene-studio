FIXED

Cluster: new-p17-119-port — "Port: ONNX uses a non-standard math constant"

## Verdict evidence

REAL on this branch. The optional in-process ONNX stem backend built its Hann
window from the non-standard macro `M_PI`:

- Before: `src/core/OnnxRuntimeStemSeparator.cpp:307` (pre-fix line):
  `0.5f * std::cos(2.0f * static_cast<float>(M_PI) * ...)` — no `<numbers>`
  include anywhere in the file.
- `M_PI` is not defined by standard C or C++: POSIX/glibc expose it only
  behind `_GNU_SOURCE`/`_DEFAULT_SOURCE`, and MSVC only behind
  `_USE_MATH_DEFINES` before `<cmath>` (`/Zc:cmath` removes it entirely).
  The backend therefore failed to compile on such toolchains even though the
  optional ONNX backend is a supported build configuration
  (`LMMS_HAVE_ONNXRUNTIME` is defined in this build's `build/lmmsconfig.h`).
- The same fix exists on another lane as commit `d41a84ebf1`
  ("fix(stems): new-p17-119 use std::numbers::pi_v<float> in the ONNX Hann
  window"), but `git merge-base --is-ancestor d41a84ebf1 HEAD` printed
  `ANCESTOR_NO` (EXIT=0), so it is not on this branch — this job ports it.

Sibling check: the test helper `makeSineMix` in the same test file also used
`float(M_PI)` (pre-fix `tests/src/core/OnnxRuntimeStemSeparatorTest.cpp:56-57`);
converted to `std::numbers::pi_v<float>` so the regression test's own sine mix
does not depend on the non-standard macro either. No other `M_PI` use exists in
`src/core/OnnxRuntimeStemSeparator.cpp` (fff grep after the fix shows matches
only in the test's comments/assert strings and in unrelated 3rd-party code).

## Fix

- `src/core/OnnxRuntimeStemSeparator.cpp:34`: added `#include <numbers>`.
- `src/core/OnnxRuntimeStemSeparator.cpp:308`: Hann window now uses
  `2.0f * std::numbers::pi_v<float>` instead of
  `2.0f * static_cast<float>(M_PI)`.
- `tests/src/core/OnnxRuntimeStemSeparatorTest.cpp`: adds `<bit>`, `<cstdint>`,
  `<numbers>`, `<QCoreApplication>`, `<QFile>`; `makeSineMix` uses
  `std::numbers::pi_v<float>` (:61-62); adds `readSource` helper (:72-80) and
  two slots `testWindowUsesTheStandardPiConstant` (:425-435) and
  `testStandardPiIsTheSameFloatAsTheLegacyConstant` (:440-446).

The constant is value-identical: `testStandardPiIsTheSameFloatAsTheLegacyConstant`
pins `std::bit_cast<std::uint32_t>(std::numbers::pi_v<float>)` equal to
`static_cast<float>(3.141592653589793238462643383279502884)`, so the window,
overlap-add and every stem are bit-identical to before — no saved-data or
behaviour change. No audio-thread code is touched (the window is built once
per `separate()` call off the audio thread), no control commands added, no
undo involvement.

Registration: no new files. `src/core/OnnxRuntimeStemSeparator.cpp` is already
in `tests/fork-sources.txt:2254`; `tests/src/core/OnnxRuntimeStemSeparatorTest.cpp`
is already in `tests/upstream-modifications.txt:5242`. Both list files end
with a newline (checked this session). No registration edit needed.

## Regression test (RED / GREEN, step 4b)

The constant swap is compile-time/portability-only, so no runtime value test
can distinguish `M_PI` from `std::numbers::pi_v<float>` on glibc (same float).
The regression test therefore reads the backend translation unit and asserts
it names no `M_PI`, includes `<numbers>`, and uses `std::numbers::pi_v<float>`
(`testWindowUsesTheStandardPiConstant`); the companion test pins bit-identity
of the value.

Commands and EXIT codes (all build/test output in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-119-port.r2/logs`):

- RED (test added, product untouched):
  `cmake --build build --target OnnxRuntimeStemSeparatorTest -j4 > .../logs/build-1.log 2>&1` — EXIT=0
  `ctest -R OnnxRuntimeStemSeparatorTest --output-on-failure > .../logs/test-1.log 2>&1` (from `build/tests`) — EXIT=8
  Output: `FAIL! : OnnxRuntimeStemSeparatorTest::testWindowUsesTheStandardPiConstant() '!source.contains(QStringLiteral("M_PI"))' returned FALSE. (the ONNX backend still names the non-standard M_PI macro)`; 18 passed, 1 failed.
- GREEN (product fixed):
  `cmake --build build --target OnnxRuntimeStemSeparatorTest zene -j4 > .../logs/build-2.log 2>&1` — EXIT=0
  `ctest -R OnnxRuntimeStemSeparatorTest --output-on-failure > .../logs/test-2.log 2>&1` — EXIT=0 (1/1 passed)
- Step 4b (product-only revert/re-apply):
  `git diff -- src/core/OnnxRuntimeStemSeparator.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` — REVERT_EXIT=0
  rebuild (`build-4b-red2.log`) — BUILD_EXIT=0; test (`test-4b-red2.log`) — TEST_EXIT=8 (same FAIL);
  `git apply .../logs/fix.patch` — APPLY_EXIT=0; rebuild (`build-4b-green.log`) — BUILD_EXIT=0;
  test (`test-4b-green.log`) — TEST_EXIT=0.
  (One earlier 4b attempt built from the wrong directory and exited 1 before
  running anything — `build-4b-red.log` shows `.../build/tests/build is not a
  directory`; it was rerun correctly as `build-4b-red2.log` with BUILD_EXIT=0.)
- Stem family: first `ctest -R "Stem"` run showed 13 "Not Run" (binaries never
  built in this tree) — EXIT=8. After building those targets
  (`build-stem-family.log`, EXIT=0), `ctest -R "Stem"` — EXIT=0, 18/18 passed
  (`test-stem-family2.log`).

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check.log 2>&1` — EXIT=0:

```
feature-check kads-new-p17-119-port (base b0a1ed68b, 2 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

`submit_check.py <worktree> new-p17-119-port` (EXIT=0, `submit-check-1.log`):
all lines PASS (commits on the branch; working tree clean; report present;
tests added or changed — `tests/src/core/OnnxRuntimeStemSeparatorTest.cpp`;
gates PASS). Its five ASK items, answered with evidence:

1. *Regression test FAILS without the product change and PASSES with it.*
   Yes. RED before the fix: `test-1.log` EXIT=8, `testWindowUsesTheStandardPiConstant`
   FAIL ("the ONNX backend still names the non-standard M_PI macro"), 18 passed
   / 1 failed. Step 4b product-only revert: rebuild EXIT=0 (`build-4b-red2.log`),
   test EXIT=8 (`test-4b-red2.log`, same FAIL). Re-apply: rebuild EXIT=0
   (`build-4b-green.log`), test EXIT=0 (`test-4b-green.log`, 1/1 passed).
2. *Deterministic: no wall-clock timing, sleeps or races.*
   Yes. The new test reads a source file and compares strings
   (`src/core/OnnxRuntimeStemSeparator.cpp` via `readSource`, test lines
   425-435), and the companion pins the constant bits
   (lines 440-446). No sleeps, no timestamps, no threads are involved; the only
   ordering dependency is the source file's content, which is exactly the
   defect (the non-standard macro name). No seam is needed because the defect
   is a compile-time portability property, invisible to any runtime path on
   glibc (same float value).
3. *Fix at the cause and complete: every caller and sibling checked.*
   Yes. The only `M_PI` in the product backend was the Hann-window line
   (pre-fix `:307`); it is now `std::numbers::pi_v<float>` (`:308`) with
   `#include <numbers>` (`:34`). The sibling in the same area — the test's
   `makeSineMix` sine mix (pre-fix test `:56-57`) — was converted too (now
   `:61-62`), so the test does not itself depend on the macro. fff grep for
   `M_PI` in `src/core/OnnxRuntimeStemSeparator.cpp` after the fix returns no
   product match (only the test's own assertion strings/comments). Unrelated
   3rd-party `M_PI` uses (CMT, jack2, Carla) are out of scope for this finding
   and untouched.
4. *No collateral damage: old projects/saved data, no new limit.*
   Yes. `testStandardPiIsTheSameFloatAsTheLegacyConstant` proves
   `std::numbers::pi_v<float>` is bit-identical to the old
   `static_cast<float>(M_PI)` value, so window coefficients, overlap-add and
   every written stem are unchanged; nothing persisted changes. No limit or
   check was added. The full Stem family (18 tests) passes with the fix
   (`test-stem-family2.log`, EXIT=0), and `zene` rebuilds (EXIT=0,
   `build-2.log` / `build-4b-green.log`). No audio-thread code, control
   commands or undo paths are touched.
5. *ALREADY-FIXED / FALSE-POSITIVE evidence.*
   Not applicable — verdict is FIXED (real defect, see "Verdict evidence"
   above). For completeness: the identical fix existed on another lane
   (`d41a84ebf1`) but is not an ancestor of this branch's HEAD
   (`git merge-base --is-ancestor d41a84ebf1 HEAD` → `ANCESTOR_NO`), so it was
   ported here rather than claimed already-fixed.

## Other findings

- None. Unrelated `M_PI` uses remain in 3rd-party code
  (`plugins/LadspaEffect/cmt`, `src/3rdparty/jack2`, Carla native plugins);
  those are not part of this finding and were left untouched.
