ALREADY-FIXED

# Cluster new-p17-272: wide thumbnails and short files already stretch across the width

The finding (historical line 134) says `browser.thumbnail` passes the image width
straight to `peaksFor()` as the bucket count, that `browser.peaks` clamps to
`BrowserPeakCache::BaseBuckets` while the thumbnail path does not, and that a
thumbnail wider than the peak answer would leave part of the image blank.

On this branch the literal finding cannot occur, and the behaviour the scoping
brief re-derived from it (a short file, `frames < width`, answering fewer peaks
than pixels, drawn 1:1 leaving the right side blank) is already fixed. The
scout read base `9e83f6734b` (050/m0-train-64) without building; the fix it
describes landed later in `436af7f8ce` (cluster new-p17-244), which is an
ancestor of this branch's HEAD (`b0a1ed68be`) but not of the scout's base
(`git merge-base --is-ancestor 436af7f8ce 9e83f6734b` exits 1;
`git merge-base --is-ancestor 436af7f8ce HEAD` exits 0).

## Evidence on this branch

* Width cap: `src/core/ControlCommandsBrowserMedia.cpp:370` registers
  `width` as `integerProperty(16, 1024)`, and `include/BrowserPeakCache.h:100`
  sets `BaseBuckets = 2048`. A schema-valid request can never ask for more
  buckets than the cache ceiling, so the literal "wider than BaseBuckets"
  case is refused by schema validation before the handler runs.
* `peaksFor()` still clamps defensively: `src/core/BrowserPeakCache.cpp:311`
  `wanted = std::clamp(buckets, 1, std::max(entry.baseBuckets, 1))`, with the
  per-entry ceiling `buckets = min(BaseBuckets, frames)` at
  `src/core/BrowserPeakCache.cpp:226`. So a 64-frame file asked at width 1024
  answers 64 buckets. That part of the scout's reading is correct and is not
  changed here.
* The drawing no longer maps one bucket to one column. `drawWaveform()`
  (`src/core/ControlCommandsBrowserMedia.cpp:111-128`) maps column x to the
  file frames `[x*frames/width, (x+1)*frames/width)` and merges the buckets
  under them via `browserPeakForFrameSpan()`
  (`src/core/BrowserPeakCache.cpp:175-194`), whose frame clamp
  (`first`/`last` clamped into `[0, frames-1]`) explicitly handles a renderer
  wider than the file. The thumbnail cache key carries a drawing revision
  (`src/core/ControlCommandsBrowserMedia.cpp:93`), so a PNG drawn by the old
  1:1 recipe is regenerated rather than served.
* The sibling renderer already does the same:
  `src/gui/shell/WaveformPreview.cpp:169-178` maps each widget column to file
  frames the same way. `browser.peaks`
  (`src/core/ControlCommandsBrowser.cpp:202-204`) still clamps with
  `qBound(1, ..., BaseBuckets)` and answers exactly the clamped bucket count;
  this report does not loosen that contract.

## Regression proof

New slot `WaveformWidthGuiTest::aThumbnailStretchesShortFileAcrossWideWidth`
(`tests/src/gui/WaveformWidthGuiTest.cpp:161-196`): a deterministic 64-frame
mono WAV (`browserfixture::writeWave`, full-scale alternating burst over every
frame, `tests/src/core/BrowserTestSupport.h:152`) requested via
`browser.thumbnail` at width 1024 with an explicit `out` (which bypasses the
PNG cache). It asserts dimensions 1024x40 and that no column is fully
transparent. Note the assertion counts a column as painted when any pixel is
non-transparent: the top row alone is transparent in exactly the 512 columns
whose frame is negative (the burst alternates sign per frame), which the first
draft of this slot miscounted — `test-1.log` shows that miscount (`Actual
(transparent): 512`) on the unfixed-by-this-lane tree, and the per-column
check in the committed slot is polarity-insensitive.

* GREEN with the product code as committed on this branch:
  `test-2.log` EXIT=0 (and `test-4.log` EXIT=0 in the three-test family run).
  Independent pixel check of the kept evidence PNG
  (`evidence/thumbnail-short.png`, sha256
  `12c86a3f8a7bac73078560995ce28f5cd763e68c4d78d5845de9bf0b92f3dbcd`):
  0 flat columns out of 1024, 512 top-row-transparent columns (wording above).
