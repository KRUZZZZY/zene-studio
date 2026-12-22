FIXED

# Cluster new-p16-223-port — the render test's silence check always saw the WAV header (port of `9bcd4e15c3`)

Finding: "Port: Render test's silence check always sees the WAV header".

## Verdict and evidence

**REAL, fixed by porting commit `9bcd4e15c3` ("fix(test): measure the render's
WAV payload, not the file, for silence (cluster new-p16-223)"), adapted to this
branch.** That commit exists in this repository on branch
`bugs/qwen-new-p16-223` (`git branch --contains 9bcd4e15c3`) and is not an
ancestor of this branch's HEAD (`git merge-base --is-ancestor 9bcd4e15c3 HEAD`
did not succeed), so the defect was still present here.

Before the port, `tests/src/core/SessionSchedulerRenderTest.cpp:246` asserted
non-silence by comparing the whole WAV file against zero bytes:

```cpp
QVERIFY2( first != QByteArray( first.size(), '\0' ), "the render is silent" );
```

A WAV file can never equal an all-zero buffer of its own length: it starts with
a nonzero `RIFF`/`WAVE` header. So the assertion was true for every file the
export wrote — a render containing only silence passed it. The neighbouring
`first == second` determinism check cannot cover this: two silent renders
differ from each other (in header fields) just as well as two sounding ones.

The intended contract is already written down twice in this suite, in the two
sibling session renders:

- `tests/src/core/SessionPlaybackRenderTest.cpp:82` `pcmData()` and `:96`
  `isSilent()`, whose comment says it exactly: *"Measured on the PAYLOAD, not
  the file: a WAV header is never all-zero bytes, so a whole-file comparison
  would report silence as sound."*
- `tests/src/core/SessionTransitionsTest.cpp:147` `isSilent()`, the same
  data-chunk payload check, used at `:223`-`:237` in both directions.

Both sibling tests pass on this branch (family run below), which also shows
the payload check itself is sound on this export path.

## The port, adapted to this branch

The upstream/original commit (`9bcd4e15c3`) added a simple `pcmData()` plus
`isSilent()`, changed the assertion to `!isSilent(first)`, added
`silenceIsMeasuredOnTheAudioNotTheHeader`, and gave `buildFixture()` a
`silent` parameter that was its only parameter. On this branch the file has
since gained (cluster new-p14-306) a stronger `pcmData()` and a
`buildFixture(bool withSessionAudio)` whose existing `true` call means
"give the launched cell audio of its own". The port therefore:

- `tests/src/core/SessionSchedulerRenderTest.cpp:165-180` — adds `isSilent()`
  reusing the existing `pcmData()` at `:145` (which, unlike the original's
  simple version, bounds the payload by the `data` chunk's declared size at
  `:152-155`). No duplicate `pcmData()` is added.
- `:270` — the render assertion is now
  `QVERIFY2( !isSilent( first ), "the render is silent" )`.
- `:281` `silenceIsMeasuredOnTheAudioNotTheHeader()` — the regression test
  from the original commit, unchanged in substance.
- `:388` `buildFixture( bool withSessionAudio = false, bool silent = false )`
  — `silent` is a second parameter so the existing
  `buildFixture(/*withSessionAudio=*/true)` call in
  `launchedCellAudioIsInTheRender` keeps its meaning; `:398-399` zeroes the
  arrangement buffer when `silent`.
- `tests/upstream-modifications.txt:2264` — appends the
  `cluster new-p16-223-port` reason to this already-registered inherited test
  file's line (same registration the original commit made, renamed for the
  port). The file already existed in `tests/all-sources.txt`; no new file.

No product code changed: this finding is the test's own proof value. Nothing
was added to the audio thread, no control command, undo untouched.

## Regression test

`SessionSchedulerRenderTest::silenceIsMeasuredOnTheAudioNotTheHeader`
(`tests/src/core/SessionSchedulerRenderTest.cpp:281`) builds the fixture with
an all-zero clip, renders it through the real export path
(`ProjectRenderer`), and asserts:

1. the file is not empty;
2. the `data` payload is not empty (there is audio to measure, so a truncated
   export fails loudly instead of reading as silence);
3. `isSilent()` says the payload is silent — this is the assertion that fails
   with the old whole-file check;
4. the file still differs from an all-zero buffer of its length, i.e. the
   header is nonzero — this documents why the old check could never fail.

Measured by the test's own `qInfo` on the RED and GREEN runs:
`silent render bytes=302176 pcm=302080` (a 96-byte header, then 302080 payload
bytes, all zero) — the same numbers the original commit recorded.

## Test matrix

