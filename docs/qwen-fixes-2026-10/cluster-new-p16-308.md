FIXED

## cluster new-p16-308 - Bounce result tick conversion can overflow `tick_t`

**Verdict: REAL** - the conversion has no range check, and the value it converts is caller/boundary
controlled. Latent at the shipped command surface (numbers below), reachable through the public
engine API's own input domain. Fixed at the cause with a saturation guard, plus one shared helper for
the second call site that had the same defect.

### What the code did

`src/core/BounceInPlace.cpp:228` before this change:

```cpp
if (!tempoMapInForce(map)) { return start + static_cast<tick_t>(std::llround(frames / framesPerTick)); }
```

`start` is a `tick_t` (int32), so the sum of two int32 values is signed overflow (undefined), and the
double -> `tick_t` cast of the rounded span is implementation-defined: a span wider than `tick_t` reads
back as a negative `Result::range.end`, i.e. a range that ends before the tick it was measured from.
The opposite direction, `BounceInPlace::framesBetweenTicks` (`src/core/BounceInPlace.cpp:332`), was
already widened to `qint64` for exactly this class of overflow (cluster new-p16-307,
`tests/upstream-modifications.txt:5806`).

The same unchecked narrowing existed a second time, for the bus freeze - the sibling the finding did
not name - at `src/core/MixerBusFreeze.cpp:143-144` before this change:

```cpp
result.range.end = static_cast<tick_t>(std::llround(
    static_cast<double>(std::max<qint64>(result.frames, 0)) / Engine::framesPerTick(prepared.sampleRate)));
```

### Reachability, stated honestly

- The shipped bounce/freeze commands cannot even ask for a range at the tick limit:
  `MaxSongLength = 9999 * DefaultTicksPerBar` = 1,919,808 ticks (`include/Song.h:81`), and
  `src/core/ControlBounceSupport.cpp:82-84` refuses `end > MaxSongLength`.
- `wavFrameCount` cannot be inflated by a corrupt render output: libsndfile clamps a WAV's declared
  data length to the bytes actually present. Probe (this session), a 244-byte file whose header
  declares a 4,294,967,040-byte data chunk:
  `sndfile-info probe-riff.wav` -> `data : 4294967040 (should be 200)` and `Frames : 100`.
- A genuine render therefore overflows only past 2^31 ticks: ~55 days of audio at 140 bpm, ~8 days at
  `MaxTempo` 999. No product render reaches that, and the trimmed path is self-consistent
  (`prepareRenderTracks` derives the frame window from the range at `src/core/BounceInPlace.cpp:404-407`).
- The API's own input domain does reach it: `prepareRenderTracks` accepts any `sampleRate > 0`
  (`src/core/BounceInPlace.cpp:376`, `sampleRate <= 0` is the only rate check) and any `Range` of
  `tick_t`, and `tickAfter` converts the frame count the file actually holds. The conversion is
  declared total (`tick_t` in, `tick_t` out) and was not total in its arithmetic.

### The fix

- `include/BounceInPlace.h:199` - `static tick_t ticksAfterFrames(tick_t start, qint64 frames, float
  framesPerTick)`, declared next to its inverse `framesBetweenTicks`.
- `src/core/BounceInPlace.cpp:346` - one definition: a rate that is not positive (or NaN) adds no
  ticks; otherwise the span is rounded and added in `double`, and the result saturates into
  `[tick_t::min(), tick_t::max()]` (non-finite results keep `start`).
- `src/core/BounceInPlace.cpp:229` - `tickAfter`'s no-tempo-map branch now calls it; the tempo-map
  branch is untouched (`map.tickAtSeconds` returns a `tick_t`; no narrowing happens in this file there).
- `src/core/MixerBusFreeze.cpp:143` - `measure()` calls the same helper, with the same
  `std::max<qint64>(frames, 0)` the old expression had, so the failure path (unreadable file) is
  unchanged.
- `src/core/BounceInPlace.cpp:28` - `<limits>` included.

In-range results are unchanged: the old expression rounded `frames / framesPerTick` half away from zero
and added it; the new one does the same in `double` and only avoids the out-of-range narrowing. The
ordinary-audio test below pins that with an exact tick.

### Regression test

`tests/src/core/BounceInPlaceTest.cpp`:

- `finishedRenderKeepsItsRangeInsideTheTickRange` (`:434`) - the regression. Song tempo `MaxTempo`
  (999), `sampleRate = 1` (accepted by `prepareRenderTracks`: it only refuses `<= 0`), a WAV of
  `ceil(INT32_MAX * framesPerTick) + 1024` frames written by the existing fixture writer, its frame
  count MEASURED back with `wavFrameCount`, and the two prepared renders built from those numbers:
  - the whole-track render (`range.start = 0`, untrimmed): the rounded span alone exceeds `INT32_MAX`;
  - a trimmed range at the tick limit (`{INT32_MAX - 500, INT32_MAX}`) whose `startFrame` /
    `wantedFrames` are `framesBetweenTicks`' own answers - the derivation
    `prepareRenderTracks` uses - so the addition itself is what crosses `INT32_MAX`.
  Both must report `range.end >= range.start` and `range.end == numeric_limits<tick_t>::max()`.
  No clock, sleep, thread or random value: the file, the rate and the tick extremes are fixed.
