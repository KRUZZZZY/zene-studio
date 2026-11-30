FIXED

# Cluster new-p17-244: coarse waveform buckets now cover the frames they report

## The defect (REAL, with the code that shows it)

`src/core/BrowserPeakCache.cpp:63-82` (before this change) reduced the stored
peaks to the requested bucket count by splitting them **evenly by stored
index**:

```
begin = i * base.size() / buckets
end   = (i + 1) * base.size() / buckets
```

while `peaksFor()` reported `bucketFrames = ceil(frames / buckets)` at
`src/core/BrowserPeakCache.cpp:271`, documented as "Frames per answered bucket"
(`include/BrowserPeakCache.h:109`). The two partitions coincide only when the
frame count is a multiple of the bucket count.

The regression test's first case is the finding's own example. A five-frame
file is smaller than `BaseBuckets`, so `computeFor()` stores
`min(BaseBuckets, frames) == 5` peaks and `bucketOf(frame, 5, 5)`
(`src/core/BrowserPeakCache.cpp:107-111`) puts exactly one frame in each: the
stored peaks *are* the frames. Asked for two buckets the answer reports
`bucketFrames == 3`, i.e. bucket 0 = frames 0-2 and bucket 1 = frames 3-4, but
the even split aggregated stored indices 0-1 (frames 0-1) into bucket 0 and
2-4 into bucket 1. The fixture's only peak is at frame 2, so it landed in
bucket 1 - a bucket the report says covers frames 3-4. Observed on the unfixed
tree (`test-4.log`, `EXIT=8`):

```
FAIL!  : BrowserCatalogTest::coarseBucketsCoverTheFramesTheyReport() 'bucketCarriesBurst(answer, 0)' returned FALSE. (frame 2 is one of the frames 0-2 the answer reports for bucket 0, so its peak belongs to bucket 0)
Totals: 14 passed, 1 failed, 0 skipped, 0 blacklisted, 364ms
```

## The fix

`aggregatePeaks()` now aggregates the stored peaks that carry the frames of
each reported span (`src/core/BrowserPeakCache.cpp:72-103`): bucket `i` covers
frames `[i*bucketFrames, (i+1)*bucketFrames)` clipped to the file, and its
stored range is `[first*stored/frames, last*stored/frames]` - the same
partition `bucketOf()` used to store the frames. `peaksFor()` computes the span
once and hands the same number to the answer and to the aggregation
(`src/core/BrowserPeakCache.cpp:291-300`), so the report and the data cannot
drift apart again. The reported value itself does not change, so
`bucket_frames` keeps the meaning every other consumer already sees; the header
now spells the span contract out (`include/BrowserPeakCache.h:109-113`).

Two consequences of the reported ceiling span are intended and documented in
the function's comment:

* a span that begins past the last frame covers no frame of the file, so its
  bucket is silence - the same `{0, 0}` `peaksFromBounds()` gives a bucket no
  frame landed in;
* for a file longer than `BaseBuckets`, where one stored peak holds more than
  one frame (`frames/BaseBuckets` frames), a span boundary that falls inside a
  stored peak gives that peak to both neighbours. A bucket can be one stored
  peak *wider*, but a frame in the bucket is never dropped. The test's third
  case is in that regime (2050 frames, 2048 stored peaks, 3 buckets of 684).

## Callers and siblings checked

* `BrowserPeakCache::peaksFor()` is the only caller of `aggregatePeaks()`
  (`src/core/BrowserPeakCache.cpp:300`).
* `browser.peaks` (`src/core/ControlCommandsBrowser.cpp:207`) reports
  `bucket_frames` from the same `Answer` field (`:222`): the number is
  unchanged, and `ControlBrowserCommandsTest` passes.
* `browser.thumbnail` (`src/core/ControlCommandsBrowserMedia.cpp:142`) draws
  the peaks by index (`:100-113`) and never maps a frame through
  `bucketFrames`; `LibraryBrowserTest` (thumbnail image size, refusals) passes.
