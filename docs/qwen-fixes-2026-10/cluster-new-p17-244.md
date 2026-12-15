FIXED

# Cluster new-p17-244: waveform buckets cover the frames they report, and both renderers cover the whole file

Round 1 fixed the reported bucket/frame mismatch. The reviewer sent it back for a
regression that fix introduced in the two rendering paths; round 2 fixes that and keeps
the round-1 contract and its regression proof.

Logs for round 1: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-244.r1/logs/`.
Logs for this round: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-244.r2/logs/`.

## The finding is real (round 1)

`src/core/BrowserPeakCache.cpp:63-82` (before round 1) split the stored peaks evenly by
stored index, while `peaksFor()` reported `bucketFrames = ceil(frames / buckets)` at
`:271`. The two partitions agree only when the frame count is a multiple of the bucket
count.

Five frames at two buckets (the finding's own example, and the regression test's first
case): five frames are smaller than `BaseBuckets`, so `bucketOf()` stored one frame per
peak and the answer reports `bucketFrames == 3`, i.e. bucket 0 = frames 0-2 and bucket 1
= frames 3-4. The even split aggregated stored indices 0-1 (frames 0-1) into bucket 0, so
the fixture's only peak, at frame 2, landed in bucket 1 - a bucket the report says covers
frames 3-4. Observed red on the unfixed tree (`r1/test-4.log`, EXIT=8):

```
FAIL!  : BrowserCatalogTest::coarseBucketsCoverTheFramesTheyReport() 'bucketCarriesBurst(answer, 0)' returned FALSE. (frame 2 is one of the frames 0-2 the answer reports for bucket 0, so its peak belongs to bucket 0)
Totals: 14 passed, 1 failed, 0 skipped, 0 blacklisted, 364ms
```

### The round-1 fix, kept as it was

`aggregatePeaks()` aggregates the stored peaks that carry the frames of each reported
span (`src/core/BrowserPeakCache.cpp:61-103`): bucket i covers
`[i*bucketFrames, (i+1)*bucketFrames)` clipped to the file, and `peaksFor()` computes that
span once and hands the same value to the answer and to the aggregation (`:291-300`). The
reported `bucket_frames` did not change, and the header states the span contract
(`include/BrowserPeakCache.h:109-113`). `BrowserCatalogTest::coarseBucketsCoverTheFramesTheyReport`
is untouched by round 2 and still passes (`r2/test-19-green-final.log`, `r2/test-21-family-final.log`).

## Round 2: the reviewer's regression - empty trailing spans compressed both renderers

The answer is honest but it can end with spans that start past the last frame: for 513
frames at 512 buckets `bucket_frames` is 2, so only the first 257 buckets carry audio.
Both renderers gave one bucket one column, so they drew the file into the left half and a
false silent tail across the right half. Observed on the tree with only the round-2
product diff removed (`r2/test-17-red-final.log`, EXIT=8):

```
FAIL!  : WaveformWidthGuiTest::aThumbnailCoversTheWholeWidthOfANonDivisibleFile() Compared values are not the same
   Actual   (flat): 255
FAIL!  : WaveformWidthGuiTest::thePreviewCoversTheWholeWidthOfANonDivisibleFile() Compared values are not the same
   Actual   (flat): 256
```

The before/after pictures are `r2/logs/evidence-red/preview-513.png` (compressed, flat
right half) and `r2/logs/evidence/preview-513.png` (full width).

### The round-2 fix

The mapping rule now lives beside the contract it belongs to and both renderers use it:

* `browserPeakForFrameSpan(peaks, frames, bucketFrames, firstFrame, lastFrame)`
  (`include/BrowserPeakCache.h:75-86`, definition `src/core/BrowserPeakCache.cpp:175-194`)
  clamps the frame span into the file and merges the buckets whose spans carry it. Clamping
  matters: a span past the last frame is never read, and its bucket is never a column.
