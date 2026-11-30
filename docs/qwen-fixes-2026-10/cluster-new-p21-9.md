FALSE-POSITIVE

# Cluster new-p21-9 — preview "resizes decoded data with mismatched std::min template types"

Finding (Luna patrol, BUG 2): `src/core/ControlCommandsBrowserMedia.cpp:247` was said to compare
`std::min(decoded->data.size(), PreviewSeconds * rate)` — `std::size_t` against `double` — so the
browser preview path cannot compile.

## Verdict: FALSE-POSITIVE

The quoted expression is not in the tree, and no revision of this branch ever held it uncast. Where
the resize existed, the second operand was already `static_cast<std::size_t>(PreviewSeconds * rate)`;
at HEAD the `std::min` is gone entirely because `preview()` asks `SampleDecoder::decodeLimited()` for
its window.

| Evidence | Where |
|---|---|
| `preview()` decodes its window directly; the file holds no `std::min` at all (fff grep in that one file: 0 exact matches) | `src/core/ControlCommandsBrowserMedia.cpp:252` — `std::optional<SampleDecoder::BoundedResult> decoded = SampleDecoder::decodeLimited(key, PreviewSeconds);` |
| the operand types the finding reasons about: `PreviewSeconds` is `double`, `rate` is `int` | `src/core/ControlCommandsBrowserMedia.cpp:85`, `:258` |
| the expression's introducing commit already casts — the mismatch never existed | `git show 3229ce3dbf:src/core/ControlCommandsBrowserMedia.cpp`, line 237: `decoded->data.resize(std::min(decoded->data.size(), static_cast<std::size_t>(PreviewSeconds * rate)));` |
| the last revision that carried the resize also casts | `git show 666bbd536e^:src/core/ControlCommandsBrowserMedia.cpp`, line 255: same text with the cast |
| no ref in this repository ever held the uncast text | `git log --all --oneline -S'std::min(decoded->data.size(), PreviewSeconds * rate)'` → no output, EXIT=0 |
| the sibling that resizes decoded audio casts too | `src/core/BrowserFeatures.cpp:127` — `std::min(decoded.data.size(), static_cast<std::size_t>(FeatureSeconds * rate))` |
| the finding's premise is true C++, but only for text that is not in this tree | control compile `mincheck.cpp`: EXIT=1, `error: no matching function for call to 'min(std::size_t&, double)'` |
| the translation unit compiles and links today | `build-1.log`: `[ 12%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsBrowserMedia.cpp.o`, `[100%] Built target zene`, EXIT=0 |
| the preview path is covered and green | `tests/src/core/BrowserPreviewWindowTest.cpp` (registered `tests/CMakeLists.txt:1161`), part of `test-2.log` 3/3 passed, EXIT=0 |

### Why FALSE-POSITIVE and not ALREADY-FIXED

Cluster 102's commit `666bbd536e` did remove the decode-then-resize from this function and replaced it
with `decodeLimited()`, so the line the finding points at no longer exists at all. But every revision
that had the resize (`237` at `3229ce3dbf`, `255` at `666bbd536e^`) already carried the cast, and a
`git log --all -S` for the uncast text finds nothing. Nothing was repaired later, because the reported
compile failure never occurred: the defect is in the quoted text, not in the code.

## Commands run (this session, worktree `.../kads-new-p21-9`)

| # | Command | EXIT |
|---|---|---|
| 1 | `git show 3229ce3dbf:src/core/ControlCommandsBrowserMedia.cpp \| nl -ba \| sed -n '236,248p'` | 0 |
| 2 | `git show 666bbd536e^:src/core/ControlCommandsBrowserMedia.cpp \| nl -ba \| sed -n '251,257p'` | 0 |
| 3 | `git log --all --oneline -S'std::min(decoded->data.size(), PreviewSeconds * rate)'` | 0 (no output) |
| 4 | `c++ -std=c++20 -fsyntax-only mincheck.cpp > mincheck.log 2>&1` (control, finding's text vs the code's text) | 1 |
| 5 | `touch src/core/ControlCommandsBrowserMedia.cpp && cmake --build build --target zene -j4 > logs/build-1.log 2>&1` | 0 |
| 6 | `cmake --build build --target BrowserPreviewWindowTest BrowserFeaturesWindowTest ControlBrowserCommandsTest -j4 > logs/build-2.log 2>&1` | 0 |
| 7 | `ctest -R Browser --output-on-failure > logs/test-1.log 2>&1` | 8 |
| 8 | `ctest -R 'BrowserPreviewWindowTest\|BrowserFeaturesWindowTest\|ControlBrowserCommandsTest' --output-on-failure > logs/test-2.log 2>&1` | 0 (3/3 passed) |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 (8 PASS rows) |

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-9.r1/logs`.

Note on row 7: that run reports all 13 `Browser*` tests as `Not Run` because this build tree had the
test executables unbuilt (`Unable to find executable: .../build/tests/BrowserDragUrlTest`); it is a
build-tree state, not a product failure. Row 6 built the three targets this verdict needs, and row 8
runs them green.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** No
  product file was changed, so there is nothing to revert — the worktree diff for this unit is the
  report alone. The line the finding names is already covered by `tests/src/core/BrowserPreviewWindowTest.cpp`
  (it asserts that `browser.preview` goes through `SampleDecoder::decodeLimited` via the decoder's
  `LMMS_TESTING` counters and would fail if the old decode-then-resize returned); it passed in row 8,
  EXIT=0. The stronger evidence for this particular finding is compilation: row 5 rebuilt exactly that
  translation unit and linked `zene`, EXIT=0, so the reported compile failure cannot be present.
- **The test is deterministic.** `BrowserPreviewWindowTest` uses `SampleDecoder`'s call counters with no
  clock, sleep or thread (its header comment says so; the command is synchronous). The only check I
  authored is the control compile in row 4, which is a pure syntax check of two expressions.
- **The fix is at the cause and complete: every caller and sibling checked.** There is no fix to make.
  I walked the two places that resize decoded audio: `ControlCommandsBrowserMedia.cpp:252` (the bounded
  decoder, no resize) and `BrowserFeatures.cpp:127` (resize, cast present). No live `std::min` in the
  tree mixes `std::size_t` with a `double`; the full `zene` target compiling in row 5 is the check.
- **No collateral damage.** No product file, test, gate or list file was touched; `git status` is clean
  apart from the report being committed. Old projects and saved data are unaffected because nothing
  they load changed.
- **FALSE-POSITIVE evidence.** `src/core/ControlCommandsBrowserMedia.cpp:252` (no `std::min`; the
  bounded decoder call), the same file at `3229ce3dbf:237` and `666bbd536e^:255` (the resize with the
  cast), `src/core/BrowserFeatures.cpp:127` (sibling with the cast), and row 3 (no ref ever had the
  uncast text).

## Other findings

- `tests/src/core/BrowserFeaturesWindowTest.cpp:101` contains a pre-existing `QSKIP("this libsndfile
  cannot write the format")`. It is not mine and I left it untouched; noting it because a skip in a
  test family I ran is worth a reviewer's eye.
- In this build tree the `Browser*` test executables are not built by target `zene`, so a bare
  `ctest -R Browser` reports 13 `Not Run` and exit 8 (row 7) until the individual targets are built.