- `finishedRenderRangeIsUnchangedForOrdinaryAudio` (`:399`) - the normal path: 2048 frames at
  44.1 kHz / 140 bpm still end at tick 5 (`2048 / 393.75 = 5.2`), the same value the old expression
  produced.

Only the child render is replaced by a file of the right length: `finishPreparedRender` is the seam the
header documents ("contains no Engine or Track access", `include/BounceInPlace.h:154`), and it is the
function both product callers use (`src/core/RenderQueueBounce.cpp:210`, `src/core/BatchFreeze.cpp:338`).

### Test matrix (checked before editing)

| path | coverage |
| --- | --- |
| normal | `finishedRenderRangeIsUnchangedForOrdinaryAudio` - exact tick 5 |
| failure | `failedBounceKeepsAnExistingDestination` (existing) - render dies, destination untouched; `collectResult`'s `frames <= 0` refusal is unchanged (`ticksAfterFrames` returns `start` for the `-1` an unreadable file gives) |
| exhaustion | `finishedRenderKeepsItsRangeInsideTheTickRange` - both the narrowing and the addition saturate |
| reconfiguration | `MixerBusFreeze::measure` uses the same helper; `MixerBusFreezeTest`, `MixerBusFreezeMenuTest`, `BatchFreezeTest`, `FreezeRegionRepairTest` all pass |
| audio thread | none of this runs there: `collectResult` is reached from `finishPreparedRender`, which both callers run on a `QThreadPool` worker (`src/core/RenderQueueBounce.cpp:208-212`, `src/core/BatchFreeze.cpp:336-338`). The helper is arithmetic only: no allocation, lock, I/O, log or signal |
| platforms | `<cmath>` / `<limits>` only, no Qt API, no POSIX-only code; a static member adds no vtable or layout change; every target including the header was rebuilt |

### Siblings checked

- `BounceInPlace::framesBetweenTicks` (ticks -> frames): already widened in new-p16-307. Unchanged.
- `MixerBusFreeze::measure` (frames -> ticks, bus freeze): the same defect, fixed to share the helper.
- `TempoMap::tickAtSeconds` (`src/core/TempoMap.cpp:294`, the tempo-map branch of `tickAfter`): narrows
  its own `segmentTicks` estimate to `tick_t`. NOT changed here: it is the shared timeline API (GUI,
  video, `MusicalTime`), its overflow needs the same impossible render length, and changing it is a
  different finding. Listed under Other findings.
- `ControlCommandsClipArrange.cpp:156` (`static_cast<tick_t>(std::llround(...))`): automation point
  scaling, unrelated to a render.

### Registration

All four changed files are already registered in `tests/fork-sources.txt`:
`include/BounceInPlace.h:1045`, `src/core/BounceInPlace.cpp:1662`, `src/core/MixerBusFreeze.cpp:3865`,
`tests/src/core/BounceInPlaceTest.cpp:2751`. No new file, so no registration edit was needed.

### Commands and exit codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-308.r1/logs`)

| # | command | log | exit |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target BounceInPlaceTest -j4` | `build-2-red.log` | 0 |
| 2 | `cd build/tests && ctest -R '^BounceInPlaceTest$' --output-on-failure` (RED, no product fix) | `test-1-red.log` | **8** |
| 3 | `cmake --build build --target zene BounceInPlaceTest -j4` (fix applied) | `build-3-green.log` | 0 |
| 4 | `cd build/tests && ctest -R '^(BounceInPlaceTest\|BatchFreezeTest\|FreezeRegionRepairTest\|MixerBusFreezeTest\|MixerBusFreezeMenuTest)$' --output-on-failure` | `test-3-green-family.log` | 0 |
| 5 | `cd build/tests && ctest -R '^BounceInPlaceTest$' -V` | `test-4-green-verbose.log` | 0 |
| 6 | `cmake --build build --target BatchFreezeTest FreezeRegionRepairTest MixerBusFreezeTest MixerBusFreezeMenuTest -j4` | `build-4-family.log` | 0 |
| 7 | `git diff -- include/BounceInPlace.h src/core/BounceInPlace.cpp src/core/MixerBusFreeze.cpp > .../fix.patch` | `fix.patch` (76 lines) | 0 |
| 8 | `git apply -R .../fix.patch` (product change reverted, test kept) | - | 0 |
| 9 | `cmake --build build --target zene BounceInPlaceTest -j4` | `build-5-reversed.log` | 0 |
| 10 | `cd build/tests && ctest -R '^BounceInPlaceTest$' --output-on-failure` (reverted) | `test-5-reversed-red.log` | **8** |
| 11 | `git apply .../fix.patch` (fix restored) | - | 0 |
| 12 | `cmake --build build --target zene BounceInPlaceTest -j4` | `build-6-restored.log` | 0 |
| 13 | `cd build/tests && ctest -R '^BounceInPlaceTest$' -V` (restored) | `test-6-restored-green.log` | 0 |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 |

