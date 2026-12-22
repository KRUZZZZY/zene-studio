FIXED

# Cluster 5125: Mastering reports measure the pre-encoded signal

5125: FIXED

## Decision: REAL

- `src/core/MasteringJob.cpp` (before the fix, `run()` at line 500) measured the in-memory float
  `frames` with `measureCandidate()`, and only then did `writeCandidate()` encode them at
  `m_outputSettings.getBitDepth()` (`waveFormatFor()`, `src/core/MasteringJob.cpp:94-106`: 16/24-bit
  PCM or 32-bit float). The report and its `lufsPass`/`truePeakPass` flags therefore described the
  signal before quantisation, not the file that was delivered.
- The class's own contract, `include/MasteringJob.h:112`, says "the measurement is made on the same
  bytes the file holds", so the code broke what its header promises.
- Measured RED (log `14-test-red-final.log`): with a 16-bit output, candidate `streaming-14` reported
  `-1.000000358 dBTP, -14.095093727 LUFS-I`, but its file measures `-0.999861777 dBTP,
  -14.095092773 LUFS-I`. The delivered file sits above its -1 dBTP ceiling while the report says it
  is below it.

## Fix

`src/core/MasteringJob.cpp`, new private `MasteringJob::masterCandidate()` (called from the
`run()` loop). For each candidate it masters a private copy of the render, writes the file
(`writeCandidate`, unchanged), reads the written bytes back with the existing validated loader
`readSourceMix()`, and runs `measureCandidate()` on what it read back. Every reading and pass flag
now includes the output bit depth's quantisation. If the delivered signal cannot be measured, the
job removes the file it just wrote and returns the same "produced no measurable signal" error as
before, so a failed run still leaves no candidate file. `include/MasteringJob.h`: declares the
helper and corrects the `MasteringCandidateReport::metrics` comment.

Siblings checked: `measureCandidate` and `writeCandidate` have one caller each (`run()`); the source
metrics (`m_sourceMetrics`) measure the 32-bit float source render as it was read from disk, so they
already describe file bytes. Not realtime code: `run()` is a blocking offline job on the CLI/test
thread (`include/MasteringJob.h:114-117`), never reached from the audio callback. No control
command, saved data or project format changed.

## Regression test

`tests/src/core/MasteringTest.cpp`, `MasteringTest::reportsMeasureTheEncodedFile`: runs the default
candidates at 16-bit output, re-reads each candidate file and requires the report's four readings to
equal the file's own measurement exactly (bitwise float equality; it is deterministic because the
same code measures the same decoded samples).

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5125.r1/logs)

- RED, test only, before the fix: `cmake --build build --target zene MasteringTest -j4` EXIT=0
  (`01-build-red.log`); `ctest -R '^MasteringTest$' --output-on-failure` EXIT=8 (`02-test-red.log`).
- GREEN family: `cmake --build build --target zene MasteringTest MasteringTestSourceMix
  MasteringSequenceTest MasteringReleaseGuiTest MasteringChoicesGuiTest -j4` EXIT=0
  (`15-build-green-final.log`); `ctest -R '^MasteringTest$' --output-on-failure` EXIT=0
  (`16-test-green-final.log`).
- Step 4b with the final test:
  - `git diff -- src/core/MasteringJob.cpp include/MasteringJob.h > .../logs/fix.patch && git apply -R .../logs/fix.patch`
    EXIT=0; rebuild EXIT=0 (`13-build-red-final.log`); `ctest -R '^MasteringTest$' --output-on-failure`
    **EXIT=8** (`14-test-red-final.log`: `FAIL! MasteringTest::reportsMeasureTheEncodedFile() ...
    (streaming-14 reports -1.000000358 dBTP, -14.095093727 LUFS-I; its file measures -0.999861777,
    -14.095092773)`, Totals: 18 passed, 1 failed).
  - `git apply .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (`15-build-green-final.log`);
    `ctest -R '^MasteringTest$' --output-on-failure` **EXIT=0** (`16-test-green-final.log`).
- Family: `XDG_CACHE_HOME=<scratch> ctest -R Mastering --output-on-failure` EXIT=0, 10/10 passed
  (`17-test-family-final.log`). Without `XDG_CACHE_HOME` the same command gave EXIT=8 with only
  `MasteringSequenceTest` failing (`06-test-green-family-rerun.log`): "the mastering template could
  not be written to /home/kruzzzzy/.cache/MasteringSequenceTest/...". That is because `~/.cache` is a
  read-only file system in this sandbox (`touch` failed with "Read-only file system"); it has nothing
  to do with this change. With a writable cache the test passes (`07-test-sequence-writable-cache.log`,
  EXIT=0).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  EXIT=0, RESULT: PASS (`18-feature-check.log`). An earlier run (`12-feature-check.log`, EXIT=1)
  flagged file-length on MasteringTest.cpp (508); I compacted the test and reran the RED/GREEN proof
  above with the final version.

## Self-check

- **Fails without the fix, passes with it:** with the product change reverted (`git apply -R fix.patch`, EXIT=0),
  `ctest -R '^MasteringTest$'` gave EXIT=8 with `reportsMeasureTheEncodedFile` failing
  (`14-test-red-final.log`). With the fix reapplied (`git apply fix.patch`, EXIT=0) it gave EXIT=0
  (`16-test-green-final.log`).
- **Deterministic:** no timers, sleeps or threads in the new test. It compares two pure measurements
  (`MasteringChain::measure`) of the same decoded file samples. The fixture project
  (`writeFixture`), the 16-bit output setting and the default candidates are fixed inputs. The render
  path's determinism is already asserted in this file (`aRenderDoesNotDependOnWhenTheGuiThreadRuns`,
  0 LSB delta), and the comparison is between report and file within one run.
- **At the cause and complete:** the cause is the order in the per-candidate step (measure, then
  encode). It is now encode, read back, measure, in `MasteringJob::masterCandidate()`.
  `measureCandidate()` and `writeCandidate()` each have exactly one caller (fff search:
  `src/core/MasteringJob.cpp` only). `readSourceMix()`'s other caller, `loadSourceMix()`, is
  unchanged. The report is only filled in here, so anything that reads `reports()` now gets
  delivered-file numbers. I did not trace each downstream reader individually; the control-socket
  `ControlMastering*` tests pass. The whole Mastering family passes
  (10/10, `17-test-family-final.log`).
- **No collateral damage:** no project, save format, control command or schema changed. The read-back
  uses the existing loader's limits (stereo, 44.1-192 kHz, at most 2^32 frames). A candidate file is
  always stereo at the job's own render rate, which `renderSourceMix()` already passed through the
  same loader, so no new limit can reject a legitimate candidate. On an unmeasurable candidate the
  run fails with the same error as before, and the file just written is removed, so no extra file is
  left behind. Not on the audio thread (`include/MasteringJob.h:114-117`).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is FIXED (REAL). See the Decision
  section for the evidence.

Delegation: DeepSeek ran the RED build and test (01/02) and the GREEN build plus the Mastering family
run (03/04/05). Its sandbox could not write to the log folder or `~/.cache`, so I copied its logs over
and reran the family myself. I wrote the test, the fix, did the 4b proof and ran the gates. Sonnet and
Haiku were unavailable this session (plan limit).

## Other findings

- `MasteringSequenceTest` writes its document template under `~/.cache` (the real user cache) and
  fails when that directory is read-only; it could use a test-scoped `XDG_CACHE_HOME`/temp dir. I did
  not change it here.