* `browser.thumbnail`: `drawWaveform()` now takes the answer and maps column x to the
  frames `[x*frames/width, (x+1)*frames/width)` of the file
  (`src/core/ControlCommandsBrowserMedia.cpp:104-128`).
* `WaveformPreview`: `readPeaks()` keeps the answer's `frames` and `bucket_frames`
  alongside the buckets (`src/gui/shell/WaveformPreview.cpp:112-137`,
  `include/WaveformPreview.h:71-77`), and `paintEvent()` maps each column to the file's
  frames the same way (`src/gui/shell/WaveformPreview.cpp:154-182`). No allocation was
  added to the paint path: the bucket list is filled when the answer is read.
* The thumbnail cache key carries a drawing revision
  (`src/core/ControlCommandsBrowserMedia.cpp:91-93`, `:95-102`), so a picture the old
  recipe cached is not served in place of the picture this build draws. The cache holds
  derived PNGs only; no project or save data is involved.

Nothing in `BrowserPeakCache`'s answer changed in round 2: `buckets`, `bucket_frames`,
`frames` and `peaks` are what round 1 reported, so the frame-span reporting the reviewer
asked to preserve is exactly the round-1 contract.

## Callers and siblings checked

* `drawWaveform()` has one caller, `browser.thumbnail` (`src/core/ControlCommandsBrowserMedia.cpp:161`);
  `LibraryBrowserTest` (picture size, the refusals, another name beside the source) passes.
* `WaveformPreview` is the only peaks consumer in the GUI (`src/gui/shell/BrowserPanel.cpp:121`
  creates it; `:291-297` sets its path from a selected row or tile). Its GUI test
  `BackgroundTasksGuiTest` (small file drawn at once, long file in the background, cancel,
  selection change) passes.
* The other `browser.peaks` consumer, `PeakJobs` / `browser.peaks_start`
  (`src/core/PeakJobs.cpp:86`), only tests cache currency; `PeakJobsTest` passes.
* `zene_control` reads `peaks` as a length (`tests/control-background-tasks.py:112-113`);
  `browser.peaks` still answers exactly `buckets` entries.
* `BrowserCatalogQueryTest` includes the changed header but no peak code; see Other findings.

## Test matrix

| path | case | where | result |
|---|---|---|---|
| normal (divisible) | 2048 frames at 32 and 16 buckets keep their exact bucket and `bucket_frames` | `BrowserCatalogTest::peaksLandInTheRightBucket`, `::theCacheHitsAndIsInvalidated` | PASS, unchanged |
| failure (non-divisible, cache) | 5 frames at 2 and 4 buckets, and 2050 frames at 3: the peak is in the bucket the report assigns to its frame | `BrowserCatalogTest::coarseBucketsCoverTheFramesTheyReport` (round 1) | PASS, unchanged |
| rendering, thumbnail | 513 frames at 512 columns: no column is left on a span past the end | `WaveformWidthGuiTest::aThumbnailCoversTheWholeWidthOfANonDivisibleFile` | FAIL before, PASS after |
| rendering, preview widget | same file in `WaveformPreview`: no column is flat | `WaveformWidthGuiTest::thePreviewCoversTheWholeWidthOfANonDivisibleFile` | FAIL before, PASS after |
| exhaustion / empty span | those trailing spans still carry silence and are asserted as such in the round-1 cache test | `BrowserCatalogTest::coarseBucketsCoverTheFramesTheyReport` | PASS |
| reconfiguration / cache | second thumbnail request from the cache, and a cached picture under the previous recipe is not reused | key revision at `ControlCommandsBrowserMedia.cpp:91-102`; cache hits covered by `LibraryBrowserTest` | PASS |
| refusals | unreadable, missing, directory, short read, null error out | `BrowserCatalogTest` (unchanged slots) | PASS |
| audio thread | untouched: `drawWaveform`/`paintEvent` are control/UI-thread code; the diff adds no lock, allocation or log to any render path | — | by inspection |
| platforms | integer arithmetic, `std::clamp/min/max`, `qEnvironmentVariable` (Qt 5.10+); no Qt-6-only API, no POSIX path | — | hosted CI covers Qt 5.15/MSVC; not run here |