| path | how it is covered | result |
|---|---|---|
| normal (sounding fixture) | `renderWithNothingLaunchedIsByteIdenticalAcrossRuns` asserts `!isSilent(first)` at `:270` on two renders and `first == second` | PASS (`test-3-green.log`, `test-5-4b-green.log`, `test-6-family.log`) |
| failure (the bug) | `silenceIsMeasuredOnTheAudioNotTheHeader` at `:281`; fails with the whole-file checker | FAIL exit 8 before the fix (`test-2-red.log`, `test-4-4b-red.log`), PASS exit 0 after |
| empty / short payload | `isSilent()` returns true for an empty payload (`:168-171`); the new test asserts the payload is non-empty first (`:288`) | PASS |
| reconfiguration | the fixture is rebuilt per test (`buildFixture()` clears the project), so sounding → silent → sounding in one binary is exercised by the five slots | PASS |
| audio-thread constraints | test-only change; nothing added to `src/`. `stoppedPeriodDoesNotAllocateOnRenderThread` still passes with `allocations=0` | PASS (`test-3-green.log`) |
| supported platforms | C++20, Qt 5.15/6 compatible API only (`QByteArray::indexOf(const char*, int)`, `mid(int, int)`, `qFromLittleEndian` already used by the existing `pcmData()`); no POSIX paths, no platform ifdefs | builds EXIT 0 (GCC 16.2.1, Qt 6.12.0) |

## Commands and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-223-port.r2/logs/`.
Builds ran with `-j4`; worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-223-port`,
pre-fix base commit `c0482f9ec4`. The `zene` product binary was not rebuilt for
this test-only change; the family run (which includes `ControlSessionTransitions`,
driving the pre-built `zene`) passes against it.

| # | command (cwd = worktree; tests run from `build/tests`) | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target SessionSchedulerRenderTest -j4` (baseline) | 0 | `build-1-baseline.log` |
| 2 | `ctest -R '^SessionSchedulerRenderTest$' --output-on-failure` (baseline) | 0 | `test-1-baseline.log` |
| 3 | `cmake --build build --target SessionSchedulerRenderTest -j4` (RED: test added, checker still whole-file) | 0 | `build-2-red.log` |
| 4 | `ctest -R '^SessionSchedulerRenderTest$' --output-on-failure` (RED) | **8** | `test-2-red.log` |
| 5 | `cmake --build build --target SessionSchedulerRenderTest -j4` (GREEN) | 0 | `build-3-green.log` |
| 6 | `ctest -R '^SessionSchedulerRenderTest$' --output-on-failure` (GREEN) | 0 | `test-3-green.log` |
| 7 | `git diff -- tests/src/core/SessionSchedulerRenderTest.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch` (step 4b, against the staged RED intermediate) | 0 (`DIFF_EXIT=0`, `REVERSE_APPLY_EXIT=0`) | `step4b-reverse.log`, `fix.patch` |
| 8 | `cmake --build build --target SessionSchedulerRenderTest -j4` (fix reverted) | 0 | `build-4-4b-red.log` |
| 9 | `ctest -R '^SessionSchedulerRenderTest$' --output-on-failure` (fix reverted) | **8** | `test-4-4b-red.log` |
| 10 | `git apply …/logs/fix.patch` (step 4b forward) | 0 (`APPLY_EXIT=0`) | `step4b-forward.log` |
| 11 | `cmake --build build --target SessionSchedulerRenderTest -j4` (fix restored) | 0 | `build-5-4b-green.log` |
| 12 | `ctest -R '^SessionSchedulerRenderTest$' --output-on-failure` (fix restored) | 0 | `test-5-4b-green.log` |
| 13 | `cmake --build build --target SessionSchedulerTest SessionPlaybackRenderTest SessionTransitionsTest -j4` | 0 | `build-6-family.log` |
| 14 | `ctest -R 'SessionScheduler\|SessionPlaybackRender\|SessionTransitions' --output-on-failure` | 0 (5/5) | `test-6-family.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` |

The failure seen with the fix reverted (`test-4-4b-red.log:18-19`, identical in
`test-2-red.log`):

```
FAIL!  : SessionSchedulerRenderTest::silenceIsMeasuredOnTheAudioNotTheHeader() 'isSilent( silent )' returned FALSE. (an all-zero clip was reported as audio above zero)
   Loc: [../../tests/src/core/SessionSchedulerRenderTest.cpp(273)]
```

(`:273` is that line's number in the RED intermediate; it is `:291` after the
fix lengthens `isSilent()`.)

`fix.patch` (kept in the log folder) changes only `isSilent()`'s body and the
one assertion line. Why the patch is the test file: the bug is the check
inside the test, and there is no product file in it. The patch was produced
with `git diff` against an index that already held the new test with the old
whole-file checker (`isSilent` defined as
`wav == QByteArray(wav.size(), '\0')`), so `git apply -R` reverts exactly the
fix and keeps the regression test compilable and failing — which is what
makes the RED run prove the test catches the bug. The RED intermediate was
staged with `git add tests/src/core/SessionSchedulerRenderTest.cpp` (exit 0)
before the GREEN edits were made in the working tree.