* `WaveformPreview` (`src/gui/shell/WaveformPreview.cpp:96-127,162-163`)
  paints the peaks by index too. It includes the changed header, so it was
  rebuilt (`build-9.log`, `build-16.log`) and its GUI test
  `BackgroundTasksGuiTest` passes (`test-17.log`).
* `browser.peaks_start` / `PeakJobs` (`src/core/PeakJobs.cpp:86`) use
  `computeFor()` / `isCurrent()` / `adopt()`, none of which this change touches;
  `PeakJobsTest` passes.
* The storage side, `bucketOf()` and `accumulatePeaks()`
  (`src/core/BrowserPeakCache.cpp:105-150`), is unchanged; the aggregation now
  reads the very partition they write.

## Test matrix

| path | case | where | result |
|---|---|---|---|
| normal (divisible) | 2048 frames at 32 and 16 buckets keep their exact bucket and `bucketFrames` | `BrowserCatalogTest::peaksLandInTheRightBucket`, `::theCacheHitsAndIsInvalidated` | PASS (unchanged) |
| failure (non-divisible, small) | 5 frames at 2 buckets: the frame-2 peak is in bucket 0 (frames 0-2), bucket 1 silent | `::coarseBucketsCoverTheFramesTheyReport` | FAIL before the fix, PASS after |
| exhaustion / empty span | 5 frames at 4 buckets: frame 2 in bucket 1, bucket 3's span starts at frame 6 and is silence | same slot | FAIL before the fix, PASS after |
| wider type (long file) | 2050 frames, 3 buckets of 684: frame 683 stays in bucket 0 | same slot | FAIL before the fix, PASS after |
| cache / reconfiguration | second request is a hit and a coarser request is aggregated from the same entry | `::theCacheHitsAndIsInvalidated` | PASS (unchanged) |
| refusals | unreadable file, missing file, directory, short read, null error out | `::peaksAreRefusedForNonAudio`, `::peaksSurviveANullErrorOutput`, `::peaksAreRefusedWhenTheFileIsShorterThanItsHeader` | PASS (unchanged) |
| audio thread | no change: `BrowserPeakCache` is UI-thread/worker-thread only (`include/BrowserPeakCache.h:28-32`); the diff adds no allocation, lock, wait or log to any render path | — | by inspection |
| platforms | integer arithmetic and `std::clamp`/`std::min`/`std::max` only; no Qt-6-only API, no POSIX path, no `std::filesystem` | — | hosted CI covers Qt 5.15/MSVC; not run here |

## Commands and exit codes