What the logs say:

- RED (`test-1-red.log`, `test-5-reversed-red.log`):
  `FAIL!  : BounceInPlaceTest::finishedRenderKeepsItsRangeInsideTheTickRange() 'whole.range.end >= whole.range.start' returned FALSE. (-2146664960)`
  with `Totals: 12 passed, 1 failed` and `Failed` from ctest.
- GREEN (`test-4-green-verbose.log`, `test-6-restored-green.log`):
  `PASS   : BounceInPlaceTest::finishedRenderKeepsItsRangeInsideTheTickRange()`,
  `Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 642ms`.
- Family (`test-3-green-family.log`): `100% tests passed out of 5`.
- Gates (`gates-1.log`): `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length - all PASS).

### Other findings (not fixed here)

- `src/core/TempoMap.cpp:294` (`tickAtSeconds`) and its caller path narrow a computed tick estimate to
  `tick_t` without a range check. Same class; shared with GUI/video/`MusicalTime`; needs its own
  decision, not a drive-by change in a bounce fix.
- `src/core/Track.cpp:393` (the line the new-p16-307 report cited as `:365`) still subtracts tick spans
  in `tick_t` to size the frozen-voice pool; recorded there as a follow-up, unchanged here.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `git apply -R fix.patch` EXIT 0, `build-5-reversed.log` EXIT 0, `test-5-reversed-red.log` EXIT 8
  (`'whole.range.end >= whole.range.start' returned FALSE. (-2146664960)`). Restored:
  `git apply fix.patch` EXIT 0, `build-6-restored.log` EXIT 0, `test-6-restored-green.log` EXIT 0
  (13/13). The first, independent RED run before the fix was written is `test-1-red.log` EXIT 8.
- **Deterministic.** No wall clock, sleep, thread or random value. The seam is
  `finishPreparedRender` with a prepared value object built from fixed constants: song tempo 999
  (`MaxTempo`), `sampleRate = 1`, `framesPerTick = Engine::framesPerTick(1)`, a fixture WAV whose frame
  count is measured back with `wavFrameCount`, and the tick extremes from
  `std::numeric_limits<tick_t>`. The trimmed case's frame window is `framesBetweenTicks`' own answer,
  not hand-typed frames.
- **At the cause and complete.** One conversion, in one place (`ticksAfterFrames`), used by both
  callers that turn a finished render's frame count into a tick: the bounce/freeze result
  (`BounceInPlace.cpp:243`) and the bus freeze (`MixerBusFreeze.cpp:143`). The in-range arithmetic is
  unchanged (same rounding, same `std::max(frames, 0)` on the failure path). `framesBetweenTicks` was
  already widened by new-p16-307; `TempoMap::tickAtSeconds` is named above as a separate, unfixed
  sibling rather than hidden.
- **No collateral damage.** No limit that can refuse a caller was added - the result saturates and the
  bounce still reports `ok`. No save format, control command, undo step or header layout changed (a
  static member). Old projects load exactly as before: nothing in the loader touches this code. The
  five-test bounce/freeze family passes (`test-3-green-family.log` EXIT 0), including the bus freeze.
- **Verdict is REAL, not ALREADY-FIXED or FALSE-POSITIVE.** The old expression is quoted above
  (`src/core/BounceInPlace.cpp:228` before the change) and it has neither a range check nor a wider
  sum; the RED run produced a negative `range.end` from the code as it stood. It is latent for the
  shipped commands (MaxSongLength, and libsndfile's clamping, both evidenced above); it is not latent
  for the public engine API, whose only rate check is `sampleRate <= 0`.
- **Realtime.** Nothing added runs on the audio thread. `ticksAfterFrames` is called from
  `collectResult`/`measure`, which run on the `QThreadPool` worker that finishes a prepared render
  (`RenderQueueBounce.cpp:208-212`, `BatchFreeze.cpp:336-338`). It does integer/double arithmetic
  only: no allocation, free, lock, wait, I/O or log.
- **Undo.** No undo step added or changed; no control command added, so the
  `ControlCommandsSnapshot` canary is unchanged.
- **Platforms.** `<cmath>`/`<limits>` and `std::clamp`/`std::round`/`std::isfinite` only; no Qt-6-only
  API, no `windows.h` names, no `std::filesystem` outside `_WIN32`, no POSIX-only code. The header
  change was rebuilt for `zene` and for every test target in the family that includes it.
