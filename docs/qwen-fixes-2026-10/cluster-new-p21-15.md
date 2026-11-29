FIXED

# cluster new-p21-15 - collect_media reused an unreadable destination for an unreadable source

## Verdict: REAL, fixed at the cause

`project.collect_media` chooses whether an existing file in the media folder can be REUSED by
comparing its sha256 with the source's. `fileSha256()` answers with an EMPTY string for a file it
cannot open, and the comparison treated two empty answers as equal. So an unreadable source
"matched" an existing unreadable file of the same name: nothing was copied, no byte of either file
was read, and the project was rewritten to point at the file that was already there - different
bytes, or none readable at all.

| where | what it does |
| --- | --- |
| `src/core/ControlCommandsCollectMedia.cpp:53-60` (`fileSha256()`) | `if (!file.open(QIODevice::ReadOnly)) { return QString(); }` (:56). An unreadable file's hash IS the empty string; nothing distinguishes "cannot read" from a value at the comparison site. |
| `src/core/ControlProjectAssets.cpp:399-402` (`hashOneWithin()`) | the SOURCE side clears the hash the same way: `entry.hashed = entry.error.isEmpty(); if (!entry.hashed) { entry.sha256.clear(); }`. `ProjectAssetReference::sha256` is therefore empty for a source `hashFileWithin()` could not read. |
| `src/core/ControlCommandsCollectMedia.cpp:72` (pre-fix, `destinationFor()`) | `if (!QFileInfo::exists(candidate) || fileSha256(candidate) == sha256) { return candidate; }` - an existing candidate with an empty hash compares EQUAL to the empty source hash, so the unreadable file is reused. |
| `src/core/ControlCommandsCollectMedia.cpp:114-116` (`collectOne()`) | with the candidate "reused", `QFileInfo::exists(*to)` is true, so `QFile::copy` is skipped (:116) and the project is relinked to it (:120) with `expectSha256` empty. |
| `src/core/ControlProjectAssetsRelink.cpp:87,94` (`resolveRelinkTarget()`) | the relink's only gate is `exists() && isFile()`; an existing, unreadable regular file passes it, and with `expectSha256` empty (:94) the document is rewritten. The reuse is NOT caught downstream, so the project silently loses the media it named. |

Both entries into the code take the same path, so one fix covers them:
`collectMedia()` (`:314`, the `project.collect_media` handler) and
`control::collectProjectMediaInto()` (`:361`, used by `project.handoff`, `src/core/ControlCommandsHandoff.cpp:227`)
both go through `collectAll()` (`:149`) -> `collectOne()` (`:111`) -> `destinationFor()` (`:66`).
`destinationFor` and `fileSha256` have exactly one definition and one caller each (both in this TU),
so no sibling code holds a second copy of the decision.

## The fix

`destinationFor()` now reuses a candidate only when BOTH hashes are known and equal:

```cpp
if (!QFileInfo::exists(candidate)) { return candidate; }
const QString existing = fileSha256(candidate);
if (!sha256.isEmpty() && !existing.isEmpty() && existing == sha256) { return candidate; }
```

What follows from it, deliberately: an unreadable candidate keeps its name (as far as the command
can tell it is a DIFFERENT file), the copy is attempted under `name (2).ext`, that copy fails on the
unreadable source, and the reference is reported in `failed` ("the copy failed") with the project
file left untouched - instead of being relinked to bytes nobody read. Reuse of a READABLE, equal
file is unchanged (both hashes non-empty and equal), and a readable file with different content
still gets `name (2).ext`. Nothing else in the command changed: no new argument, no new command,
no change to the undo step (a collection that copies nothing still records none, because
`written == previous`).

## Test matrix

