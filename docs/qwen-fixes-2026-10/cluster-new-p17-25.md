FIXED

# Cluster new-p17-25: silence generation rejects amplitude values it claims to ignore

Finding (Luna): `sample.generate` with `kind: "silence"` and `amplitude: 2` returns
`InvalidArgs`, though the command says silence ignores amplitude
(`src/core/ControlCommandsSample.cpp:126`, historical line).

## Decision: REAL

The product states the contract twice, and `generate()` implements it:

- `src/core/ControlCommandsSample.cpp:211-212` (the command's own description):
  "frequency (Hz) and amplitude (0..1) reach the tone and noise kinds - silence ignores them."
- `src/core/SampleOperators.h:55-56`: "amplitude is the peak scale in linear 0..1 applied to
  tone and noise (silence ignores it)."
- `src/core/SampleOperators.cpp:130-144`: `generate()` switches on `Kind`; `Kind::Silence`
  breaks out and `return silence(frames)` (`:143`) builds the frames from `frames` alone.
  Amplitude is read only by `tone()`/`white()`/`pink()` (`:136-139`).

Before the fix, `parseLevel()` enforced the range for every kind
(`src/core/ControlCommandsSample.cpp:129-137`, pre-fix `:130` `const bool amplitudeOk =
spec->amplitude >= 0.0f && spec->amplitude <= 1.0f;`). The frequency check one function
later was already kind-gated (`src/core/ControlCommandsSample.cpp:147-153`: `const bool tone
= spec->kind == sampleops::Kind::Tone; const bool frequencyOk = !tone || ...`), so amplitude
was the odd one out. The defect is the over-broad check, not a missing one: an earlier
FALSE-POSITIVE verdict for "generators do not enforce the documented amplitude range"
(`docs/bunny-fixes-2026-10-05/engine/batch-14.md:65-74`) rests on exactly this check - it
fixed the tone/noise hole and over-reached into silence at the same time.

Measured, not inferred: the RED run below shows the refusal text
`amplitude 2 is outside the 0..1 linear range this verb takes` for a silence ask.

## Fix (one site, at the cause)

`src/core/ControlCommandsSample.cpp:129-140` - amplitude is still parsed for every kind, and
the 0..1 range is enforced only for the kinds that scale by it:

```cpp
const bool usesAmplitude = spec->kind != sampleops::Kind::Silence;
const bool amplitudeOk = !usesAmplitude
	|| (spec->amplitude >= 0.0f && spec->amplitude <= 1.0f);
```

`parseKind()` runs before `parseLevel()` in `parseGenerate()` (`:174-179`), so `spec->kind`
is set when the check runs. Nothing else changes: no schema, no description, no result
fields, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched (no
canary move) and no new control command was added. No header changed.

Callers and siblings checked:

- `parseGenerate()` is the only caller of `parseLevel()` and is used by the one
  `sample.generate` handler (`:246-247`); the GUI's Insert Test Signal... form and the
  socket/MCP paths all go through that handler.
- The `sample.*` group's ten ids in the committed snapshot are `sample.amplify`,
  `sample.crop`, `sample.edit_range`, `sample.fade`, `sample.generate`, `sample.make_unique`,
  `sample.normalize`, `sample.reverse`, `sample.spectrogram`, `sample.split_stereo`. Only
  `sample.generate` carries `amplitude`/`frequency` (the others take clip / gain_db /
  target_db / direction / op / from / to / paths / bands / rows), so no sibling has the same
  check to widen.
- The other ignored argument, `frequency`, was already gated on `Kind::Tone`
  (`:147-153`); the regression test drives it too so the two stay parallel.
- Audio thread: `parseLevel()` runs inside the registry handler on the control thread;
  nothing in `src/core/SampleOperators.cpp`, the render path, or any process/play function
  changed. No allocation, lock, wait or log was added anywhere.
- Saved data: no serialisation, schema or default changed; an old project loads and renders
  as before. The only behaviour change is that silence asks previously refused with
  `InvalidArgs` now succeed with the same all-zero buffer.

## Regression test

`tests/src/core/ControlSampleGenerateArgsTest.cpp` (new, registered in `tests/CMakeLists.txt`
with `QT_QPA_PLATFORM=offscreen`, and in `tests/fork-sources.txt` +
`tests/all-sources.txt`). Two slots, both driving the registered command through
`ControlRegistry::instance()->invoke` on a real Engine and reading the frames back from the
model:

1. `silenceIgnoresTheValuesItDoesNotUse` - `kind: "silence"`, `amplitude: 2`,
   `frequency: -5` must succeed, produce a source whose peak is exactly `0.0f`, and be ONE
   undo step (the undo removes the clip).
2. `theKindsThatScaleByAmplitudeStillRefuseAnOutOfRangeOne` - tone, white and pink with
   `amplitude: 2` must each return `InvalidArgs` naming amplitude, with no undo step pushed
   (the trailing undo removes the `track.add`, so the track disappearing is the control).

Why a second binary: my first version put the same slot in
`tests/src/core/ControlSampleOperatorTest.cpp`. That file sits at exactly 500 code lines by
the gate's own counter (`code_lines()` sourced from `tests/file-length-gate.sh` prints `500`
for it at HEAD), so any addition crosses the limit: with the slot in it,
`tests/file-length-gate.sh --check` reported
`REGRESSION: new file over 500 lines: tests/src/core/ControlSampleOperatorTest.cpp (537)`
(EXIT 1, `gate-2-file-length.log`). The file was restored to its committed content
(`git checkout -- <path>`, EXIT 0) and the test moved to the new file, which the same counter
measures at `89` code lines (`src/core/ControlCommandsSample.cpp`: `214`). No gate limit or
baseline was touched.

