FIXED

# Cluster new-p9-353 — "Patman trusts loop bounds from the patch file"

`plugins/Patman/Patman.cpp:488` now uses a patch-declared loop only when it fits
the sample it belongs to. `PatmanInstrument::loadPatch()` read `loop_start` and
`loop_end` out of the GF1 sample header and passed them straight to
`Sample::setLoopStartFrame()` / `setLoopEndFrame()` (base commit `3436a808b`,
`plugins/Patman/Patman.cpp:476-480`). Nothing between the file and the buffer
checked them, and `Sample`'s own render loop trusts them.

## Decision: REAL

Evidence on this tree (`git show HEAD:plugins/Patman/Patman.cpp` for the
pre-fix lines, the rest at HEAD):

- `include/Sample.h:129-130` — the two setters store the frame indices raw; no
  clamp, no comparison against `m_buffer->size()`.
- `src/core/Sample.cpp:30-37` — a fresh `Sample` starts with
  `m_loopStartFrame = 0`, `m_loopEndFrame = m_buffer->size()`, so the defaults
  are the whole sample and are always inside it.
- `src/core/Sample.cpp:220-226` (`Sample::render`, `case Loop::On`) — the only
  bound applied while looping is `m_loopEndFrame`; unlike `Loop::Off`
  (`:217-218`, bounded by `m_endFrame`) there is no check against the buffer.
- `src/core/Sample.cpp:243-245` — every rendered frame reads
  `m_buffer->data()[state->m_frameIndex]` at the index the loop arm just
  produced.
- `plugins/Patman/Patman.cpp:238-239` — `playNoteImpl()` hands the note to
  `Sample::play(..., Loop::On, ...)` whenever the instrument's Loop toggle is
  on, so those indices are reached on the render thread.

A looping patch that declares `loop_end` past its sample therefore makes the
render thread read `m_buffer->data()[frames .. loop_end-1]`: an out-of-bounds
read. A loop with `loop_start >= loop_end` is the second half of the same
defect — the cursor never wraps back and walks off the end as well (or, with
`loop_start > frames`, starts past the end). The finding's confidence was
"low"; the code above shows the wrapper it suspected does not exist.

## The fix (cause, smallest change)

- `plugins/Patman/Patman.cpp:105-115` — new `loopFitsSample(loopStart, loopEnd,
  frames)`: `loopStart < loopEnd && loopEnd <= frames`. Pure comparison, no
  allocation, no locking, no logging.
- `plugins/Patman/Patman.cpp:488-492` — the two setters run only when that
  predicate holds. A rejected loop is not "clamped to something else": the
  `Sample` keeps the constructor's default loop, which is the whole sample and
  therefore always inside the buffer (`src/core/Sample.cpp:30-37`). The load
  itself still succeeds — a malformed loop must not throw away a patch whose
  samples are otherwise fine.

The check runs once per declared sample while `loadPatch()` parses the file on
the control thread (`setFile()` → `loadPatch()`), so nothing is added to the
render path: `Sample::render`, `playNoteImpl()` and the rest of the audio-thread
code are unchanged.

## Test matrix (step 3)

| Path | Assertion | Result |
| --- | --- | --- |
| normal | a loop inside the sample (frames 1..3 of 4) reaches the `Sample` exactly as declared | `AudioPluginTest.cpp:981-984` |
| failure | `loop_end` 1000 on a 4-frame sample: the `Sample` keeps `0..4` | `AudioPluginTest.cpp:968-972` |
| failure | inverted loop (start 3, end 2): the `Sample` keeps `0..4` | `AudioPluginTest.cpp:974-978` |
| reconfiguration | the same instrument loads a second and a third patch through the `setFile` slot; each new bank is checked (the loop above) | `AudioPluginTest.cpp:952-966` |
| exhaustion | zero-frame sample: `loopEnd <= 0` cannot hold with `loopStart < loopEnd`, so the guard rejects, and `Sample::play()` returns false for an empty buffer (`src/core/Sample.cpp:102`) — nothing is rendered | reasoned from code, not separately tested |
| audio thread | no allocation, lock, wait or log added; the guard is a comparison executed at load time | `Patman.cpp:112-115`, `488` |
| platforms | no platform-specific code touched (the Windows `patchFileTell`/`_fseeki64` block is untouched); the only build evidence this box can give is the Linux build below | build logs below |

## Regression test

