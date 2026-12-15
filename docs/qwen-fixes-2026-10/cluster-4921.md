# Cluster 4921: `stretch_algorithm` for the resample mode

ALREADY-FIXED

The finding was real where Luna filed it: the state answered `wsola` for every
stretch mode except Rubber Band, the varispeed mode included. On this branch the
defect is already gone - `warpState` was rewritten to name the engine per mode in
`1aec254297` (Q050-036, 2026-10-16), which is an ancestor of this lane's base -
and it is now pinned by a regression test that reports `wsola` the moment that
expression is put back.

## The finding

> BUG 17: Warp state reports the wrong algorithm for resampling
> `src/core/ControlCommandsWarp.cpp:127`
> `stretch_algorithm` reports `wsola` for every mode except Rubber Band when
> available, including the explicit `resample` mode.
> When: Query a clip whose stretch mode is `resample`. The state claims WSOLA
> will render it.

The line the finding names is still `src/core/ControlCommandsWarp.cpp:127`, but
it is now the *tail* of a per-mode expression whose first branch is the answer the
finding asked for:

- `src/core/ControlCommandsWarp.cpp:122` - `const WarpStretchMode mode = clip.warpStretchMode();`
- `src/core/ControlCommandsWarp.cpp:123` - `out.insert(QStringLiteral("stretch_algorithm"),`
- `src/core/ControlCommandsWarp.cpp:124` - `mode == WarpStretchMode::Resample ? QStringLiteral("resampler")`
- `src/core/ControlCommandsWarp.cpp:125` - `: warpModeRepeatsTransients(mode) ? QStringLiteral("transients")`
- `src/core/ControlCommandsWarp.cpp:126` - `: warpModeUsesRubberBand(mode) && RubberBandPool::available()`
- `src/core/ControlCommandsWarp.cpp:127` - `? QStringLiteral("rubberband") : QStringLiteral("wsola"));`

So the varispeed mode answers `resampler`, Repeat/Gate answer `transients`,
Beats/Complex answer `rubberband` when this build links the library and `wsola`
when it does not, and the three WSOLA-backed modes (`preserve_pitch`, `tones`,
`texture`) answer `wsola` - the engine `include/WarpMarkers.h:174-177` and
`docs/PITCH-STRETCH.md` name for each.

## Evidence that it was fixed before this lane

`git blame` (`logs/evidence-1-history.log`, EXIT=0):

```
1aec254297 (2026-10-16 124) 		mode == WarpStretchMode::Resample ? QStringLiteral("resampler")
a376fc8eb1 (2026-09-29 127) 			? QStringLiteral("rubberband") : QStringLiteral("wsola"));
```

and the code the finding describes, verbatim from the parent of that fix
(`logs/evidence-3-ancestry.log`, EXIT=0):

```
### the pre-fix code the finding describes (a376fc8eb1:src/core/ControlCommandsWarp.cpp)
	out.insert(QStringLiteral("stretch_algorithm"),
		clip.warpStretchMode() == WarpStretchMode::RubberBand && RubberBandPool::available()
```

Ancestry, same log:

```
### fix commit 1aec254297 (Q050-036) is an ancestor of HEAD (bugs/qwen-4921)
is-ancestor HEAD EXIT=0
### and of the lane base 34b5e30a24
is-ancestor base EXIT=0
```

That is the whole bug class: one expression, one answer per mode. The state has a
single producer - `warpState` (`src/core/ControlCommandsWarp.cpp:104`) - and
every verb that reports state goes through it: `warp.list` at
`src/core/ControlCommandsWarp.cpp:344`, and `warp.add`, `warp.move`,
`warp.remove`, `warp.set`, `warp.stretch` (`src/core/ControlCommandsWarpEdit.cpp:205,
250, 278, 308, 452`) and `warp.quantize`
(`src/core/ControlCommandsWarpQuantize.cpp:118`). The only other place that
reports a warp vocabulary is `LoopImportWarp::clipStateJson`
(`src/core/LoopImportWarp.cpp:182`), which reports `stretch` and no algorithm at
all, so there is no sibling to keep consistent.

