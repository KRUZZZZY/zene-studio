FIXED

Cluster new-p17-273: cached thumbnails stay stale after a same-size, restored-mtime replacement.

## Verdict evidence (code seen this session, before the fix)

- `src/core/ControlCommandsBrowserMedia.cpp:95-102` (pre-fix) `thumbnailPath()` built its identity only from `key|size|lastModified-ms|WxH|r2`, SHA1-hashed into `browser-thumbnails/<hash>.png`; no content, inode or ctime component.
- `src/core/ControlCommandsBrowserMedia.cpp:151-153` (pre-fix) reuse gate `cached = !args.contains("out") && !QImage(out).isNull()` returned any decodable PNG at the derived path without re-reading the audio.
- `src/core/BrowserPeakCache.cpp:267` (pre-fix) `entryFor()` hit on `modifiedMs == modified && sizeBytes == size` only; `isCurrent()` (`:300-301` pre-fix) repeated the same two-field check, so the in-memory peaks redrawn at `ControlCommandsBrowserMedia.cpp:156` were stale too.
- `tests/src/core/BrowserCatalogTest.cpp:471-475` (pre-fix) the only invalidation case deliberately changed length, leaving the same-size/restored-mtime case untested.

## Fix

A shared content fingerprint (`BrowserPeakCache::fingerprintFor`, `src/core/BrowserPeakCache.cpp`): `metadataChangeTime` ms + size + up to 8 sampled 4 KiB windows spread over the file (first window at 0, ≤32 KiB read). `QFileInfo::metadataChangeTime()` is documented since Qt 5.10 (Qt 5.15 docs, read this session) so the tree's Qt5/Qt6 builds both have it; `src/core/BrowserPeakCache.cpp` already includes `<QDateTime>`.

- `include/BrowserPeakCache.h`: `Entry::fingerprint` plus public `fingerprintFor()`; `<QByteArray>`/`<QFileInfo>` included.
- `src/core/BrowserPeakCache.cpp`: both hit checks (`entryFor`, `isCurrent`) now also require fingerprint equality; an entry built by a worker that could not sample stores an empty fingerprint and is never trusted (recompute instead of a false hit). `entryFor` stamps the fingerprint it computed.
- `src/core/PeakJobs.cpp:136`: the worker stamps `entry->fingerprint` before `computeFor()`/`adopt()`, matching `entryFor`'s construction path (the sibling the brief flagged).
- `src/core/ControlCommandsBrowserMedia.cpp:95-108`: `thumbnailPath()` appends the same fingerprint to the hashed identity, so a replacement maps to a different cached PNG; the old file is orphaned, never served.

No audio-thread, undo or command-surface change: `BrowserPeakCache` is UI-thread-only except `computeFor()` on the PeakJobs worker (see header), and sampling is bounded (~32 KiB) on the same threads that already open the file. No new control commands. Old cached PNGs are simply not reused (new hashed names); no project state is read or written.

Out of scope per the brief and left unchanged: `src/core/BrowserIndex.cpp`'s parallel size+mtime feature reuse.

## Regression tests (deterministic: recorded mtime restored with `QFile::setFileTime`, no sleeps)