`tests/src/plugins/AudioPluginTest.cpp:933` —
`AudioPluginTest::patmanLoopBoundsStayInsideTheLoadedSample()` (declared at
`:427`), the existing Patman test file, next to
`clearingPatmanPatchReleasesItsSampleBank()` and
`patmanPatchLoadWaitsForTheRenderPeriod()`. It loads the shipped `libpatman`
module (the file's established pattern), writes three looping GF1 patches into
a temporary directory, loads each through the `setFile` slot and reads the loop
bounds of the `Sample` the bank then holds (allowed by the existing
`LMMS_TESTING` friend, `plugins/Patman/Patman.h:121`). The shared fixture
`makeSingleSamplePatch()` gained the modes byte and the two loop offsets
(`:167-192`) and `PatchSampleFrames` was added at `:148-149`.

Determinism: the test builds its own patch bytes, so every input is injected;
there is no clock, no sleep, no thread and no ordering assumption.

## Commands and results (each row's log is in `new-p9-353.r1/logs`)

| Log | Command | Exit |
| --- | --- | --- |
| `build-1.log` | `cmake --build build --target AudioPluginTest -j4` (baseline, before any change) | 0 |
| `test-1.log` | `cd build/tests && ctest -R "^AudioPluginTest$" --output-on-failure` (baseline) | 0 (1/1 passed) |
| `build-2.log` | `cmake --build build --target AudioPluginTest -j4` (test added, product unchanged) | 0 |
| `test-2.log` | `cd build/tests && ctest -R "^AudioPluginTest$" --output-on-failure` — **RED** | 8 |
| `build-3.log` | `cmake --build build --target AudioPluginTest PatmanLoadTest -j4` (fix applied) | 0 |
| `test-3.log` | `cd build/tests && ctest -R "^(AudioPluginTest|PatmanLoadTest)$" --output-on-failure` — **GREEN** | 0 (2/2 passed) |
| `test-4.log` | `cd build/tests && ./AudioPluginTest patmanLoopBoundsStayInsideTheLoadedSample` — `PASS   : AudioPluginTest::patmanLoopBoundsStayInsideTheLoadedSample()` | 0 |
| `step4b-reverse.log` | `git diff -- plugins/Patman/Patman.cpp > .../logs/fix.patch` | 0 |
| `step4b-reverse.log` | `git apply -R .../logs/fix.patch` | 0 |
| `build-4.log` | `cmake --build build --target AudioPluginTest PatmanLoadTest -j4` (fix reverted) | 0 |
| `test-5.log` | `cd build/tests && ctest -R "^(AudioPluginTest|PatmanLoadTest)$" --output-on-failure` — **RED** | 8 |
| `step4b-restore.log` | `git apply .../logs/fix.patch` | 0 |
| `build-5.log` | `cmake --build build --target AudioPluginTest PatmanLoadTest -j4` (fix restored) | 0 |
| `test-6.log` | `cd build/tests && ctest -R "^(AudioPluginTest|PatmanLoadTest)$" --output-on-failure` — **GREEN** | 0 (2/2 passed) |
| `gates-1.log` | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (3 changed files, before the report) — `RESULT: PASS` | 0 |
| `gates-2.log` | same command with the report in place (4 changed files) — `RESULT: PASS`, every gate PASS | 0 |
| `gates-3.log` | same command after the first report correction (4 changed files) — `RESULT: PASS` | 0 |
| `gates-4.log` | same command after the second report correction — `RESULT: PASS`, every gate PASS | 0 |
| `gates-5.log` | same command on the tree of commit `30a89aaa` — `RESULT: PASS`, every gate PASS | 0 |
| `test-7.log` | `cd build/tests && ./AudioPluginTest` (whole binary, fixed tree) — `Totals: 29 passed, 0 failed, 0 skipped, 0 blacklisted` | 0 |
| `submit-1.log` | pre-submit check before the commit/report existed (`5 item(s) to fix`) | 1 |
| `submit-2.log` | `python3 .../submit_check.py <worktree> new-p9-353` after the commit — `RESULT: PASS - submit` | 0 |
| `submit-3.log` | same completion check after the report correction — `RESULT: PASS - submit` | 0 |
| `submit-4.log` | same completion check after the second correction — `RESULT: PASS - submit` | 0 |
| `submit-5.log` | same completion check on the tree of commit `30a89aaa` — `RESULT: PASS - submit` | 0 |

The RED output, verbatim from `test-2.log` and `test-5.log`:

```
FAIL!  : AudioPluginTest::patmanLoopBoundsStayInsideTheLoadedSample() Compared values are not the same
   Actual   (beyond->loopEndFrame())             : 1000
   Expected (static_cast<int>(PatchSampleFrames)): 4
```

`test-5.log` is the same assertion with the product diff reversed, and
`PatmanLoadTest` passed in that run, so only the new regression reacts to the
fix.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with
  it (exit codes)."** Reverted (`git apply -R fix.patch`, exit 0), rebuilt
  (`build-4.log`, exit 0), ran (`test-5.log`): exit 8, the assertion above
  failed. Restored (`git apply fix.patch`, exit 0), rebuilt (`build-5.log`,
  exit 0), ran (`test-6.log`): exit 0, 2/2 passed. Before the fix existed at
  all, `test-2.log` was also exit 8; `test-1.log` (baseline) was exit 0.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** It
  injects its own patch bytes: header, one sample header with `loop_start`,
  `loop_end` and the `MODES_LOOPING` byte, four sample bytes
  (`AudioPluginTest.cpp:952-966`, fixture at `:167-192`). No clock, sleep,
  thread, timeout or ordering. The only environmental input is the module path
  `SYNTHETIC_PLUGIN_PATH`, exactly as the two neighbouring Patman tests use it.
- **"The fix is at the cause and complete: every caller and sibling checked."**
  The two setters have exactly one caller in the tree — this block
  (`plugins/Patman/Patman.cpp:490-491`). The other writers of loop points do not
  take file data: `Sample::setBuffer()` writes the whole-buffer defaults
  (`include/Sample.h:137-144`), and `Sample::setAllPointFrames()`
  (`include/Sample.h:131`) has two callers:
  `plugins/AudioFileProcessor/AudioFileProcessor.cpp:589` (points derived from
  0..1 models scaled by `sampleSize()`, so they cannot exceed it) and
  `src/core/ClipAudioLoop.cpp:205-206` (the clip audio loop, with its own edit
  validation). Neither reads a third-party file, so nothing else needed the
  check. The defaults a rejected loop falls back to are the constructor's
  (`src/core/Sample.cpp:30-37`): start 0, end `m_buffer->size()`.
- **"No collateral damage."** A well-formed loop is set exactly as before
  (`inside` case, `AudioPluginTest.cpp:981-984`); a full-sample loop
  (`loop_start == 0 && loop_end == frames`) is byte-identical to the defaults,
  so it is unaffected. No saved data changes: projects store the patch path,
  not loop bounds (`PatmanInstrument::saveSettings`), so old projects load as
  before. No shared limit was added — the predicate is per sample, and a
  multi-sample patch keeps every sample it parsed. The existing
  `PatmanLoadTest` (truncated/oversized payloads, render-period handoff) and the
  other 26 `AudioPluginTest` functions still pass: `test-7.log` runs the whole
  binary, `Totals: 29 passed, 0 failed, 0 skipped, 0 blacklisted`, exit 0 (27 test
  functions, one of them the new one, plus `initTestCase`/`cleanupTestCase`).
  The one intended behaviour change: a patch whose loop does not fit its sample
  now loops the whole sample instead of reading past the buffer.
- **"ALREADY-FIXED / FALSE-POSITIVE: the code that shows it."** Not applicable;
  the verdict is REAL and the code is cited above.
- Registration: `plugins/Patman/Patman.cpp` and
  `tests/src/plugins/AudioPluginTest.cpp` are inherited files, so both got a
  new line in `tests/upstream-modifications.txt` (cluster new-p9-353). No new
  file was added, so `tests/fork-sources.txt` is unchanged; `gates-1.log`
  reports `PASS fork-sources`, `PASS all-sources-reproduce`,
  `PASS no-upstream-regression`, `PASS no-tautology`, and complexity/file-length
  report "no new item in your files".

## Files committed

- `plugins/Patman/Patman.cpp`
- `tests/src/plugins/AudioPluginTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p9-353.md`

## Other findings

- `Sample::render`'s `Loop::On` arm (`src/core/Sample.cpp:220-226`) has no
  defensive bound of its own; its contract is that callers pass frame indices
  inside the sample. After this fix every in-tree caller does. Adding a clamp
  there would change the shared render path used by previews, the metronome and
  the clip audio loop, so it is not done here.
- Not investigated, out of scope: `MODES_PINGPONG` and `MODES_REVERSE` in the
  patch's modes byte are parsed but never used by Patman; playback is always
  `Loop::On`/`Loop::Off` and forward.
