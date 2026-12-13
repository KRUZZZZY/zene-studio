FIXED

# Cluster 5701 - a short file read was reported as a complete measurement

## Verdict and evidence

REAL. Before the fix, `meterMeasureFile` (src/core/ControlCommandsMeterFile.cpp) looped
`while (remaining > 0)`, broke on `got <= 0`, and then went on to build the reply from
`audioInfo.frames` (the header's count) with no check that the frames were all read. A
truncated file (header intact, tail missing) or a mid-file read error therefore produced a
loudness verdict over the readable prefix, labelled with the whole file's `frames` and
`duration_seconds`.

Fix, at the cause:
- src/core/ControlCommandsMeterFile.cpp:232 `feedReportFromFile()` (new helper, moved out of
  `meterMeasureFile`) returns the number of frames it actually fed.
- src/core/ControlCommandsMeterFile.cpp:309 `meterMeasureFile` compares that with
  `audioInfo.frames` and returns a typed `ControlErrorKind::Refused` failure naming the
  readable and promised frame counts, with no partial result payload. The error kinds are a
  closed wire set, so `refused` (already used for "holds no frames") is the fit; no command was
  added.
- Callers checked: control command `meter.measure_file` (ControlCommandsMeter.cpp:263) passes the
  result through; `RenderQueue.cpp:222` already turns a not-ok result into `loudness_error`
  instead of `loudness`, so a render whose output file is short now reports the error rather than
  a partial loudness. The siblings (stereo interleaved path and the mono / wider planar path) share
  the one loop, so both are covered; the test has mono and stereo rows.
- Old behaviour for a complete file is unchanged (the row `anIntactFileIsMeasuredWhole` passes
  before and after). Not realtime code (control/command thread, file read); no audio-thread impact.
  No undo, no new command.

Regression test: tests/src/core/MeterMeasureFileShortReadTest.cpp (new, registered in
tests/CMakeLists.txt, tests/fork-sources.txt, tests/all-sources.txt). It writes a real FLAC
(deterministic noise), cuts its bytes in half, and asserts `meter.measure_file` fails with kind
Refused. Deterministic: no timing, threads or sleeps. It builds and fails on its behaviour
assertion without the fix (it uses only code that exists on the base).

## Test matrix
- normal: intact mono / stereo FLAC measured whole (frames == header count).
- failure: truncated mono / stereo FLAC -> Refused, message names frames, empty result.
- exhaustion / reconfiguration / audio-thread: not applicable (offline file reader; no
  allocation rule on this path; buffers are the same fixed-size chunk buffers as before).
- platform: round 1 called QJsonValue::toInteger() (Qt 6 only) at the test's frames assertion and broke the hosted Qt 5.15 build. Round 2 reads it through `jsonInteger()` (include/DeprecationHelper.h:106, the tree's Qt 5/6 adapter), so the assertion `QCOMPARE(<frames>, static_cast<qint64>(FrameCount))` is unchanged, still qint64, not weakened (no toInt narrowing).
- not covered: a mid-file *read error* on a file whose bytes are all present (no deterministic
  fixture); it takes the same `got <= 0` exit as the truncation, so the same check covers it.

## Commands (EXIT codes copied from the session)