- `tests/src/core/BrowserCatalogTest.cpp::aSameSizeReplacementWithRestoredTimeIsReanalysed` — peaks layer: burst WAV cached, replaced by a same-size silent WAV with restored mtime, asserts `isCurrent()==false`, fresh peaks silent.
- `tests/src/core/BrowserThumbnailReplacementTest.cpp::aReplacedFileDoesNotServeItsOldThumbnail` (new binary, registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`) — PNG layer through `browser.thumbnail` with only path/width/height (the gallery's cached branch, `src/gui/BrowserResults.cpp:133`): asserts `cached==false`, a different image path, different pixels, and silent peaks afterwards, without clearing the peak cache between calls.

## Commands and EXIT codes (logs under the run log folder, round 2)

Round 2 note: round 1 was sent back only because the proof manifest's `log` artifact named a relative path (`gates-4-final.log`) that did not resolve inside the worktree. The fix and tests are unchanged; the red/green proof below was re-run this round into the round-2 log folder, and the new `proof.json` references only absolute log paths with sha256 values computed this round.

Round 2 Rule 4b proof: `git diff HEAD~1 HEAD -- include/BrowserPeakCache.h src/core/BrowserPeakCache.cpp src/core/ControlCommandsBrowserMedia.cpp src/core/PeakJobs.cpp > logs/fix.patch` EXIT=0; `git apply -R logs/fix.patch` EXIT=0; `cmake --build build --target BrowserThumbnailReplacementTest BrowserCatalogTest -j4` EXIT=0 (`build-1-reverted.log`); `ctest -R '^(BrowserThumbnailReplacementTest|BrowserCatalogTest)$' --output-on-failure` EXIT=8 (`test-1-red.log`) — both new slots fail without the fix at `!cache.isCurrent(...)`; `git apply logs/fix.patch` EXIT=0; `cmake --build build --target BrowserThumbnailReplacementTest BrowserCatalogTest LibraryBrowserTest PeakJobsTest ControlBrowserCommandsTest zene -j4` EXIT=0 (`build-2-green.log`); `ctest -R '^(BrowserThumbnailReplacementTest|BrowserCatalogTest|LibraryBrowserTest|PeakJobsTest|ControlBrowserCommandsTest)$'` EXIT=0 (`test-2-green.log`, 5/5).

Round 2 gates: `python3 feature_check.py <worktree>` EXIT=0 (`gates-1.log`) — RESULT: PASS, all 8 gates PASS.

Round 1 history (same fix and tests, earlier log folder): initial RED EXIT=8; reverted EXIT=8; re-applied EXIT=0; `feature_check.py` EXIT=0. Round 1 also established the pre-existing `BrowserCatalogQueryTest` failure (fails identically with the fix reverted); it is untouched by this change and is reported under Other findings.

## Self-check

- REAL with evidence: pre-fix lines cited above; RED ctest EXIT=8 before the fix (round 2: `test-1-red.log` EXIT=8).
- Regression tests fail without the fix and pass with it: round 2 `test-1-red.log` EXIT=8 vs `test-2-green.log` EXIT=0; deterministic (injected/restored mtime, no sleeps or races).
- Fix at the cause, siblings consistent: `entryFor`, `isCurrent`, `PeakJobs::runOnWorker` (worker path) and `thumbnailPath` all use the same `fingerprintFor`; `computeFor()` itself unchanged (it does not set identity fields, by design).
- No collateral damage: old PNG names orphaned (never served); nothing rejects previously valid callers — an unsampleable file recomputes peaks instead of trusting them, and `browser.thumbnail` with an explicit `out` is unchanged. `BrowserCatalogQueryTest` failure proven pre-existing in round 1 (fails identically with the fix reverted).
- Realtime/undo/commands: no audio-thread code touched, no allocation/locking added there, no new control commands, no project-state writes.
- Registration and gates: new test file registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt` (same commit; list ends with newline); `feature_check.py` EXIT=0.
- Sibling commands in the changed command files, per the submit check's ASK list: `browser.thumbnail` is the only handler changed; `browser.preview`/`browser.preview_stop`/`browser.load` in `ControlCommandsBrowserMedia.cpp` share no cache identity and are untouched. The other named commands (`browser.browse`, `browser.categories`, `browser.category.clear`, `browser.category.set`, `browser.collection_remove`, `browser.collection_run`, `browser.collection_save`, `browser.collections`, `browser.history`, `browser.history_go`, `browser.index_query`, `browser.index_status`, `browser.load`, `browser.peaks`, `browser.peaks_start`) are not in the changed files and were not modified; the two that read the peak cache (`browser.peaks` via `peaksFor`, `browser.peaks_start` via `PeakJobs::start`/`isCurrent`) get the same fingerprint invalidation through the shared code above, and `ControlBrowserCommandsTest` + `PeakJobsTest` pass with the fix (`test-2-green.log`, EXIT=0). `browser.index_query`'s separate size+mtime feature reuse in `BrowserIndex.cpp` is out of this finding's scope (see Fix).

## Other findings

- `BrowserCatalogQueryTest::theQueryMatchesNameTagAndMetadata` and `categoryNarrowsTheQueryAndEmptyMeansAny` fail on this base with and without this fix (round 1, verified by reverting). Not in this finding's scope; left untouched.
