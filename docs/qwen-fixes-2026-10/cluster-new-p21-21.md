FALSE-POSITIVE

# Cluster new-p21-21: "track.input_transform_set can shift by a negative amount when a pitch class is negative"

## Decision

`src/core/ControlCommandsInputTransform.cpp:91` is `mask |= 1 << (pitchClass % 12);`. The loop it sits in walks
`scale.classes`, and `scale.classes` can never hold a value outside 0..11, so the shift count is never negative and
the shift never overflows.

The chain is short and has no side door:

- `scaleSnapMask()` declares its own `ResolvedScale scale` (`ControlCommandsInputTransform.cpp:88`) and fills it with
  `resolveScale({}, &scale, error)` (`:89`, checked at `:89`). That local is the only object the loop at `:91` reads.
- `resolveScale()` writes `classes` at exactly one line, `src/core/ControlScaleSupport.cpp:252`:
  `out->classes = scalePitchClasses(out->root, out->degrees);`. A search of `src/` for `ResolvedScale` finds only
  local `ResolvedScale` objects fed by `resolveScale()` (the two exceptions are the struct definition in
  `include/ControlScaleShared.h:115` and the `ControlCommandsNoteStep` grid member, which
  `src/core/ControlCommandsNoteStep.cpp:136` also fills with `resolveScale()`).
- `scalePitchClasses()` (`src/core/ControlScaleSupport.cpp:115-123`) folds every element with
  `((root + degree) % 12 + 12) % 12` (`:119`) and then sorts and dedupes (`:120-122`). The double modulo maps any
  int - negative, zero, or past twelve - into 0..11, so its result is a subset of 0..11 for every input.

The two inputs the fold can be handed cannot widen that either. A root argument is clamped before the cast and then
refused unless it is a key index in 0..11 (`readScaleRoot()`, `src/core/ControlScaleSupport.cpp:150-166`: clamp at
`:159`, typed `InvalidArgs` at `:161-166`); a custom scale's offsets are refused unless they are whole numbers in
0..11 (`customScaleDegree()`, `:78-85`). The context root is written only through `readScaleRoot()`-validated paths
(`src/core/ControlCommandsScale.cpp:205-215`, `:236-243`, `:258-262`).

The premise of the finding - "a resolved scale contains a negative pitch class" - therefore cannot be produced by
any caller, registered or internal. `1 << n` for n in 0..11 is at most 2048, well inside `int`, and the resulting
mask is inside the 0..4095 window the transform accepts (`src/core/MidiInputTransform.cpp:156`; the member is
documented as "12 bits, pitch class 0 = C; 0 = no snapping" at `include/MidiInputTransform.h:94`). There is no
undefined behaviour and no wrong mask, so no product change was made: the suggested `((pitchClass % 12) + 12) % 12`
at `:91` would be unreachable dead code.

The behaviour is not only reachable-but-safe, it is exercised: `MidiInputTransformTest::theCommandsUndoAndTheFile`
sets `scale.root_set 0` + `scale.set "Major"`, runs `track.input_transform_set {scale_snap: true}` and asserts the
mask is `0xAB5` (C D E F G A B) at `tests/src/core/MidiInputTransformTest.cpp:333-335`, and asserts the `Refused`
answer when no scale is set at `:330-331`. Both ran green this session.

## Evidence (file:line)

| Reference | What it shows |
|---|---|
| `src/core/ControlCommandsInputTransform.cpp:80-99` | `scaleSnapMask()`: the mask is built only from the local `ResolvedScale` (`:88`) filled by `resolveScale({}, &scale, error)` (`:89`); the shift is `:91`. |
| `src/core/ControlScaleSupport.cpp:252` | The only assignment to `ResolvedScale::classes`: `out->classes = scalePitchClasses(out->root, out->degrees);` inside `resolveScale()` (`:239`). |
| `src/core/ControlScaleSupport.cpp:115-123` | `scalePitchClasses()`: `((root + degree) % 12 + 12) % 12` at `:119`, then `sort`/`unique` (`:120-122`) - output is a subset of 0..11. |
| `src/core/ControlScaleSupport.cpp:150-166` | `readScaleRoot()`: clamp at `:159`, `InvalidArgs` outside 0..11 at `:161-166`. |
| `src/core/ControlScaleSupport.cpp:78-85` | `customScaleDegree()`: a custom scale offset that is not a whole number in 0..11 is rejected (`-1`). |
| `src/core/ControlCommandsScale.cpp:205-215`, `:236-243`, `:258-262` | Every writer of `scaleContext()` is behind `readScaleRoot()`/`readScaleName()`; the undo closures restore values that came from those writers. |
| `include/ControlScaleShared.h:86` | The contract: `scalePitchClasses()` is "the pitch classes a root + degree set covers, sorted and deduplicated". |
| `include/MidiInputTransform.h:94`, `src/core/MidiInputTransform.cpp:156` | The consumer side: a 12-bit mask, pitch class 0 = C, written range 0..4095. |
| `tests/src/core/MidiInputTransformTest.cpp:330-335` | Existing coverage: `Refused` with no scale, and mask `0xAB5` for C major after `scale.set`. |
| `src/core/ChordVocabulary.cpp:56-59`, `src/core/ChordTrack.cpp:65` | Sibling mask builder: the other `1 << pitchClass` in the tree shifts `pitchClassesOf()`, which folds through the same double modulo (`foldToClass`), so it is consistent with this path. |

## Test matrix

Not applicable to a product change (none was made), but the path the finding names is covered by the existing test
family that was run:

| Path | Where it is exercised | Result this session |
|---|---|---|
| Normal path (scale set, snap on) | `MidiInputTransformTest::theCommandsUndoAndTheFile` - `scale.set Major`, `track.input_transform_set {scale_snap: true}`, mask `0xAB5` | PASS (`logs/test-1.log`, EXIT=0) |
| Failure path (no scale set) | same test at `MidiInputTransformTest.cpp:330-331` - `Refused` | PASS (same run) |
| Reconfiguration / undo / redo | `theCommandsUndoAndTheFile` (`control.undo`, `control.redo`) and `theChannelFilterAndTheScaleSnap` | PASS (same run) |
| Exhaustion (no scale/empty classes) | `scaleSnapMask()` returns `Refused` when `mask == 0` (`ControlCommandsInputTransform.cpp:92-97`) | read only; unchanged by this report |
| Audio thread | `scaleSnapMask()` runs in the control command handler; the audio path only loads the `std::atomic<int>` mask (`include/MidiInputTransform.h:94`). Nothing changed, nothing allocates. | no change |
| Platform build requirements | the expression is plain `int` arithmetic, no platform API, no Qt-6-only feature | no change |

## Commands

| Step | Exact command (cwd) | Log | Exit |
|---|---|---|---|
| Build the product and the two test targets | `cmake --build build --target zene MidiInputTransformTest ControlNoteScaleVerbsTest -j4` (worktree root) | `logs/build-1.log` | EXIT=0 |
| Input-transform family | `ctest -R MidiInputTransformTest --output-on-failure` (`build/tests`) | `logs/test-1.log` | EXIT=0 - `1/1 Test #345: MidiInputTransformTest ... Passed` |
| Scale family (shared resolver) | `ctest -R ControlNoteScaleVerbsTest --output-on-failure` (`build/tests`) | `logs/test-2.log` | EXIT=0 - `1/1 Test #116: ControlNoteScaleVerbsTest ... Passed` |
| Input-transform functions one by one | `./MidiInputTransformTest` (`build/tests`, the working directory ctest uses) | `logs/test-3.log` | EXIT=0 - `Totals: 19 passed, 0 failed, 0 skipped`; `theChannelFilterAndTheScaleSnap` and `theCommandsUndoAndTheFile` both `PASS`, so the `0xAB5` mask assertion really ran |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-21` | `logs/feature-check-1.log` (+ per-gate logs in `logs/feature-check-1/`) | EXIT=0 - all eight gates PASS |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-21 new-p21-21` | `logs/submit-check-1.log` (gate logs in `logs/feature-check-2/`) | EXIT=0 - `RESULT: PASS - submit`; the five ASK items are answered in `## Self-check` below |
| Regression RED/GREEN | not applicable: FALSE-POSITIVE, no product fix and no new test. No RED or GREEN result is claimed. | - | - |

Gate table from `logs/feature-check-1.log`:

| Gate | Result |
|---|---|
| fork-sources | PASS (exit 0) |
| all-sources-reproduce | PASS (exit 0) |
| no-upstream-regression | PASS (exit 0) |
| check-namespace | PASS (exit 0) |
| no-tautology | PASS (exit 0) |
| doc-figures | PASS (exit 0) |
| complexity | PASS - no new item in your files |
| file-length | PASS - no new item in your files |

## Self-check

- **Regression test FAILS reverted / PASSES restored (exit codes):** not applicable. The verdict is FALSE-POSITIVE
  and no product code changed, so there is no reverted state to run: the shift at
  `src/core/ControlCommandsInputTransform.cpp:91` already sits behind the fold at
  `src/core/ControlScaleSupport.cpp:119`. Adding the suggested modulo would not change any observable result, so a
  test could not distinguish the two states; none was added. The manifest carries a `code-reference` instead, and
  the existing family test was run green (`logs/test-1.log`, EXIT=0).
- **Deterministic test / no timing, sleeps or races:** no test was added or changed. The runs above are the existing
  deterministic suites (`ctest`, EXIT=0 for both), and the direct run of the binary reports `19 passed, 0 failed,
  0 skipped` (`logs/test-3.log`, EXIT=0), so no case was skipped past. No wall-clock, sleep or race is involved.
- **Fix at the cause, every caller and sibling checked:** there is no fix. Callers checked: `scaleSnapMask()` is
  called only from `setTransform()` (`ControlCommandsInputTransform.cpp:110`), and its one data source is
  `resolveScale()` (`:89`). Siblings checked: `scaleMask()` (`src/core/ControlScaleSupport.cpp:125-133`, string form
  of the same set), `ControlCommandsNoteStep.cpp:170-176` (publishes `scaleMask(scale.classes)`),
  `ControlCommandsScale.cpp:94-101` and `ControlCommandsScaleEdit.cpp:127` (same resolver), and the other bit-shift
  mask in the tree, `src/core/ChordTrack.cpp:65`, which shifts through `ChordVocabulary::foldToClass`
  (`src/core/ChordVocabulary.cpp:56-59`) - the same double modulo. All consume 0..11 classes.
- **No collateral damage:** no product, test, save-format or command file was touched; only this report is added.
  Old projects load as before (nothing under `src/` changed), and no limit or check was added at all.
- **FALSE-POSITIVE evidence:** `src/core/ControlScaleSupport.cpp:119` (the fold), `:252` (the only writer of
  `classes`), `:150-166` and `:78-85` (the validated inputs), plus the exercised `0xAB5` assertion at
  `tests/src/core/MidiInputTransformTest.cpp:335`.

## Other findings

None.

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p21-21.md`