## Commands and exit codes (this round)

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target zene WaveformWidthGuiTest ... -j4` (target not yet in the generated build system) | **2** | `build-1.log`: `No rule to make target 'WaveformWidthGuiTest'` |
| 2 | `cmake --build build --target rebuild_cache` | 0 | `build-2.log` |
| 3 | `cmake --build build --target zene WaveformWidthGuiTest BrowserCatalogTest ControlBrowserCommandsTest LibraryBrowserTest BackgroundTasksGuiTest PeakJobsTest -j4` | 0 | `build-3.log` |
| 4 | `ZENE_WAVEFORM_PROOF_DIR=<logs>/evidence ctest -R '^WaveformWidthGuiTest$' --output-on-failure` | 0 | `test-4.log` |
| 5 | `git diff -- include/BrowserPeakCache.h src/core/BrowserPeakCache.cpp src/core/ControlCommandsBrowserMedia.cpp include/WaveformPreview.h src/gui/shell/WaveformPreview.cpp > <logs>/fix.patch` | 0 | `fix.patch` (203 lines) |
| 6 | `git apply -R <logs>/fix.patch` | 0 (`REVERSE_EXIT=0`) | — |
| 7 | `cmake --build build --target zene WaveformWidthGuiTest -j4` (round-1 diff reversed) | 0 | `build-5-red.log` |
| 8 | `ctest -R '^WaveformWidthGuiTest$'` with the round-2 diff reversed | **8** | `test-6-red.log`, `test-8-red2.log` |
| 9 | `git apply <logs>/fix.patch` | 0 (`RESTORE_EXIT=0`) | — |
| 10 | `cmake --build build --target zene WaveformWidthGuiTest -j4` | 0 | `build-9-green.log` |
| 11 | `ctest -R '^WaveformWidthGuiTest$'` | 0 (1/1) | `test-10-green.log` |
| 12 | `cmake --build build --target LibraryBrowserTest BackgroundTasksGuiTest ControlBrowserCommandsTest BrowserCatalogTest BrowserCatalogQueryTest BrowserTempoKeyTest PeakJobsTest BrowserPreviewWindowTest BrowserFeaturesWindowTest BrowserTagMenuTest BrowserDragUrlTest BrowserCollectionStoreWriteTest BrowserIndexStoreWriteTest BrowserProjectMediaTest BrowserTempoKeyGuiTest -j4` | 0 | `build-11-family.log` |
| 13 | `ctest -R '^(WaveformWidthGuiTest\|Browser.*\|PeakJobsTest\|LibraryBrowserTest\|BackgroundTasksGuiTest\|ControlBrowserCommandsTest)$' --output-on-failure` | **8** (15/16) | `test-12-family.log` |

After the thumbnail cache-key revision was added, the whole red/green proof was re-run on
the final product diff, so the recorded pair matches the code that is committed:

| # | command | EXIT | log |
|---|---|---|---|
| 14 | `git diff -- <the five product files> > <logs>/fix.patch` | 0 (`DIFF_EXIT=0`) | `fix.patch` |
| 15 | `git apply -R <logs>/fix.patch` | 0 (`REVERSE_EXIT=0`) | — |
| 16 | `cmake --build build --target zene WaveformWidthGuiTest LibraryBrowserTest -j4` | 0 | `build-16-red-final.log` |
| 17 | `ctest -R '^WaveformWidthGuiTest$' --output-on-failure` | **8** | `test-17-red-final.log`: `flat` 255 (thumbnail) and 256 (preview) |
| 18 | `git apply <logs>/fix.patch` | 0 (`RESTORE_EXIT=0`) | — |
| 19 | `cmake --build build --target zene WaveformWidthGuiTest LibraryBrowserTest -j4` | 0 | `build-18-green-final.log` |
| 20 | `ctest -R '^(WaveformWidthGuiTest\|BrowserCatalogTest\|LibraryBrowserTest\|BackgroundTasksGuiTest\|ControlBrowserCommandsTest)$' --output-on-failure` | 0 (5/5) | `test-19-green-final.log` |
| 21 | `cmake --build build --target <the 15-test family> -j4` | 0 | `build-20-family-final.log` |
| 22 | `ctest -R '^(WaveformWidthGuiTest\|Browser.*\|PeakJobsTest\|LibraryBrowserTest\|BackgroundTasksGuiTest\|ControlBrowserCommandsTest)$' --output-on-failure` | **8** (15/16) | `test-21-family-final.log` |

Row 22's single failure is `BrowserCatalogQueryTest`, explained under Other findings; every
other test in the family passes, including the round-1 regression and both new ones.

## Gates

`FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3
~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-15-feature-check.log 2>&1`
exited **0** (`EXIT=0` appended by the same command line):

```
feature-check kads-new-p17-244 (base 34b5e30a2, 12 changed files; logs in .../logs/feature-check)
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