| Step | Command | EXIT |
|---|---|---:|
| RED build | `cmake --build build --target MeterMeasureFileShortReadTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/build-red2.log 2>&1` | 0 |
| RED run (no fix) | `cd build/tests && ctest -R MeterMeasureFileShortReadTest --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/test-red2.log 2>&1` | 8 (2 of 6 rows fail: aTruncatedFileIsRefusedNotMeasured mono, stereo) |
| GREEN build | `cmake --build build --target zene MeterMeasureFileShortReadTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/build-green.log 2>&1` | 0 |
| GREEN run | `ctest -R MeterMeasureFileShortReadTest --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/test-green.log 2>&1` | 0 |
| Family | `ctest -R "Meter\|RealtimeExport\|RenderQueue" --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/test-family-green.log 2>&1` (11 tests, incl. ControlMeterCommands, ControlRealtimeExport, LufsMeterTest, MeterTapTest) | 0 |
| 4b save patch | `git diff -- src/core/ControlCommandsMeterFile.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/fix.patch` | 0 |
| 4b revert | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/fix.patch` | 0 |
| 4b rebuild reverted | `cmake --build build --target MeterMeasureFileShortReadTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/build-rev.log 2>&1` | 0 |
| 4b run reverted | `ctest -R MeterMeasureFileShortReadTest --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/test-rev.log 2>&1` | 8 (FAIL, as required) |
| 4b reapply | `git apply /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target zene MeterMeasureFileShortReadTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/build-reapply.log 2>&1` | 0 |
| 4b run reapplied | `ctest -R MeterMeasureFileShortReadTest --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/test-reapply.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > /home/kruzzzzy/.config/kads/zene/state/runs/5701.r1/logs/gates-3.log 2>&1` | 0 (all PASS; first two runs failed fork-sources / all-sources-reproduce because the new test file was untracked and then mis-ordered; fixed by sorted placement and `git add`) |

The 4b proof ran in the build tree whose build order was: the reverse run's first build was started
concurrently with the revert and was rerun after it; the rerun is the one recorded.

## Round 2 (review bounce: Qt 5 build)
Change: tests/src/core/MeterMeasureFileShortReadTest.cpp:45 includes DeprecationHelper.h and line 108
uses `jsonInteger(result.result.value("frames"))` instead of `.toInteger()`. Product code is unchanged.

| Step | Command | EXIT |
|---|---|---:|
| GREEN build | `cmake --build build --target zene MeterMeasureFileShortReadTest -j4 > .../5701.r2/logs/build-1.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R MeterMeasureFileShortReadTest --output-on-failure > .../5701.r2/logs/test-1.log 2>&1` | 0 |
| 4b patch | product-only `git diff c19ddf6dba~1 c19ddf6dba -- src include > .../5701.r2/logs/fix.patch`, then `git apply -R` | 0 |
| 4b RED run (fix reverted, rebuilt: build-2.log) | `ctest -R MeterMeasureFileShortReadTest --output-on-failure > .../5701.r2/logs/test-2.log 2>&1` | 8 (truncated mono and stereo fail: `'!result.ok' returned FALSE`) |
| 4b reapply | `git apply .../5701.r2/logs/fix.patch` | 0 |
| GREEN rebuild | `cmake --build build --target zene MeterMeasureFileShortReadTest -j4 > .../5701.r2/logs/build-3.log 2>&1` | 0 |
| Family GREEN | `ctest -R "Meter\|RenderQueue\|RealtimeExport" --output-on-failure > .../5701.r2/logs/test-3.log 2>&1` (11/11) | 0 |
| Qt 5 check | `python3 tests/Qt5JsonIntegerCheck.py > .../5701.r2/logs/qt5check-1.log 2>&1` (scan + compile against a Qt 5 tree) | 0 |

The round-1 rows above are from the earlier session (r1 logs). No local Qt 5 build of the test itself was
run; Qt5JsonIntegerCheck.py's Qt 5 syntax-only compile probe is the Qt 5 evidence.

## Self-check
- Fails reverted, passes with the fix: reverted tree ctest EXIT=8 (aTruncatedFileIsRefusedNotMeasured mono and stereo fail at MeterMeasureFileShortReadTest.cpp:121, log test-rev.log); fixed tree EXIT=0 (test-reapply.log). The test only calls `control::meterMeasureFile`, which exists on the base, so the red run built and failed on its assertion.
- Deterministic: the fixture is a FLAC from a fixed LCG (seed 12345) cut to half its byte length with QFile::resize; no clock, sleep, thread or race, and the temp dir is a QTemporaryDir.
- Complete: one read loop serves the stereo and the mono/wide path, so both are fixed (two test rows). Callers: ControlCommandsMeter.cpp:263 passes the result through unchanged; RenderQueue.cpp:222 already maps a not-ok result to `loudness_error`. ControlMeterCommands, ControlRealtimeExport, RealtimeExportMenuTest, LufsMeterTest, MeterTapTest all pass (test-family-green.log, 11/11).
- No collateral damage: a complete file takes the same path and returns the same payload (intact rows plus ControlMeterCommands pass); no stored data or project format is read here; nothing is added to the command registry, no limit is introduced.
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE: not applicable.

## Other findings
- None outside this finding.

Delegation: In round 2 Haiku started the red/green sequence but hit a rate limit after the reverse build; I finished the red run, reapply, rebuild and family run myself. In round 1 Haiku ran the RED and GREEN builds and ctests, the family ctest run (it built the missing family test targets), and the reverse-patch proof sequence. I read each log and wrote the test, fix, registration and this report myself.