All logs are under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-244.r1/logs/`. Every build
and test line below was run in this session and its exit code read back from
the command that produced it.

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target BrowserCatalogTest -j4` (baseline) | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R '^BrowserCatalogTest$' --output-on-failure` (baseline) | 0 | `test-2.log` |
| 3 | `cmake --build build --target BrowserCatalogTest -j4` (test added, product code unchanged) | 0 | `build-3.log` |
| 4 | `ctest -R '^BrowserCatalogTest$'` (RED) | **8** | `test-4.log` |
| 5 | `cmake --build build --target BrowserCatalogTest -j4` (fix applied) | 0 | `build-5.log` |
| 6 | `ctest -R '^BrowserCatalogTest$'` (GREEN) | 0 | `test-6.log` |
| — | (helper corrected to be burst-sign agnostic; case 3 then passed) | — | `test-8.log` |
| 7 | `cmake --build build --target zene BrowserCatalogTest BrowserCatalogQueryTest BrowserTempoKeyTest ControlBrowserCommandsTest LibraryBrowserTest PeakJobsTest BrowserPreviewWindowTest BrowserFeaturesWindowTest BrowserTempoKeyGuiTest BrowserProjectMediaTest BrowserTagMenuTest BrowserDragUrlTest BrowserCollectionStoreWriteTest BrowserIndexStoreWriteTest -j4` | 0 | `build-9.log` |
| 8 | `ctest -R 'Browser\|PeakJobs' --output-on-failure` (family) | **8** | `test-10.log` |

`test-10.log` is 13 of 14 passed: `BrowserCatalogQueryTest` fails on the tag
store (`theQueryMatchesNameTagAndMetadata`, `categoryNarrowsTheQueryAndEmptyMeansAny`).
It fails identically with the fix reverted (row 11 below), so it is
pre-existing, not collateral; see Other findings.

### 4b proof: the test fails without the product change and passes with it

| # | command | EXIT | log |
|---|---|---|---|
| 9 | `git diff -- src/core/BrowserPeakCache.cpp include/BrowserPeakCache.h > .../logs/fix.patch` | 0 (`DIFF_EXIT=0`) | `fix.patch` (96 lines) |
| 10 | `git apply -R .../logs/fix.patch` | 0 (`REVERSE_EXIT=0`) | — |
| 11 | `cmake --build build --target BrowserCatalogTest BrowserCatalogQueryTest -j4` then `ctest -R '^(BrowserCatalogTest\|BrowserCatalogQueryTest)$' --output-on-failure` | build 0, ctest **8** | `build-12-red.log`, `test-13-red.log` |
| 12 | `git apply .../logs/fix.patch` | 0 (`RESTORE_EXIT=0`) | — |
| 13 | `cmake --build build --target BrowserCatalogTest -j4` then `ctest -R '^BrowserCatalogTest$'` | build 0, ctest 0 | `build-14-restored.log`, `test-15-restored.log` |

Row 11 is the RED the procedure asks for, on the tree where only the test
changed: `BrowserCatalogTest` fails on the same assertion as `test-4.log`
(`'bucketCarriesBurst(answer, 0)' returned FALSE`), and
`BrowserCatalogQueryTest` fails with exactly the two tag-store failures it
shows with the fix applied. Row 13 is the restored GREEN (1/1 passed).

| # | command | EXIT | log |
|---|---|---|---|
| 14 | `cmake --build build --target zene BackgroundTasksGuiTest -j4` | 0 | `build-16.log` |
| 15 | `ctest -R '^(BackgroundTasksGuiTest\|BrowserCatalogTest\|ControlBrowserCommandsTest\|PeakJobsTest\|LibraryBrowserTest)$' --output-on-failure` | 0 (5/5) | `test-17.log` |
| 16 | `cmake --build build --target BrowserCatalogTest -j4` (comment-only test edit) | 0 | `build-19.log` |
| 17 | `ctest -R '^BrowserCatalogTest$'` | 0 (1/1) | `test-20.log` |

## Gates

`FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3
~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-21-feature-check.log 2>&1`
exited **0** (`EXIT=0` appended to the log by the same command line; an earlier
identical run before this report existed is `gate-18-feature-check.log`):

```
feature-check kads-new-p17-244 (base 34b5e30a2, 4 changed files; logs in .../logs/feature-check)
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

The three source files are already fork-NEW entries in
`tests/fork-sources.txt` (`include/BrowserPeakCache.h:1082`,
`src/core/BrowserPeakCache.cpp:1708`, `tests/src/core/BrowserCatalogTest.cpp:2812`),
so no registration list changes. The complexity row is green because the new
helpers (`bucketCarriesBurst`, `bucketIsSilent`) and the changed function are
within CCN 10; the file-length row because
`tests/src/core/BrowserCatalogTest.cpp` stays well under 500 code lines.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with
   it.** RED: rows 9-11 - `git apply -R` of `fix.patch` exited 0, the rebuild
   exited 0, `ctest -R '^(BrowserCatalogTest|BrowserCatalogQueryTest)$'`
   exited **8** with
   `BrowserCatalogTest::coarseBucketsCoverTheFramesTheyReport() 'bucketCarriesBurst(answer, 0)' returned FALSE`
   (`test-13-red.log`). The first RED, before the fix existed at all, was
   `test-4.log` EXIT=8 on the same assertion. GREEN: rows 12-13 -
   `git apply fix.patch` exited 0, rebuild 0, `ctest -R '^BrowserCatalogTest$'`
   exited **0** (1/1 passed, `test-15-restored.log`); row 6 (`test-8.log`) is
   the same result from the first green run.