| path | test | result |
| --- | --- | --- |
| normal path - a byte-identical copy already in the folder is reused, not copied again, one undo step | `collectMediaReusesACopyWhoseContentMatches` (new, `tests/src/core/ControlProjectArchiveTest.cpp:1278`) | PASS (and PASS without the fix - it is the negative control that stops the fix over-rejecting) |
| failure path - unreadable source + unreadable same-name candidate (the finding's `when`) | `collectMediaDoesNotReuseADestinationItCannotRead` (new, `:1317`) | FAILS without the fix (EXIT=8), PASSES with it (EXIT=0) |
| normal path - external media copied in, relinked, one undo | `collectMediaCopiesBesideTheProjectAndUndoRestoresTheFile` (pre-existing) | PASS |
| failure path - media folder symlinked out of the project is refused | `collectMediaRefusesAMediaFolderThatSymlinksOutOfTheProject` (pre-existing) | PASS |
| reconfiguration path - the open project is collected and adopted by the session, one step | `collectingTheOpenProjectsMediaLeavesTheSessionSayingWhatTheFileSays` (pre-existing) | PASS |
| exhaustion path - the `n < 1000` free-name search | not exercised: it would take 999 files to reach the bound, and the fix does not change the bound or the "no free name in the media folder" answer | unchanged by inspection (`:69-78`) |
| other entry - `project.handoff` -> `collectProjectMediaInto()` | no new test: the same `destinationFor()`/`collectOne()` is the only difference, proven by the `project.collect_media` test above; `LibraryProjectsTest` (the handoff test) still passes | PASS |
| audio thread | not applicable: the code runs on the control thread inside `ControlRegistry::invoke`, and the change adds no allocation, lock, wait, log or signal on any audio path (no audio-path file is touched) | - |
| supported platforms | Qt Core only (`QDir`, `QFile`, `QFileInfo`, `QCryptographicHash`); no Qt-6-only API. The test makes a file unreadable with `QFile::setPermissions(path, QFileDevice::Permissions())`, the same mechanism the suite already uses (`ControlAutomationScriptTestParts1.h:418`, `ProjectRevisionRestoreStagingTest.cpp:210`), and it compiles for Qt 5 and 6. | - |

The regression test is deterministic: no wall-clock timing, no sleep, no threads, no race. It
builds the state the finding describes from two files it writes itself (a `QTemporaryDir`, a
different payload behind the same name) and one permission change; the "unreadable" state is the
product's own, not a mock. Test order does not matter: the failing case is last, and every case
builds its own tree.

## Commands and results (this session)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-15.r1/logs/`. Every exit code
below was read from the command that produced it (unpiped).

| # | command (worktree root, unless it says otherwise) | EXIT |
| --- | --- | --- |
| 1 | `cmake --build build --target ControlProjectArchiveTest -j4 > logs/build-1.log 2>&1` | 0 |
| 2 | RED, test first: `cd build/tests && ctest -R '^ControlProjectArchiveTest$' --output-on-failure > logs/test-1-red.log 2>&1` | 8 |
| 3 | fix applied: `cmake --build build --target ControlProjectArchiveTest zene -j4 > logs/build-2.log 2>&1` | 0 |
| 4 | GREEN: `cd build/tests && ctest -R '^ControlProjectArchiveTest$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 |
| 5 | 4b: `git diff -- src/core/ControlCommandsCollectMedia.cpp > logs/fix.patch` (product files only; 26 lines) | 0 |
| 6 | 4b: `git apply -R logs/fix.patch` | 0 |
| 7 | 4b: `cmake --build build --target ControlProjectArchiveTest -j4 > logs/build-3-reverted.log 2>&1` | 0 |
| 8 | 4b: `cd build/tests && ctest -R '^ControlProjectArchiveTest$' -V --output-on-failure > logs/test-4-red-reverted.log 2>&1` | 8 |
| 9 | 4b: `git apply logs/fix.patch` | 0 |
| 10 | 4b: `cmake --build build --target ControlProjectArchiveTest zene -j4 > logs/build-4-restored.log 2>&1` | 0 |
| 11 | 4b: `cd build/tests && ctest -R '^ControlProjectArchiveTest$' -V --output-on-failure > logs/test-5-green-restored.log 2>&1` | 0 |
| 12 | family: `cmake --build build --target ControlProjectMediaTest ControlProjectTemplateTest LibraryProjectsTest -j4 > logs/build-5-family.log 2>&1` | 0 |
| 13 | family: `cd build/tests && ctest -R '^(ControlProjectMediaTest|ControlProjectTemplateTest|LibraryProjectsTest)$' --output-on-failure > logs/test-6-family.log 2>&1` | 0 |
| 14 | gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 |
| 15 | completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-15 > logs/submit-1.log 2>&1` | 0 |

What the logs show, quoted:

* `logs/test-1-red.log` (run 2, no fix): `FAIL!  : ControlProjectArchiveTest::collectMediaDoesNotReuseADestinationItCannotRead() Compared values are not the same`, `Actual (readBytes(project))` vs `Expected (before)` - the project file HAD been rewritten - and `Totals: 26 passed, 1 failed, 0 skipped, 0 blacklisted`.
* `logs/test-4-red-reverted.log` (run 8, fix reverted): the same `FAIL!`, `Totals: 26 passed, 1 failed`, and `collectMediaReusesACopyWhoseContentMatches` PASSED - so the reverted product code, not a broken fixture, is what the test catches.
* `logs/test-5-green-restored.log` (run 11, fix restored): `PASS` for both new cases, `Totals: 27 passed, 0 failed, 0 skipped, 0 blacklisted`, `100% tests passed out of 1`, ctest EXIT=0.
* `logs/test-6-family.log` (run 13): `ControlProjectTemplateTest`, `ControlProjectMediaTest`, `LibraryProjectsTest` - `100% tests passed out of 3`.
* `logs/gates-1.log` (run 14): `PASS` on fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length; `RESULT: PASS`; `EXIT=0`.
* `logs/submit-1.log` (run 15): `PRE-SUBMIT CHECK for new-p21-15` - commits on the branch, working tree clean, report, tests added or changed and gates all `PASS`; `RESULT: PASS - submit`; `EXIT=0`. Its five ASK items are the five numbered items in the Self-check below.

## Files changed

* `src/core/ControlCommandsCollectMedia.cpp` - the fix (8 changed lines, 2 of them code). Already
  registered in `tests/fork-sources.txt:1781`; no new product file, so no list change.
* `tests/src/core/ControlProjectArchiveTest.cpp` - the two new cases plus their helpers
  (`Unreadable` at `:333`, `reportedNoCopyAndOneFailure`, `reusedTheCopyIn`, `reportOf`). Existing
  file, already in `tests/all-sources.txt:2967` and `tests/CMakeLists.txt:304`.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Runs 5-11 in
   the table above: revert EXIT=0, rebuild EXIT=0, test **EXIT=8** (only
   `collectMediaDoesNotReuseADestinationItCannotRead` failed), restore EXIT=0, rebuild EXIT=0, test
   **EXIT=0** (27 passed). The test-first RED run (2) is the same failure before any product edit.
2. **Deterministic, no timing.** No `QTest::qWait`, no sleep, no clock, no threads, no network. The
   seam is the filesystem: a `QTemporaryDir`, two files with the same base name and different
   payloads (`fakeWave(32)` vs `fakeWave(48)`), and `QFile::setPermissions(path,
   QFileDevice::Permissions())` - restored by `Unreadable`'s destructor. Each case builds its own
   tree; the case that leaves an undo step behind (the buggy path) runs last, so no case depends on
   another's history.
3. **At the cause and complete.** `fileSha256` has one caller (`destinationFor`), `destinationFor`
   one caller (`collectOne`), `collectOne` one caller (`collectAll`); `collectAll` is called by
   `collectMedia` and `control::collectProjectMediaInto` only. Both now require known, equal hashes.
   Checked the siblings of the command: no other `project.*` command copies media - `project.handoff`
   shares this code path, and `project.media_cleanup`/`project.media_usage` do not call
   `destinationFor`, `fileSha256` or `collectOne` (grep of the whole tree: one definition each).
4. **No collateral damage.** The document format is untouched (the same relink/serialiser); a
   readable equal copy is still reused (`collectMediaReusesACopyWhoseContentMatches`, run 11);
   readable different content still gets `name (2).ext`; the `n < 1000` bound and the
   "no free name in the media folder" answer are unchanged, and no new limit rejects another
   caller. Old projects load exactly as before: no reader or writer of the project file changed.
   `ControlProjectTemplateTest`, `ControlProjectMediaTest` and `LibraryProjectsTest` pass (run 13).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed; the verdict is REAL and the evidence is
   in the first table (`ControlCommandsCollectMedia.cpp:72` pre-fix and
   `ControlProjectAssetsRelink.cpp:87,94` show the reuse is not caught downstream).

## Other findings

* `fileSha256()` (`src/core/ControlCommandsCollectMedia.cpp:53-60`) reads a candidate destination
  WHOLE, with no size cap, and ignores the return value of `hash.addData(&file)`: a read that fails
  half-way yields the hash of the bytes that were read rather than "unknown". Both are outside this
  finding (already noted at `docs/qwen-fixes-2026-10/cluster-2163.md:171`); the new condition means
  such a hash can never be reused by an unreadable source, but a `name (2).ext` copy is still
  attempted after a multi-gigabyte candidate read.
* Not verified, so not fixed here: whether a failed `QFile::copy` leaves an empty `name (2).ext`
  behind in the media folder.