Gates (`feature-check-1.log`), `RESULT: PASS`, `EXIT=0`:

```
feature-check kads-new-p16-223-port (base c0482f9ec, 2 changed files; ...)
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

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it (exit codes).** Reverted with `git apply -R …/logs/fix.patch` (EXIT 0,
  `step4b-reverse.log`: `DIFF_EXIT=0`, `REVERSE_APPLY_EXIT=0`), rebuilt
  (EXIT 0, `build-4-4b-red.log`), ran
  `ctest -R '^SessionSchedulerRenderTest$'`: EXIT **8**, the only failure being
  `silenceIsMeasuredOnTheAudioNotTheHeader` (`test-4-4b-red.log`). Restored
  with `git apply …/logs/fix.patch` (EXIT 0, `step4b-forward.log`), rebuilt
  (EXIT 0, `build-5-4b-green.log`), ran: EXIT **0**
  (`test-5-4b-green.log`). The same test also failed at RED before the fix was
  written (EXIT 8, `test-2-red.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The
  fixture is an in-memory `SampleBuffer` whose samples are integer-derived
  (`(f*7)%101-50)/128`, and the silent variant is the same buffer zeroed; there
  is no plugin, no file input and no timer. Each render is synchronous:
  `ProjectRenderer::startProcessing()` then `wait()` joins the renderer thread.
  `initTestCase` stops the dummy device thread (`:229`), so nothing renders
  concurrently. Output settings are fixed constants (44100 Hz, 16-bit, stereo).
  No `QSKIP`/`QEXPECT_FAIL`/skip of any kind was added.
- **The fix is at the cause and complete.** The one silence assertion in this
  file (`:270`) and the new test (`:291`) both go through the single
  `isSilent()` at `:165`; `pcmData()` at `:145` is its only data source, shared
  with `leftSigns()`. The two sibling session render tests already use the
  identical payload check (`SessionPlaybackRenderTest.cpp:82`/`:96`,
  `SessionTransitionsTest.cpp:147`); both pass unchanged (5/5 family,
  `test-6-family.log`). The existing `pcmData()` on this branch is stronger
  than the original commit's (it bounds by the declared chunk size), and the
  port reuses it rather than duplicating it. Three other test files still
  compare whole files against zero bytes — listed under Other findings, not
  touched here because they are outside this finding's file, exactly as the
  original commit left them.
- **No collateral damage.** No product code, no save/load path, no limit and
  no check added; the only code this change can affect is the test binary.
  `buildFixture()`'s default arguments preserve every existing call's meaning
  (`buildFixture()`, `buildFixture(true)`), verified by the 5/5 family run
  including `ControlSessionTransitions` against the pre-built `zene`
  (EXIT 0, `test-6-family.log`). No control command was added or changed, so
  the `ControlCommandsSnapshot` canary is untouched; undo is untouched.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is
  FIXED, and the pre-port whole-file assertion at
  `SessionSchedulerRenderTest.cpp:246` (base `c0482f9ec4`) plus the RED exit 8
  are the evidence it was real on this branch. It was already fixed on
  `bugs/qwen-new-p16-223` by `9bcd4e15c3`, which is precisely why this job is a
  port.
- **Realtime.** Test-only change; nothing added under `src/` or `include/`.
  The test's render runs on `ProjectRenderer`'s own thread joined by `wait()`;
  `stoppedPeriodDoesNotAllocateOnRenderThread` still measures
  `allocations=0` (`test-3-green.log`). TSan does not run on this box; the
  change introduces no shared state at all.
- **Completion check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py
  <worktree> new-p16-223-port` -> `RESULT: PASS - submit`, EXIT 0, every
  mechanical row PASS (commits on the branch, working tree clean, report,
  tests added or changed, gates) (`submit-check-2.log`); the
  `feature_check.py` gate table is `RESULT: PASS`, EXIT 0
  (`feature-check-1.log`). The five ASK items above are answered in this
  section with the exit codes and file:line evidence cited there.

## Other findings (not fixed here)

- The same weak whole-file silence check exists in three other test files,
  in exactly the original commit's words: `tests/src/core/ClipFadesRenderTest.cpp:195`,
  `tests/src/core/PatcherCommandsTest.cpp:353`, `tests/src/core/VcaGroupTest.cpp:618`
  (each `QVERIFY2(... != QByteArray(..., '\0'), "the render is silent")`).
  Same defect class, different files; out of this cluster's scope (the ported
  commit is `SessionSchedulerRenderTest.cpp` only), and each would need its
  own verdict and red/green run. Worth a follow-up lane reusing the same
  `pcmData`/`isSilent` helper shape.
- The original commit's report noted `ControlSessionTransitions` failing in
  its author's environment on instrument-dependent checks (pre-built `zene`,
  plugin directory not discoverable). On this box and branch that test passes
  (5/5 family, `test-6-family.log`), so there was nothing to port there.