* RED with the frame-span mapping temporarily replaced by the pre-fix 1:1
  mapping (`x < width && x < answer.peaks.size()`, `peaks.at(x)`):
  `test-3-red.log` EXIT=8 — the new slot reports `flat: 960` (1024 columns
  minus the 64 answered buckets) and the pre-existing 513-frame slot reports
  `flat: 255`, matching cluster new-p17-244's recorded RED. The temporary
  edit was then reverted exactly; `git diff src/core/ControlCommandsBrowserMedia.cpp`
  is empty and the only product-affecting change in this lane is the test
  slot above. No product file is changed by this commit.

## Callers and siblings checked

`drawWaveform()` has one caller, `browser.thumbnail`
(`src/core/ControlCommandsBrowserMedia.cpp:161`). The gallery caller
(`src/gui/BrowserResults.cpp:137`) invokes `browser.thumbnail` with only
`path` (default width 160 at `src/core/ControlCommandsBrowserMedia.cpp:140`),
so a sub-160-frame file exercises the same stretch; the new slot covers the
64-frame case at the maximum schema width. Sibling commands registered in the
same file were read and are unaffected (no product change): `browser.thumbnail`
(the subject), `browser.preview` / `browser.preview_stop` (decode and play via
`SampleDecoder`/`AudioStretcher`, never read peaks),
`browser.load` (places a file on a new track, one undo step, unchanged).
The wider `browser.*` group in the commands snapshot (29 commands:
browse, categories, category.clear, category.set, collection_remove,
collection_run, collection_save, collections, history, history_go,
index_query, index_status, load, peaks, peaks_start, preview,
preview_output, preview_stop, query, reindex, remember_source, roots,
save_clip, similar, sources, tag.add, tag.remove, tags, thumbnail) shares
only the peak cache read path for `peaks`/`peaks_start`/`thumbnail`; none is
touched. `LibraryBrowserTest` (picture size, refusals, never-overwrites-source)
and `BrowserCatalogTest` (cache span contract) pass unchanged (`test-4.log`).

## Test matrix

| path | case | where | result |
|---|---|---|---|
| normal | long tone thumbnail 120x40, cached and explicit `out` | `LibraryBrowserTest::aThumbnailIsAPicture` | PASS (`test-4.log`) |
| failure (finding shape) | 64 frames < width 1024: 64 answered buckets stretched over 1024 columns, none transparent | `WaveformWidthGuiTest::aThumbnailStretchesShortFileAcrossWideWidth` (new) | PASS now; FAIL (960 flat) under the temporary 1:1 revert (`test-3-red.log` EXIT=8) |
| non-divisible | 513 frames at 512 columns | `WaveformWidthGuiTest::aThumbnailCoversTheWholeWidthOfANonDivisibleFile` | PASS; FAIL (255 flat) under the same revert |
| preview widget | same 513-frame file in `WaveformPreview` | `WaveformWidthGuiTest::thePreviewCoversTheWholeWidthOfANonDivisibleFile` | PASS both ways (its mapping was not reverted) |
| exhaustion / ceiling | `peaksFor` clamps to `min(BaseBuckets, frames)`; schema caps width at 1024 < 2048 | `BrowserPeakCache.cpp:226,311`; `ControlCommandsBrowserMedia.cpp:370` | by inspection, unchanged |
| reconfiguration / cache | stale PNG from the old recipe not served | drawing revision in the cache key (`ControlCommandsBrowserMedia.cpp:93`) | by inspection (new-p17-244) |
| refusals | `out` naming the source, unloadable files | `LibraryBrowserTest::aThumbnailNeverWritesOverItsSource`, `BrowserCatalogTest` | PASS (`test-4.log`) |
| audio thread | untouched: no product code changed; thumbnail drawing is control/UI-thread code | — | by inspection |
| platforms | integer arithmetic and `std::clamp/min/max` only; no Qt-6-only API in the new slot beyond existing test idioms | — | hosted CI covers Qt 5.15/MSVC; not run here |

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-272.r1/logs/`.

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `git merge-base --is-ancestor 436af7f8ce 9e83f6734b` (scout base) | 1 | — |
| 2 | `git merge-base --is-ancestor 436af7f8ce HEAD` | 0 | — |
| 3 | `git show 9e83f6734b:src/core/ControlCommandsBrowserMedia.cpp` (scout-era 1:1 `drawWaveform` with `x < peaks.size()`) | 0 | — |
| 4 | `cmake --build build --target WaveformWidthGuiTest -j4` (first slot draft) | 0 | `build-1.log` |
| 5 | `ctest -R '^WaveformWidthGuiTest$' --output-on-failure` from `build/tests` (top-row-only assertion miscounts negative frames) | 8 | `test-1.log`: `transparent: 512` |
| 6 | `cmake --build build --target WaveformWidthGuiTest -j4` (polarity-insensitive column check) | 0 | `build-2.log` |
| 7 | `ZENE_WAVEFORM_PROOF_DIR=<logs>/evidence ctest -R '^WaveformWidthGuiTest$' --output-on-failure` | 0 | `test-2.log` |
| 8 | temporary 1:1 revert of `drawWaveform`, then `cmake --build build --target WaveformWidthGuiTest -j4` | 0 | `build-3-red.log` |
| 9 | `ctest -R '^WaveformWidthGuiTest$' --output-on-failure` (reverted mapping) | 8 | `test-3-red.log`: new slot `flat: 960`, 513-frame slot `flat: 255` |
| 10 | revert the temporary edit exactly (`git diff src/core/ControlCommandsBrowserMedia.cpp` empty), then `cmake --build build --target WaveformWidthGuiTest LibraryBrowserTest BrowserCatalogTest -j4` | 0 | `build-4-green.log` |
| 11 | `ctest -R '^(WaveformWidthGuiTest\|LibraryBrowserTest\|BrowserCatalogTest)$' --output-on-failure` | 0 (3/3) | `test-4.log` |
| 12 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log`: all rows PASS |

