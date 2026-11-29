BLOCKED

# cluster new-p8-284: Consolidated WAV output can fail for non-ASCII paths

new-p8-284: BLOCKED (the bug is real on Windows only; a local RED is impossible on this Linux/Qt 6 runner)

## Diagnosis: REAL, Windows only

- `src/core/ClipConsolidate.cpp:152` (in `writeWav`, unchanged on this branch):
  `SNDFILE* file = sf_open(staged.toLocal8Bit().constData(), SFM_WRITE, &info);`
- Qt 6 docs, `QString::toLocal8Bit()` (qtcore/qstring.html): "On Unix systems this is equivalent
  to toUtf8() ... On Windows the system's current code page is used." Characters the code page
  cannot hold "may be suppressed or replaced".
- libsndfile `src/file_io.c` on Windows (https://raw.githubusercontent.com/libsndfile/libsndfile/master/src/file_io.c),
  `psf_open_handle`: the narrow path is converted with `MultiByteToWideChar (CP_UTF8, ...)` and opened
  with `CreateFileW`. So on Windows the ANSI code-page bytes from `toLocal8Bit()` are read as UTF-8.
  Any non-ASCII character (even `é`) gives invalid UTF-8 or a different name, and the
  consolidation fails. Meanwhile `QDir::mkpath` (line 137) and `installWav`'s `QFile::rename`
  use Qt's wide API and work.
- Every other WAV writer in the tree already avoids this: it opens with Qt and passes the
  descriptor, for example `src/core/ControlCommandsSampleStereo.cpp:79`, `src/core/BounceInPlace.cpp:504`,
  `src/core/LibraryCellAudio.cpp:139`, `src/core/RetroAudioCapture.cpp:314`,
  `src/core/VideoAudioExtract.cpp:142` and `src/core/audio/AudioFileWave.cpp:149` (all `sf_open_fd`).
  `ClipConsolidate.cpp` is the only `sf_open(<narrow path>)` writer in `src/` (fff multi_grep for
  `sf_open_fd`/`sf_wchar_open`).

## Why BLOCKED: no runner where the bug is observable

On this box (Linux, Qt 6, per `Qt6Core_DIR` in the build), `toLocal8Bit()` is UTF-8 and
`QFile::encodeName()` is UTF-8 (Qt docs, qtcore/qfile.html: "On other platforms, this is UTF-8").
libsndfile's POSIX `open()` takes those same bytes. So the unfixed and fixed code open the same
file for every QString, and no behavioural test can fail without the fix and pass with it here.
Missing capability: **a Windows (MSVC) test runner**, where the ANSI code page differs from the
UTF-8 that libsndfile expects.

I tried one Linux-reachable divergence and it failed in both directions. A destination with an
embedded NUL: the narrow copy cuts the path short at the NUL, and the unfixed code leaves a stray
file at the cut-short prefix. Qt's own `QFile::open` cuts the path short the same way, so the test
also failed with the fix applied:

- RED run (unfixed code, build and ctest run by the DeepSeek delegate; it could not write to the
  log folder, so it logged to a scratch path that no longer exists, and its output was taken from
  its reply):
  `cmake --build build --target zene ClipConsolidateTest -j4` -> EXIT=0;
  `ctest -R ClipConsolidateTest --output-on-failure` -> EXIT=8,
  `FAIL! : ClipConsolidateTest::aPathQtCannotOpenIsRefusedNotWrittenElsewhere() '!QFileInfo::exists(prefix)' returned FALSE.`
- With the proposed fix (logs `03-build-green.log`, `04-test-green.log` in the run's log folder):
  `cmake --build build --target zene ClipConsolidateTest -j4 > .../logs/03-build-green.log 2>&1` -> EXIT=0;
  `cd build/tests && ctest -R ClipConsolidateTest --output-on-failure > .../logs/04-test-green.log 2>&1` -> EXIT=8,
  the same FAIL at `tests/src/core/ClipConsolidateTest.cpp(555)`, `Totals: 17 passed, 1 failed`.
  The other new test, `aNonAsciiDestinationIsWrittenAtThatPath`, PASSED in both runs, which confirms
  that non-ASCII paths already work on Linux.

That NUL test therefore checks something Qt itself does not provide, so I discarded it. The
non-ASCII test can only fail on Windows. Neither is a valid local RED/GREEN, so I committed no
product or test change. Both diffs are saved in the log folder: `proposed-fix.patch` and
`discarded-tests.patch`.

## Proposed fix (not applied; for a lane that has a Windows runner)

Open the staged file with `QFile` (Qt's wide API on Windows) and give its descriptor to
`sf_open_fd(handle, SFM_WRITE, &info, SF_FALSE)`. Close the `QFile` after `sf_close`, and treat a
`QFile` close error as a failed write. The staged-then-install design (`installWav`) does not
change. Regression test: `aNonAsciiDestinationIsWrittenAtThatPath`, which consolidates to
`m_dir/"Ünïcødé 日本語/été 音.wav"` and checks that the file exists at that exact path and plays
back at the clip's level (0.5). It is RED on MSVC without the fix and GREEN with it; on Linux it is
GREEN both ways. Not on the audio thread: `ClipConsolidate::render` runs from the
`clip.consolidate` command on the main thread. No new control commands.

## Commands run (EXIT codes as printed)

- `cmake --build build --target zene ClipConsolidateTest -j4 > logs/03-build-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ctest -R ClipConsolidateTest --output-on-failure > logs/04-test-green.log 2>&1; echo EXIT=$?` -> EXIT=8 (the discarded NUL test; see above)
- `git diff -- src/core/ClipConsolidate.cpp > logs/proposed-fix.patch` -> EXIT=0, then
  `git checkout -- src/core/ClipConsolidate.cpp tests/src/core/ClipConsolidateTest.cpp` (only my own
  edits reverted; no product or test change remains)
- Gates and the completion check: see `## Self-check`.

## Self-check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/05-feature-check.log 2>&1` -> EXIT=0:
fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
doc-figures, complexity and file-length all PASS, `RESULT: PASS`.

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-284 > logs/06-submit-check.log 2>&1` -> EXIT=1:
commits, clean tree, report and gates PASS. **FAIL "tests added or changed"**: this failure is
intended, and it is the BLOCKED condition itself. On Linux/Qt 6, no test can be RED without the
fix (the evidence is above), so adding one would mean committing either a test that passes both
ways or a faked RED. I left this FAIL standing on purpose; resolving it needs a Windows runner.

- **Test fails with the product change reverted and passes with it:** not achievable here. The
  only Linux-reachable candidate (embedded NUL) gave EXIT=8 both without the fix (DeepSeek's run)
  and with it (`04-test-green.log`, FAIL at line 555). The non-ASCII test passed in both runs.
  No regression test is committed.
- **Deterministic:** the proposed test `aNonAsciiDestinationIsWrittenAtThatPath` uses a fixed
  path, a synthetic take at level 0.5, and a level check. It has no timing, sleeps or threads.
- **Fix at the cause and complete:** not applied. The design covers the single narrow-path writer
  (`src/core/ClipConsolidate.cpp:152`). Every other `sf_open*` writer in `src/` already uses
  `sf_open_fd` on a Qt-opened file (the file:line list is above).
- **No collateral damage:** nothing in product code changed (`git status` is clean; the only
  commit is this report), so old projects and saved data are unaffected and no new limit exists.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed. The defect is real on Windows (Qt
  `toLocal8Bit` docs, and libsndfile `psf_open_handle` using `MultiByteToWideChar(CP_UTF8, ...)`).

Delegation: Haiku was unavailable this session (plan limit). DeepSeek ran the first (RED) build and
ctest and reported the exit codes and the FAIL line. It could not write to the run's log folder (a
read-only file system in its sandbox), so I ran the later build and test myself so the logs would
land there. I did not start Sonnet: the only engineering was a 35-line test and a 16-line one-file
fix, both smaller than a full request, and both were dropped once the platform blocker was clear.

## Other findings

- `src/core/ClipConsolidate.cpp` `writeWav`: `QString::fromLocal8Bit(sf_strerror(nullptr))` reports
  libsndfile's global last error, not the error for this file. This is cosmetic and was not changed.