Two earlier runs were red (`gate-13`, `gate-14`): the new test file must be tracked and in
the recipe's own sorted position in BOTH manifests. It is now (`WcagContrastTest.cpp`
sorts after it under `LC_ALL=C`), and `fork-sources.log` reports `REPRODUCES`. The new
test source is registered in `tests/CMakeLists.txt:1667,4334`,
`tests/fork-sources.txt` and `tests/all-sources.txt`; its CCN is under 10 and the file is
under 500 code lines.

## Self-check

1. **The regression FAILS with the product change reverted and PASSES with it.** RED:
   rows 14-17 - `git apply -R` exited 0, the rebuild exited 0, and
   `ctest -R '^WaveformWidthGuiTest$'` exited **8** with `flat` 255 (thumbnail) and 256
   (preview) columns (`test-17-red-final.log`). GREEN: rows 18-20 - `git apply` exited 0,
   the rebuild exited 0, the same test exited **0** (5/5 in that run,
   `test-19-green-final.log`). The earlier pair (rows 5-11) is the same proof before the
   cache-key revision; the final pair is the one committed.
2. **Deterministic.** One fixture shape in a `QTemporaryDir`: 513 mono frames, every frame
   at full scale (`browserfixture::writeWave`, `tests/src/gui/WaveformWidthGuiTest.cpp:92-103`).
   No thread, timer, sleep or clock: the preview reads a 1 KB file synchronously
   (`WaveformPreview::setPath` takes the `SynchronousReadBytes` path), and the assertions
   are exact counts of flat columns over the rendered image (`:70-79`, `:139-188`). No
   `QSKIP`/`QEXPECT_FAIL` anywhere in the new file.
3. **Fix at the cause and complete.** The cause was a renderer treating the answer as
   "one bucket per column" while the answer's spans are ceiling-sized and may start past
   EOF. The rule now lives beside the contract (`browserPeakForFrameSpan`) and both
   renderers call it; `peaksFor()`'s answer, `bucket_frames` and the round-1 aggregation
   are untouched, so the reported spans stay correct. Callers: `drawWaveform` has one
   caller, `WaveformPreview` is the only GUI peaks consumer, and `browser.peaks` still
   answers `buckets` entries for `PeakJobs` and the Python client (see Callers and
   siblings).
4. **No collateral damage.** Nothing is stored in a project or a save file; the only
   derived data is the thumbnail PNG cache, whose key now carries a drawing revision so a
   stale picture is regenerated rather than shown. Divisible frame counts are bit-identical
   in both renderers (the spans tile the file, so column x still reads bucket x when the
   width equals the bucket count), and the round-1 cache test plus `LibraryBrowserTest`
   and `BackgroundTasksGuiTest` pass unchanged. No new limit or check was added, so no
   caller is newly refused.