2. **Deterministic: no timing, sleeps or races.** The test writes three fixed
   RIFF/WAVE fixtures (`BrowserTestSupport.h::writeWave`) into a
   `QTemporaryDir` and calls `BrowserPeakCache::peaksFor()` directly: 5 frames,
   channels 1, one burst frame at frame 2; the same file at 4 buckets; then
   2050 frames with the burst at frame 683. The peak cache is synchronous for
   these calls (ms-level file reads, no worker), so no thread, timer or clock
   is involved and the assertions are exact integers and float comparisons
   with a 0.001 tolerance. No `QSKIP`, `QEXPECT_FAIL` or other skip in the new
   code.
3. **Fix at the cause and complete.** The cause was two partitions of the same
   data: the stored peaks split by index in `aggregatePeaks()` against the
   frame-aligned span reported by `peaksFor()`. The fix makes the aggregation
   read the reported span (`src/core/BrowserPeakCache.cpp:72-103,291-300`), and
   the single span value is now computed once, so no caller can observe the two
   disagreeing. `peaksFor()` is the only caller; `browser.peaks`,
   `browser.thumbnail`, `WaveformPreview`, `PeakJobs` were read and either do
   not use `bucketFrames` or read it unchanged; their tests pass (rows 8, 13,
   15).
4. **No collateral damage.** Old project/save data does not carry peak caches
   (the cache is memory-only: `BrowserPeakCache` has no save path), so nothing
   on disk changes. The value of `bucket_frames` is unchanged; only the peaks
   an answer carries change, and only when `frames % buckets != 0`. Divisible
   requests are bit-identical to before: the new stored range
   `[i*frames/buckets*stored/frames, ...]` reduces to the old even split when
   `frames` is a multiple of `buckets` (`::peaksLandInTheRightBucket` and
   `::theCacheHitsAndIsInvalidated` assert exactly those cases and pass). No
   limit or check was added, so no other caller is newly refused. Cache hits,
   invalidations and refusals are exercised unchanged by the existing slots
   that pass in the same binary.
5. **ALREADY-FIXED / FALSE-POSITIVE: not applicable.** The verdict is FIXED:
   the RED runs above fail on the unfixed tree and pass on the fixed one.

## Other findings

* `BrowserCatalogQueryTest` fails on this machine, in this session, with and
  without the fix: `theQueryMatchesNameTagAndMetadata` (a tag filter matched 0
  files) and `categoryNarrowsTheQueryAndEmptyMeansAny`
  (`store.setCategory(...)` returned FALSE with no reason). Both are tag-store
  paths the peak cache never touches; the failing lines are
  `tests/src/core/BrowserCatalogQueryTest.cpp:142,146,180-181`. The test never
  calls `BrowserTagStore::instance().openAt()` in `initTestCase` (`:80-88`),
  so it saves through `browserTagStorePath()`
  (`src/core/BrowserCatalog.cpp:563-568`), the configured working directory.
  `docs/qwen-fixes-2026-10/cluster-new-p15-2.md:58` recorded the same
  non-isolation. Not fixed here: it is outside this cluster's scope.
* Tail spans can be empty when a request is finer than the file allows (for
  example 5 frames at 4 buckets, or 3000 frames at 2048 buckets: the ceiling
  span covers more frames than the file has). Those buckets are reported as
  silence, which the header now states. That is the honest reading of the
  reported span, and it is asserted in the exhaustion case above; the old code
  hid it by mis-aligning the peaks instead.