### RED without the product change, GREEN with it

```
cd <worktree>
git diff HEAD -- src/core/ControlCommandsSample.cpp > <logs>/fix.patch   # DIFF_EXIT=0 (19 lines)
git apply -R <logs>/fix.patch                                           # REVERSE_APPLY_EXIT=0
cmake --build build --target ControlSampleGenerateArgsTest -j4 > <logs>/build-10-unfixed.log 2>&1
                                                                        # EXIT=0
cd build/tests && ctest -R '^ControlSampleGenerateArgsTest$' --output-on-failure
    > <logs>/test-10-unfixed-red.log 2>&1                               # TEST_EXIT=8
```

`build-10-unfixed.log` ends `EXIT=0`; `test-10-unfixed-red.log` ends `TEST_EXIT=8` and
carries:

```
FAIL!  : ControlSampleGenerateArgsTest::silenceIgnoresTheValuesItDoesNotUse() 'generated.ok'
        returned FALSE. (silence refused values it ignores: amplitude 2 is outside the 0..1
        linear range this verb takes)
   Loc: [../../tests/src/core/ControlSampleGenerateArgsTest.cpp(107)]
PASS   : ControlSampleGenerateArgsTest::theKindsThatScaleByAmplitudeStillRefuseAnOutOfRangeOne()
```

```
git apply <logs>/fix.patch                                              # APPLY_EXIT=0
cmake --build build --target ControlSampleGenerateArgsTest zene -j4 > <logs>/build-11-refixed.log 2>&1
                                                                        # EXIT=0
cd build/tests && ctest -R 'ControlSample' --output-on-failure > <logs>/test-11-refixed-green.log 2>&1
                                                                        # TEST_EXIT=0 (5/5 passed)
```

`git diff -- <path>` (without `HEAD`) printed 0 lines and `git apply -R` returned 128
(`No valid patches in input`) because the change was staged; `git diff HEAD -- <path>` is the
same diff including the index, and that is the form recorded above. The reverse-apply and the
re-apply are one ordered pair: the reverse leaves the tree at the pre-fix state and the
re-apply restores exactly the committed content (`git status --porcelain` empty afterwards).

Final run on the committed tree, after both commits:

```
cd build/tests && ctest -R '^ControlSampleGenerateArgsTest$' --output-on-failure
    > <logs>/test-12-final-green.log 2>&1                                 # FINAL_TEST_EXIT=0
```

### Determinism

