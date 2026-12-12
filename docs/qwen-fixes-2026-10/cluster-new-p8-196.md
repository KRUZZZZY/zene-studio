FIXED

# new-p8-196: Reference staleness can miss same-timestamp edits

## Verdict evidence

REAL, confirmed in current code before the fix:

- `src/core/ReferenceProject.cpp:139-142` (pre-fix) — `stale()` was mtime-only:
  `return isOpen() && QFileInfo(m_path).lastModified() != m_parsedAt;` — no size or content comparison.
- `src/core/ReferenceProject.cpp:122` (pre-fix) — `open()` captured only `m_parsedAt = QFileInfo(path).lastModified();`.
- `include/ReferenceProject.h:91` (pre-fix) — the sole fingerprint member was `QDateTime m_parsedAt;`.
- `tests/src/gui/ReferenceProjectPanelTest.cpp:376-386` (pre-fix) — the only staleness test forced detection
  via `setFileTime(...addSecs(60), QFileDevice::FileModificationTime)`.

Consumers verified consistent, unchanged: `listing()` embeds `stale()` as the `stale` JSON key
(`src/core/ReferenceProject.cpp:204` pre-fix), the panel renders
`(changed on disk since it was opened)` from it (`src/gui/ReferenceProjectPanel.cpp:187-188`), and
`reference.get_state` documents it as "when the file changed since it was parsed" (no wording change needed).

## Fix

- `include/ReferenceProject.h:91-93`: added `qint64 m_parsedSize = -1;` and `QByteArray m_parsedHash;` beside `m_parsedAt`.
- `src/core/ReferenceProject.cpp:48-56` (new `fileHash` helper): streams the file through
  `QCryptographicHash::Sha256` via `addData(QIODevice*)` (present in Qt 5.15 and Qt 6; verified in the Qt docs).
- `src/core/ReferenceProject.cpp:134-136`: `open()` captures size and hash on the success path only,
  beside `m_file`/`m_path`/`m_parsedAt` — the failed-open paths (121-130) leave the previous reference untouched.
- `src/core/ReferenceProject.cpp:145-147`: `close()` resets the new members (and `m_parsedAt`).
- `src/core/ReferenceProject.cpp:156-162`: `stale()` returns true when mtime OR size differ, and only when
  both match does it stream-hash the file and compare — so an unchanged file costs one stat in the common
  changed case, and hashing runs only on the (mtime,size)-unchanged path. Read-only; no journal/undo impact.

## Regression tests (tests/src/gui/ReferenceProjectPanelTest.cpp)

- `aReferenceRewrittenSameSizeAndTimestampIsMarkedStale` (line ~395): copies the source project, records its
  mtime, opens it as the reference, asserts not stale, rewrites one byte of a track name (`Lead`->`Leae`,
  same length) while restoring the exact original mtime via `setFileTime` on the open file, then asserts
  `stale()` and the panel label `(changed on disk since it was opened)`. Deterministic: no sleeps, no clock.
- `aReferenceRewrittenDifferentSizeAndSameTimestampIsMarkedStale` (line ~420): same, with an appended byte
  (different size) — guards a size-only or hash-only partial fix in the other direction.
- The existing `aReferenceChangedOnDiskIsMarkedStale` (+60s mtime) is kept as the mtime-path regression.

## Commands and EXIT codes (logs in the run log folder)

- Build RED: `cmake --build build --target ReferenceProjectPanelTest -j4` -> EXIT=0 (build-1.log, build-2.log)
- RED test: `ctest -R ReferenceProjectPanelTest --output-on-failure` from `build/tests` -> EXIT=8 (test-2-red.log)
  - `FAIL! ...aReferenceRewrittenSameSizeAndTimestampIsMarkedStale() 'ReferenceProject::instance().stale()' returned FALSE.`
  - `FAIL! ...aReferenceRewrittenDifferentSizeAndSameTimestampIsMarkedStale() 'ReferenceProject::instance().stale()' returned FALSE.`
  - (test-1-red.log first failed at the helper: `setFileTime` on an unopened QFile returns false here;
  the helper now sets the time on the open file, as the existing +60s test does.)