## The regression test

`tests/src/core/ControlWarpCommandsTest.cpp`, slot
`listReportsTheAlgorithmThatRendersEachStretchMode`. It drives the real command
surface - `track.add`, `clip.add`, `warp.add`, `warp.stretch`, `warp.list` - and
holds every wire name `warp.stretch` takes (the command's own enum,
`stretchModeProperty()`, plus the two legacy aliases) against the engine
`include/WarpMarkers.h` names for it, reading the answer from BOTH the
`warp.stretch` result and the `warp.list` read-back:

| wire name | expected `stretch_algorithm` |
|---|---|
| `re_pitch`, `resample` | `resampler` |
| `preserve_pitch`, `tones`, `texture` | `wsola` |
| `beats`, `complex`, `rubberband` | `rubberband` (typed refusal in a build without the library) |
| `repeat`, `gate` | `transients` |

The first and last assertion of the slot are the finding's own case: a fresh
clip (the varispeed default) reports `stretch: re_pitch` with
`stretch_algorithm: resampler`, and after the whole walk it still does.

RED/GREEN, both runs seen this session:

- RED: the pre-fix expression put back by hand (`logs/probe-1-prefix-revert.patch`),
  rebuilt, `./ControlWarpCommandsTest listReportsTheAlgorithmThatRendersEachStretchMode`
  -> **EXIT=1** (`logs/test-3-red-slot.log`):
  `FAIL!: Actual (listedAlgorithm(clip)): "wsola" / Expected (QStringLiteral("resampler")): "resampler"`
- Restored with `git apply -R` (**EXIT=0**), rebuilt, same slot -> **EXIT=0**
  (`logs/test-2-slot.log`), and `ctest -R ControlWarpCommandsTest` -> **EXIT=0**
  (`logs/test-1.log`).

No product file is part of this change; `git diff` carries the test and this
report only.

## Test matrix

- Normal: a fresh clip (Resample default) and each of the ten wire names set
  through `warp.stretch`, both the command result and the `warp.list` read-back
  asserted; the mode is read back as the canonical name too.
