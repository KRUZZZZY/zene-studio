FIXED

# cluster new-p8-284: Consolidated WAV output can fail for non-ASCII paths

new-p8-284: FIXED

Round 2. Round 1 reported BLOCKED: on Linux/Qt 6 the bug cannot happen by itself, and no committed
test went RED. The submit check sent it back ("no test added or changed"). This round adds a
deterministic Linux RED that emulates the platform condition inside the test binary, with no seam
in product code, and applies the fix that round 1 designed.

## Diagnosis: REAL (it happens on Windows)

- `src/core/ClipConsolidate.cpp:152` (before the fix), in `writeWav`:
  `SNDFILE* file = sf_open(staged.toLocal8Bit().constData(), SFM_WRITE, &info);`
- Qt 6 docs, `QString::toLocal8Bit()` (qtcore/qstring.html): "On Unix systems this is equivalent
  to toUtf8() ... On Windows the system's current code page is used". Characters the code page
  cannot hold "may be suppressed or replaced".
- libsndfile `psf_open_handle` on Windows (https://raw.githubusercontent.com/libsndfile/libsndfile/master/src/file_io.c)
  reads the narrow path with `MultiByteToWideChar (CP_UTF8, ...)` and then calls `CreateFileW`. So the
  ANSI bytes from `toLocal8Bit()` are read as UTF-8, and a non-ASCII destination fails or names a
  different file. Meanwhile `QDir::mkpath` (`ClipConsolidate.cpp:137`) and `installWav`'s
  `QFile::rename` use Qt's wide API and work. This is exactly the finding.

## Fix (`src/core/ClipConsolidate.cpp`, `writeWav`)

The staged file is now opened by Qt (`QFile stagedFile(staged); stagedFile.open(QIODevice::WriteOnly)`,
which uses the wide API on Windows). Its descriptor goes to `sf_open_fd(stagedFile.handle(),
SFM_WRITE, &info, SF_FALSE)`, the pattern the other descriptor-based writers already use
(`src/core/ControlCommandsSampleStereo.cpp:79`, `src/core/BounceInPlace.cpp:504`,
`src/core/LibraryCellAudio.cpp:139`, `src/core/RetroAudioCapture.cpp:314`,
`src/core/VideoAudioExtract.cpp:142`, `src/core/audio/AudioFileWave.cpp:149`). The `QFile` is closed
after `sf_close`, and a close error counts as a failed write. A failed open reports
`stagedFile.errorString()`. The staged-then-install design (`installWav`) does not change: the
destination is still never opened directly, and a failed write still removes the staged file.

Callers and siblings: `writeWav`'s only caller is `ClipConsolidate::render`, which
`clip.consolidate` calls on the main thread. Nothing here runs on the audio thread, and no
command, schema or saved-data format changed. Other narrow-path `sf_open` callers in `src/` are
separate code paths that this finding does not name; they are listed under Other findings and were
not changed. (Round 1 wrongly said ClipConsolidate was the only one; that search had looked only
for `sf_open_fd`.)

## Regression test

`tests/src/core/ClipConsolidateTest.cpp`, `aNonAsciiDestinationIsWrittenWhereTheNarrowPathApiCannotNameIt`:
consolidates a clip at level 0.5 to `m_dir/"Ünïcødé 日本語/été 音.wav"`, then checks:
- `rendered.ok`;
- the file exists at that exact path;
- no `*.part.*` file is left behind;
- loading the file into a new clip gives level 0.5.

The seam lives entirely in the test. On Linux, the test executable defines its own `extern "C"
sf_open`. The production objects (`lmmsobjs`) are linked into the test binary, so ELF symbol
resolution uses the executable's definition instead of libsndfile's. It behaves like libsndfile
(`open()` with libsndfile's flags, then `sf_open_fd(fd, mode, info, SF_TRUE)`). The one difference:
while a `NarrowPathsAsciiOnly` scope is active, it refuses a non-ASCII narrow path, as a Windows code
page does. On other platforms the stand-in is not compiled and the real narrow API is what gets
tested, so on MSVC the same test is the natural regression. It is deterministic: no timing, sleeps
or threads; the seam is a scoped boolean. It adds no skip.

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-284.r2/logs`)

- RED, test added and product unchanged:
  `cmake --build build --target zene ClipConsolidateTest -j4 > logs/01-build-red.log 2>&1` -> EXIT=0;
  `cd build/tests && ctest -R ClipConsolidateTest --output-on-failure > logs/02-test-red.log 2>&1` -> EXIT=8.
  Output: `FAIL! : ClipConsolidateTest::aNonAsciiDestinationIsWrittenWhereTheNarrowPathApiCannotNameIt() 'rendered.ok' returned FALSE. (cannot write .../Ünïcødé 日本語/été 音.wav: No Error.)`,
  `Totals: 16 passed, 1 failed, 0 skipped`. The 16 other tests in the file pass, which shows the
  stand-in `sf_open` forwards correctly.
- GREEN, fix applied: `cmake --build build --target zene ClipConsolidateTest -j4 > logs/03-build-green.log 2>&1` -> EXIT=0;
  `cd build/tests && ctest -R ClipConsolidateTest --output-on-failure > logs/04-test-green.log 2>&1` -> EXIT=0.
- 4b, fix reverted:
  `git diff -- src/core/ClipConsolidate.cpp > logs/fix.patch && git apply -R logs/fix.patch` -> EXIT=0;
  `cmake --build build --target zene ClipConsolidateTest -j4 > logs/05-build-4b-red.log 2>&1` -> EXIT=0;
  `cd build/tests && ctest -R ClipConsolidateTest --output-on-failure > logs/06-test-4b-red.log 2>&1` -> **EXIT=8**,
  with the same FAIL line and `Totals: 16 passed, 1 failed`.
- 4b, fix reapplied: `git apply logs/fix.patch` -> EXIT=0;
  `cmake --build build --target zene ClipConsolidateTest -j4 > logs/07-build-4b-green.log 2>&1` -> EXIT=0;
  `cd build/tests && ctest -R ClipConsolidateTest --output-on-failure > logs/08-test-4b-green.log 2>&1` -> **EXIT=0**
  (`100% tests passed out of 1`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/09-feature-check.log 2>&1` -> EXIT=0.
  Every gate PASSES (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length).

Registration: `src/core/ClipConsolidate.cpp` is already in `tests/fork-sources.txt`. The test
file's change is recorded in `tests/upstream-modifications.txt`, following that file's existing
entries for this test.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it:** step 4b above.
  With the fix reverted, ctest EXIT=8 (`06-test-4b-red.log`); with it reapplied, EXIT=0 (`08-test-4b-green.log`).
- **Deterministic:** the seam is the test binary's own `sf_open` stand-in, gated by the scoped
  `NarrowPathsAsciiOnly` boolean. The test uses a fixed path and a synthetic 0.5 take, with no wall
  clock, sleeps, threads or races.
- **At the cause and complete:** the narrow `toLocal8Bit()` path was the cause, and the file is now
  opened by Qt and handed over as a descriptor. `writeWav` has one caller (`ClipConsolidate::render`).
  Its failure paths (open fails, `sf_open_fd` fails, the write or close fails) all still remove the
  staged file and leave the destination untouched. The existing
  `aFailedWriteKeepsTheFileThatWasAtTheDestination` test still passes (ctest EXIT=0). Narrow-path
  callers in other subsystems are listed below and were not changed; they are separate findings.
- **No collateral damage:** no project format, saved data, command, schema or limit changed. The
  output format (stereo float WAV) and the staging/install sequence are unchanged. The whole
  ClipConsolidateTest family passes.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the bug is real (see Diagnosis).

Delegation: Sonnet and Haiku were unavailable this session (plan limits). I did not use DeepSeek this
round: in round 1 it could not write to the run's log folder (a read-only file system in its
sandbox), so I ran the builds and tests myself so that every log lands in the log folder.

## Other findings

Other product callers that pass a narrow path to `sf_open` (the same Windows non-ASCII risk). They
are not changed here:
- `src/core/BounceInPlace.cpp:466`, `:550` (`toLocal8Bit`, read)
- `src/core/RenderQueue.cpp:139` (`toLocal8Bit`, write)
- `src/core/BrowserMetadata.cpp:150`, `src/core/BrowserPeakCache.cpp:164` (an encoded narrow path, read)
- `src/core/ControlCommandsMeterFile.cpp:215`, `src/core/ControlStemSource.cpp:67`,
  `src/core/MasteringJob.cpp:71`, `src/core/ControlCommandsRenderRealtime.cpp:152`,
  `src/core/TakeRecorder.cpp:127` (`QFile::encodeName`, which is the ANSI code page on Windows)
- `src/core/audio/AudioFileFlac.cpp:68`

Also, `writeWav` reports `sf_strerror(nullptr)` (libsndfile's global last error), which can say
"No Error." for a failed open, as the RED output shows.