- Build GREEN: `cmake --build build --target zene ReferenceProjectPanelTest -j4` -> EXIT=0 (build-3-green.log)
- GREEN test: `ctest -R ReferenceProjectPanelTest --output-on-failure` -> EXIT=0 (test-3-green.log)
- RED proof (4b): `git diff -- include/ReferenceProject.h src/core/ReferenceProject.cpp > .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` APPLY_REVERSE_EXIT=0; rebuild EXIT=0 (build-4-reverted.log);
  `ctest -R ReferenceProjectPanelTest` -> EXIT=8 (test-4-reverted.log), same two FAIL lines at the stale() asserts.
- GREEN proof (4b): `git apply .../logs/fix.patch` APPLY_EXIT=0; rebuild EXIT=0 (build-5-green2.log);
  `ctest -R ReferenceProjectPanelTest` -> EXIT=0 (test-5-green2.log).
- Family: `ctest -R 'Reference|ArrangingSpacerReference|ArrangingCatchUp'` -> EXIT=8 (test-6-family.log,
  test-7-family.log): `ReferenceProjectPanelTest`, `ArrangingSpacerReferenceTest`,
  `ControlSurfaceReferenceTest` PASS with the fix (test-11-family2.log EXIT=0).
- Gates: `python3 .../feature_check.py <worktree>` -> EXIT=0 (feature-check-1.log): fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity,
  file-length all PASS; RESULT: PASS.

## Other findings

- `ArrangingCatchUpTest` fails 2 cases on this box both with the fix (test-8-catchup-solo.log EXIT=8) and on
  base code with the product fix reverted (test-10-catchup-base.log EXIT=8): identical failures,
  `newDocumentsCarryTheirTypesTemplate` ("the mastering template could not be written to
  ~/.cache/ArrangingCatchUpTest/document-templates/mastering.mpt") and
  `queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie`. Pre-existing and unrelated to this change
  (template-write path under `$HOME/.cache`); reported, not fixed here.

## Self-check

- REAL with evidence: pre-fix `stale()`/`open()`/header cited above; the two new tests FAIL on base code at
  the `stale()` assertion (test-2-red.log, test-4-reverted.log) and PASS with the fix (test-5-green2.log).
  RED exits: ctest EXIT=8 both times; GREEN exits: ctest EXIT=0 both times (test-3-green.log, test-5-green2.log).
- Deterministic, no wall-clock: the tests restore the exact mtime captured from the copied reference file
  (`QFileInfo(copy).lastModified()`) with `setFileTime` on the open file — the injected value is the file's
  own original timestamp, so no clock, sleep, poll or race is involved; no QSKIP added (the test binary's one
  pre-existing SKIP, `copyDevicesPutsTheSelectedDevicesOnTheChosenChain` under a host with no effect module,
  is unchanged).
- Siblings checked: `listing()` (`stale` key), panel label, `reference.get_state` wording — all consume the
  same boolean; no registration change needed. Header changed with its .cpp; `zene` and every test target
  including it rebuilt. Failed opens leave the previous reference and its fingerprint untouched.
- Realtime/undo/commands: `ReferenceProject` is UI-thread state (`include/ReferenceProject.h:50`); the fix
  allocates only on the panel/socket query path, adds no control command, no journal entry, and changes no
  saved-data format. Old projects load exactly as before — the fingerprint is runtime-only interface state,
  never written to any project file, and the added check imposes no size or content limit: `stale()` hashes
  whatever file is open, so no legitimate caller is rejected or gated by it. The only behavioural change is
  `stale()` also returning true for same-timestamp content/size changes, which is the bug.
- Gates: feature_check EXIT=0, no FAIL. `ArrangingCatchUpTest` pre-existing failures are base-identical
  (see Other findings) and outside this unit's scope.