- Failure/refusal: in a build without librubberband, `warp.stretch` refuses
  `beats`/`complex`/`rubberband` with `refused` and the clip keeps the mode it
  had (the following iteration's read-back proves nothing was written).
- Exhaustion: none - the value is one enum, not a capacity. `WarpMarkers::MaxMarkers`
  is a different field and untouched.
- Reconfiguration: mode switching happens through the same command, in the same
  slot, including the two legacy aliases and back to `resample`.
- Audio thread: the test only drives the control registry; no product code
  changed, so nothing new runs per period.
- Supported platforms: QtTest + QJson only, no Qt-6-only API, no POSIX paths; the
  `RubberBandPool::available()` branch keeps the slot meaningful on the
  linux-arm64 job (`WANT_RUBBERBAND=OFF`).

Determinism: no sleeps, no threads, no wall clock; the fixture is created through
the commands and every value asserted is a string the registry returns.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/4921.r1/logs`.

| command | log | EXIT |
|---|---|---|
| `cmake --build build --target ControlWarpCommandsTest -j4` | `build-1.log` | 0 |
| `cd build/tests && ctest -R ControlWarpCommandsTest --output-on-failure` | `test-1.log` | 0 |
| `cd build/tests && ./ControlWarpCommandsTest listReportsTheAlgorithmThatRendersEachStretchMode -v1` | `test-2-slot.log` | 0 |
| `git diff -- src/core/ControlCommandsWarp.cpp > logs/probe-1-prefix-revert.patch` | - | 0 |
| `cmake --build build --target ControlWarpCommandsTest -j4` (pre-fix expression restored by hand) | `build-2-red-probe.log` | 0 |
| `cd build/tests && ./ControlWarpCommandsTest listReportsTheAlgorithmThatRendersEachStretchMode` | `test-3-red-slot.log` | **1** |
| `git apply -R logs/probe-1-prefix-revert.patch` | - | 0 |
| `cmake --build build --target ControlWarpCommandsTest -j4` | `build-3-restored.log` | 0 |
| `cd build/tests && ctest -R "ControlWarpCommandsTest\|WarpMarkersTest\|SampleClipWarpModesTest"` | `test-4-green-family.log` | 8 (2 binaries not built) |
| `cmake --build build --target WarpMarkersTest SampleClipWarpModesTest -j4` | `build-4-family-targets.log` | 0 |
| same ctest again | `test-5-green-family.log` | 0 (3/3) |
| `cmake --build build --target SampleClipStretchTest SampleClipRubberBandTest SampleClipTransientRepeatTest SampleClipWarpTest ClipWarpPersistenceTest WarpQuantizeTest SampleClipWarpCrossingTest AudioStretcherTest -j4` | `build-5-warp-family.log` | 0 |
| `cd build/tests && ctest -R "Warp\|Stretch" --output-on-failure` | `test-7-warp-family.log` | 8 (4 binaries not built) |
| `cmake --build build --target SampleClipWarpEditTest SampleClipWarpModeMenuTest LoopImportWarpTest LoopDropWarpTest -j4` | `build-6-warp-remaining.log` | 0 |
| same `ctest -R "Warp\|Stretch"` again | `test-8-warp-family-final.log` | 0 (15/15) |
| `FEATURE_CHECK_LOG_DIR=…/logs/feature-check python3 …/feature_check.py <worktree>` | `gates-1.log` | 0 (RESULT: PASS) |

The two EXIT=8 runs were ctest reporting `Not Run` for test binaries that were
not built in this tree yet, not test failures; after building them the same
filter is green.

## Self-check

1. **Does the regression test fail with the product change reverted and pass with
   it?** Yes. There is no product change in this commit (the product is already
   correct), so the "reverted" state is the pre-fix expression reproduced from
   `a376fc8eb1` (`logs/probe-1-prefix-revert.patch`, `git apply -R` to restore):
   `logs/test-3-red-slot.log` **EXIT=1** with
   `Actual "wsola" / Expected "resampler"`, then `logs/test-2-slot.log` **EXIT=0**
   and `ctest` **EXIT=0** with the branch's own code.
2. **Is the test deterministic?** Yes - no wall clock, sleeps, threads or
   randomness. It drives registered commands and compares the strings the
   registry returns; the only conditional is `RubberBandPool::available()`, a
   compile-time fact of the build.
3. **Is the fix at the cause and complete?** The cause is the one expression at
   `src/core/ControlCommandsWarp.cpp:123-127`; it is complete per mode (all eight
   enum values plus the two aliases are asserted) and there is no second
   producer: all six mutating verbs and `warp.list` return `warpState`
   (`ControlCommandsWarp.cpp:344`; `ControlCommandsWarpEdit.cpp:205, 250, 278,
   308, 452`; `ControlCommandsWarpQuantize.cpp:118`), and
   `LoopImportWarp::clipStateJson` reports no algorithm.
4. **No collateral damage?** Nothing in `src/` or `include/` changed, so old
   projects, `<warp>` save/load and the render path are byte-identical; no limit
   or check was added. The wider warp/stretch suite (`ctest -R "Warp|Stretch"`,
   15 tests) passes, `logs/test-8-warp-family-final.log` **EXIT=0**.
5. **ALREADY-FIXED evidence:** `src/core/ControlCommandsWarp.cpp:124` is
   `mode == WarpStretchMode::Resample ? QStringLiteral("resampler")`, added by
   `1aec254297`, which `git merge-base --is-ancestor` shows is an ancestor of
   both HEAD and the lane base (`logs/evidence-3-ancestry.log`, EXIT=0).

## Other findings

- `docs/PITCH-STRETCH-TRANSCRIPT.md:58, 64, 66, 74` still carries transcript
  lines of the form `"stretch":"resample","stretch_algorithm":"wsola"`. That is
  a historical transcript of the pre-Q050-036 surface (which also named the mode
  `resample`, not today's canonical `re_pitch`), so it is a stale document rather
  than a live claim; `tests/warp-docs-agree.py` passes. Not changed here - out of
  this cluster's scope.