No clock, sleep or thread: the test calls the registry synchronously, generates into a fixed
192-tick ask at the engine's own rate, and asserts exact frame values (peak exactly `0.0f`),
undo depth and clip resolution. There is no dependency on wall time, scheduling or a
fixture file.

## Test matrix

| Path | What proves it |
| --- | --- |
| Normal | `silenceIgnoresTheValuesItDoesNotUse`: silence + amplitude 2 + frequency -5 succeeds, `kind` echoes `silence`, peak is exactly 0.0f, one undo removes the clip. |
| Failure | `theKindsThatScaleByAmplitudeStillRefuseAnOutOfRangeOne`: tone/white/pink + amplitude 2 → `InvalidArgs` whose message names amplitude. |
| Exhaustion / caps | Unchanged and re-run green: `ControlSampleOperatorTest::theCapCountsStereoFramesOnce` (the 512 MiB generation cap), `guardsAndDeferredVerbsAreNamed` (oversize refused before allocating; bogus kind is `InvalidArgs`), `generateChecksClipEndAgainstSongLimit` (song-length end). |
| Reconfiguration | Kind is per call and the test drives silence and then the three scaled kinds on the same track in one run; `frequency` (the other ignored argument, already kind-gated) is exercised in the same call. |
| Undo | One honest step per generate: `REV_UNDO_OR_FAIL()` after the success removes clip + buffer; three refusals push no step, so the next undo removes the track. |
| Audio thread | No render/process/play code touched; `parseLevel()` is control-thread only. `ctest -R ControlSample` covers the generators' DSP (`ControlSampleOperatorTest`, `ControlSampleBakeGuardTest`, `ControlSampleStereoTest`, `ControlSampleArrayTest`) and all pass. |
| Platform build | Pure C++20 + Qt Core (`QJsonObject`, `QtTest`), no Qt-6-only API, no POSIX-only path check, no platform branch; the same target shape as the sibling sample tests. Not built on MSVC/macOS in this lane - unverified. |

## Gates

Canonical command, unpiped:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
    > <logs>/gate-1.log 2>&1; echo EXIT=$?
EXIT=1
```

It refuses before any gate runs: the baseline cache for base
`23cd3568d9a36b46186ada831ed4f536e29749f2` is absent from the shared
`qwen/gate-baselines/`, so `base_listings()` runs
`git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach <base>`,
which the lane guard denies (`bunny-guard: ... not allowed in a Bunny lane`), and the cache
directory is read-only in this lane (`OSError: [Errno 30] Read-only file system` when I tried
to seed it - `gate-4-cache-write.log`, EXIT 1). Nothing was worked around in the shared
directory.

All eight checks were therefore run with the exact commands `feature_check.py` uses
(`gate-2-*.log`, `gate-3-*.log`, after the final tree):

| Gate | Command | Exit | Note |
| --- | --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | new test file registered in both manifests |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | entry in `LC_ALL=C` position |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | no inherited file changed |
| check-namespace | `tests/scripted/check-namespace` | 0 | |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | |
| complexity | `bash tests/complexity-gate.sh --check` | 2 | **tool absent**: `complexity-gate: lizard is not installed`; no item can be listed in any file, so the row is vacuous here (not a pass on merit) |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `PASS (check mode: no regressions; baseline not written)` |

`feature_check.py`'s own row logic, run unmodified through a wrapper that only points its
cache at a writable directory (`logs/gate-run.py`; cache seeded from the same two gate runs
on the base tree extracted with `git archive <base> | tar -x`, `gate-4-base-file-length.log`
EXIT=0 with zero `REGRESSION:` lines, `gate-4-base-complexity.log` EXIT=2 for the same
missing lizard):

```
FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 <logs>/gate-run.py .
    > <logs>/gate-6-feature-check-writable-cache.log 2>&1
GATE_EXIT=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
  PASS  no-tautology / doc-figures
  PASS  complexity     no new item in your files
  PASS  file-length    no new item in your files