## Self-check

1. **RED/GREEN.** The new slot fails under the reverted 1:1 mapping
   (`test-3-red.log`, EXIT=8, `flat: 960`) and passes on the branch's product
   code (`test-2.log` / `test-4.log`, EXIT=0). The revert used for row 9 is a
   temporary in-session edit restored exactly (empty product diff afterwards);
   there is no product patch to re-apply for this ALREADY-FIXED verdict, so
   the `fix.patch` reverse-apply procedure does not apply — the RED evidence
   is the recorded temporary-revert run above.
2. **Deterministic.** One fixture file in a `QTemporaryDir`: 64 mono frames,
   full-scale alternating burst (`browserfixture::writeWave`). No thread,
   timer, sleep or clock; the thumbnail is drawn synchronously and the
   assertion counts transparent columns over the rendered PNG. No
   `QSKIP`/`QEXPECT_FAIL` in the new slot.
3. **Fix at the cause, complete.** No product change was needed: the cause
   (1:1 bucket-to-column drawing) was removed by new-p17-244
   (`436af7f8ce`) in both renderers. Callers checked: `drawWaveform` (one
   caller), the gallery tile (`BrowserResults.cpp:137`, default width 160,
   now covered for sub-160-frame files by the same mapping), `WaveformPreview`
   (already frame-mapped), and `browser.peaks` (contract unchanged).
4. **No collateral damage.** This lane changes one test slot only; no project,
   save, or cache-key behaviour changes. The schema cap (width ≤ 1024) and
   the `peaksFor` clamp are untouched, so no caller is newly refused and the
   `browser.peaks` answer still reports exactly the clamped bucket count.
5. **ALREADY-FIXED evidence.** `436af7f8ce` is an ancestor of HEAD (row 2)
   and not of the scout's base `9e83f6734b` (row 1); the scout-era code at
   that base shows the 1:1 loop with `x < peaks.size()` (row 3), while this
   branch maps columns to file frames
   (`src/core/ControlCommandsBrowserMedia.cpp:118-123`).
6. **Regression test fails without / passes with.** See item 1: EXIT=8 under
   the 1:1 mapping, EXIT=0 on the committed product code.
7. **Sibling commands.** Listed under "Callers and siblings checked" above:
   the `browser.*` media group in the touched command file
   (`thumbnail`, `preview`, `preview_stop`, `load`) and the wider snapshot
   group were read; only `thumbnail` draws peaks, and it is the fixed path.
   `LibraryBrowserTest` and `BrowserCatalogTest` cover the group and pass.

## Other findings

* None. (The first slot draft's top-row assertion miscounted negative-polarity
  columns; that was a test bug found and fixed in-session, recorded as rows
  4-5 above, not a product defect.)