5. **ALREADY-FIXED / FALSE-POSITIVE: not applicable.** The verdict is FIXED: the RED runs
   above fail on the unfixed tree and pass on the fixed one.

6. **Sibling commands in the command file I changed.** `src/core/ControlCommandsBrowserMedia.cpp`
   registers the whole `browser.*` media group, so the completion check lists its siblings.
   The fix is inside `drawWaveform()`, called only by `browser.thumbnail`; each sibling was
   read and is unaffected: `browser.thumbnail` is the fixed one; `browser.peaks` and
   `browser.peaks_start` answer the cache, whose span contract is untouched in round 2;
   `browser.preview`, `browser.preview_stop` and `browser.preview_output` decode and play
   audio and never read peaks; `browser.load` puts a file on a track in one undo step and is
   unchanged; `browser.browse`, `browser.query`, `browser.similar`, `browser.roots`,
   `browser.sources`, `browser.remember_source`, `browser.history`, `browser.history_go`,
   `browser.index_query`, `browser.index_status`, `browser.reindex`, `browser.tags`,
   `browser.categories`, `browser.category.set`, `browser.category.clear`,
   `browser.collections`, `browser.collection_save`, `browser.collection_run`,
   `browser.collection_remove` and `browser.save_clip` read or write metadata, the index,
   history, collections and clips, and touch no drawing code. `LibraryBrowserTest` and
   `ControlBrowserCommandsTest` exercise the group and pass (`test-19-green-final.log`,
   `test-21-family-final.log`).

The reviewer's four points:

* *Trailing empty buckets compressed the preview and thumbnails.* Fixed in both paths,
  with two new deterministic cases that count flat columns on the rendered image (513
  frames at 512 buckets). Before/after PNGs: `evidence-red/` and `evidence/`.
* *BrowserCatalogQueryTest failed in two tag-store cases.* Pre-existing and unrelated:
  see Other findings for the measured cause; it fails identically with the product diff
  reverted (round 1's `test-13-red.log`) and applied (`test-21-family-final.log`).
* *Untracked `Testing/Temporary` files remained.* They were not present when this round
  started or after it: `git status --porcelain` printed nothing before the first edit and
  is empty again after the commit. They are ctest's own artifacts of a run started
  outside `build/tests`; nothing in this change writes there.
* *The proof log directory was read-only for the review.* The round-2 directory
  (`new-p17-244.r2/logs`) was writable for every command above; `proof.json` and the two
  evidence PNGs are in it.

## Other findings

* `BrowserCatalogQueryTest::theQueryMatchesNameTagAndMetadata` and
  `::categoryNarrowsTheQueryAndEmptyMeansAny` fail on this machine with and without this
  change. Cause, measured: the test never opens the tag store at a temporary path
  (`tests/src/core/BrowserCatalogQueryTest.cpp:80-88`), so `BrowserTagStore::add` /
  `setCategory` save through `browserTagStorePath()` = `ConfigManager`'s working directory
  (`src/core/BrowserCatalog.cpp:563-568`), and `~/Documents/Zene Studio` does not exist in
  this environment (`ls`: "No such file or directory"), so the save fails and the tag is
  never there. Not fixed here: it is test isolation outside this cluster's scope (the
  sibling report `docs/qwen-fixes-2026-10/cluster-new-p15-2.md:58` recorded the same
  non-isolation).
* `WaveformPreview` keeps the bucket list twice (`m_peaks` for the public `peaks()`
  accessor, `m_buckets` for painting). That is deliberate: converting inside `paintEvent`
  would allocate once per repaint.
* `paintedRows()` counts text pixels as painted; only the bottom-right duration label is
  affected and the threshold is half the widget's height.