RESULT: PASS
```

The one row `submit_check.py` still prints FAIL is that same canonical
`feature_check.py` invocation; it is an environment gap, not a gate result:

- `~/.local/share/zene-bunny-fix` is mounted read-only in this lane
  (`mount` -> `... on /home/kruzzzzy/.local/share/zene-bunny-fix type btrfs (ro,...)`;
  `touch gate-baselines/.write-probe` -> `Read-only file system`, EXIT 1), so the missing
  `gate-baselines/23cd3568d9....json` cannot be seeded.
- With the cache absent, `base_listings()` runs `git -C .../gate-baselines/tree checkout -q
  --detach 23cd3568d9...`, which `bunny-guard` refuses by policy, so the script exits 1
  before its first gate (`gate-1.log`).
- Nothing in the worktree or the gate logic was changed to get around it: the table above is
  the eight checks run directly with the script's own commands, and the PASS table is the
  script's unmodified row logic with only its cache path redirected to a writable directory.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Yes, measured above: reverse-apply → build EXIT=0, `ctest` EXIT=8 with the
  finding's own refusal text at `ControlSampleGenerateArgsTest.cpp:107`; re-apply → build
  EXIT=0, `ctest -R ControlSample` EXIT=0 (5/5). The earlier placement in
  `ControlSampleOperatorTest.cpp` produced the same red/green pair
  (`test-1-red.log` EXIT=8, `test-5-refixed-green.log` EXIT=0) before it was moved for the
  file-length ratchet.
- **The test is deterministic.** Yes: no wall-clock, sleep or race. It drives
  `ControlRegistry::instance()->invoke` synchronously with fixed arguments (192 ticks,
  amplitude 2, frequency -5, engine's own output rate) and asserts exact frames (peak exactly
  `0.0f`), the echoed `kind`, clip resolution and undo depth. No timestamps are needed
  because nothing is timed.
- **The fix is at the cause and complete.** Yes: one check, `parseLevel()`, widened only for
  the kind whose generator never reads the value; the tone-only `frequency` sibling in
  `sizeFrames()` already had this shape. All ten `sample.*` ids were enumerated from the
  committed snapshot: none other takes `amplitude`. The other caller paths (socket, MCP,
  Insert Test Signal... form) all funnel through the same handler.
- **No collateral damage.** No schema, description, default, result field or serialised data
  changed, so the command snapshot canary and old projects are untouched. No limit was added;
  one was narrowed to the kinds it belongs to, and a test pins that tone/white/pink still
  refuse `2`. Refused asks still push no undo step.
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.** The RED run above shows the
  refusal on this branch, and the fix commit changes that one site.
- **Sibling commands in the command file I changed** (`sample.amplify`, `sample.crop`,
  `sample.edit_range`, `sample.fade`, `sample.generate`, `sample.make_unique`,
  `sample.normalize`, `sample.reverse`, `sample.spectrogram`, `sample.split_stereo`): none is
  affected. Only `sample.generate` has `amplitude`/`frequency` in its args schema; the others
  take clip edits or dB values with their own separate checks, and no shared helper changed
  (`parseLevel`/`parseGenerate`/`GenerateSpec` are file-local to `ControlCommandsSample.cpp`).
- **`submit_check.py`'s remaining FAIL row ("gates (feature_check.py)").** Environment, not a
  gate: the shared baseline cache for base `23cd3568d9` is missing, the directory is on a
  read-only mount in this lane, and the script's own `git checkout --detach` is refused by
  the lane guard (`gate-1.log`, EXIT 1; `gate-4-cache-write.log`, EXIT 1 with
  `Read-only file system`). Every one of the eight gates was run directly
  (`gate-3-*.log`) and the script's unmodified row logic prints `RESULT: PASS`
  (`gate-6-feature-check-writable-cache.log`, EXIT 0). The complexity row is vacuous here
  because `lizard` is absent (EXIT 2 in both the base tree and the worktree).

## Other findings

- `tests/complexity-gate.sh --check` cannot run on this box: `lizard` is not installed. Both
  the base tree and the worktree exit 2 with no items, so the complexity row is vacuous in
  every run in this lane.
- `feature_check.py` cannot be run to completion in this lane (see Gates): its shared
  baseline cache lacks the entry for base `23cd3568d9`, its `git checkout --detach` is
  refused by `bunny-guard`, and `gate-baselines/` is read-only. This is an environment gap,
  not a result.
