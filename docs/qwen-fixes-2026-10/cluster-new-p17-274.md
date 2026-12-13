FIXED

# Cluster new-p17-274: scaling a sample clip by 1 changed its warp behaviour

## Verdict and evidence

REAL. `clip.time_scale` treated `factor: 1` like any other scale: it switched every sample clip
to `SourceTempo` and wrote a source tempo, even though the caller asked for no time scaling.

The code that did it, at base commit `34b5e30a2` (`src/core/ControlCommandsClipArrange.cpp:189-196`,
the range Luna reported as 189-199):

- `:194` `sample->setWarpTempoMode(WarpTempoMode::SourceTempo);` - unconditional, whatever `factor` is.
- `:195` `sample->setSourceTempo(...)` - with `factor == 1` this is the project tempo in force at the
  call, so the clip is a *leader* at that tempo, not a follower.
- `:197-199` `changeLength(...)`, `setAutoResize(false)`, `Engine::getSong()->setModified()` also ran
  for `factor: 1`, and the journal checkpoint at `:178` recorded an undo step for a call that changed
  nothing.

Why that is a behaviour change and not a no-op:

- `include/SampleClip.h:235` `rendersLinearly()` is `passWarp().empty() && m_tempoMode == FollowProject`,
  so a clip that became `SourceTempo` leaves the linear render path even when its rate is unchanged.
- `src/core/SampleClip.cpp:671-684` `clipFramesPerTick()`: a follower is `Engine::framesPerTick(rate)`,
  a `SourceTempo` leader is `Engine::framesPerTick(rate) * projectTempo / sourceTempo`. Scaling by 1 at
  tempo T0 stores `sourceTempo = T0`; at any later song tempo T the leader plays at `T/T0` of the
  follower's rate. That is the finding's "when": scale by 1, then change the song tempo.

The #4 RED run below shows the two symptoms directly: `warpTempoMode()` came back `1` (`SourceTempo`)
where the untouched control clip has `0` (`FollowProject`), and the MIDI sibling of the same call left
`Engine::projectJournal()->undoDepth()` at 1 for a command that changed nothing.

## Fix

`src/core/ControlCommandsClipArrange.cpp:177-186` - handle the identity after the argument and
preflight checks and before the journal checkpoint, so nothing is written at all:

```cpp
	if (factor == 1.0)
	{
		QJsonObject result{{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("factor"), factor},
			{QStringLiteral("length"), ref.clip->length().getTicks()}};
		return ControlResult::success(result);
	}
```

- It answers the command's result schema (`clip`, `factor`, `length`) and records no `__transaction`,
  the same contract `track.input_transform_set` already keeps for a call that changes nothing
  (`tests/src/core/MidiInputTransformTest.cpp:393-400`), even though that command is also
  `TrueInverse` in the reversibility table (`src/core/ControlReversibilityTableArranger.cpp:183`).
- It sits *after* `scaleFits` (`:172-176`) and the `0.125..8` bound check (`:168-171`), so refusals are
  unchanged; it sits *before* the checkpoint, so an identity call leaves no undo step and no modified
  mark.
- The command description was deliberately left as it is: it describes the scaling path, and changing
  its text would move the `commands_snapshot.json` canary for a bug fix.
- `clip.time_scale` is the only writer of a sample clip's warp mode outside the explicit warp and loop
  import paths (`src/core/ControlCommandsWarpEdit.cpp:300-302`, `src/core/LoopImportWarp.cpp:57-58`,
  each of which sets the mode only when it is asked to). The MIDI branch of the same function is
  covered by the same early return.

## Regression tests

`tests/src/core/RangeEditsTest.cpp` (existing file for this area; registered already in
`tests/fork-sources.txt`), plus one fixture helper `sampleClipWithSound` at `:72`:

- `timeScaleByOneLeavesASampleClipFollowingTheProject` (`:279`) - a `FollowProject` sample clip with a
  real 44.1 kHz source, and a twin clip that is never touched. Asserts the identity call reports the
  clip's length, records no transaction, leaves warp mode `FollowProject`, the source tempo, the
  linear render path, the length and the auto-resize flag exactly as they were, adds no journal step,
  and - after `Song::setTempo` drops the song from 120 to 90 BPM - answers `clipFramesPerTick()` and
  `sampleLength()` exactly like the untouched twin.
- `timeScaleByOneLeavesAMidiClipUntouched` (`:314`) - the sibling clip type: the notes stay where
  `addNote` left them (position 96, length 48 for `Note(length, pos, key)`), the clip length stays, and
  no journal step is recorded.

## Test matrix

| Path | What covers it |
| --- | --- |
| Normal path | factor 1 on a `FollowProject` sample clip: every warp field, the length, the auto-resize flag and the render path stay as they were (`timeScaleByOneLeavesASampleClipFollowingTheProject`). |
| Failure path | `factor` outside `0.125..8` still refused (`InvalidArgs`) and a tick that cannot be scaled still refused (`Refused`): both checks run before the identity branch; the existing `timeScaleMovesNotesOrLeadsTheSample` still asserts the `factor: 20` refusal. |
| Exhaustion path | `scaleFits` (wide arithmetic, `src/core/ControlCommandsClipArrange.cpp:129-142`) still guards every narrowing cast; the identity branch is after it and writes no tick at all. |
| Reconfiguration path | the song tempo changes after the call (120 -> 90 BPM); the scaled clip and its untouched twin return the same rate and sample length. |
| Realtime constraints | control thread only: the handler is reached from `ControlRegistry::invoke`, writes through `SampleClip`/`Clip` setters, and nothing was added to a render path; the new branch allocates only the `QJsonObject` result the command already returns. |
| Undo | an identity call adds no journal step (`undoDepth` unchanged, no `__transaction`); a real scale still records the one Clip checkpoint. |

## Commands and exit codes (all run in this session)

| Run | Command | Exit |
| --- | --- | ---: |
| build-1 | `cmake --build build --target RangeEditsTest -j4` | 0 |
| test-1 | from `build/tests`: `ctest -R RangeEditsTest --output-on-failure` (RED; one wrong expectation of mine in the new MIDI test plus the warp-mode failure) | 8 |
| build-2 | `cmake --build build --target RangeEditsTest -j4` after correcting that expectation | 0 |
| test-2 | from `build/tests`: `ctest -R RangeEditsTest --output-on-failure` (RED: `warpTempoMode 1 vs 0` at `RangeEditsTest.cpp:298`, `undoDepth 1 vs 0` at `:330`) | 8 |
| build-3 | `cmake --build build --target RangeEditsTest -j4` with the fix | 0 |
| test-3 | from `build/tests`: `ctest -R RangeEditsTest --output-on-failure` (GREEN, 1/1) | 0 |
| build-4 | `cmake --build build --target zene -j4` | 0 |
| test-4 | from `build/tests`: `./RangeEditsTest timeScaleByOneLeavesASampleClipFollowingTheProject timeScaleByOneLeavesAMidiClipUntouched` (4 passed) | 0 |
| build-5 | `cmake --build build --target ClipJoinRippleTest ClipLinkTest -j4` | 0 |
| test-5 | from `build/tests`: `ctest -R 'RangeEditsTest\|ClipJoinRippleTest\|ClipLinkTest' --output-on-failure` (3/3) | 0 |
| 4b patch | `git diff -- src/core/ControlCommandsClipArrange.cpp > .../logs/fix.patch` | 0 |
| 4b reverse | `git apply -R .../logs/fix.patch` | 0 |
| build-6 | `cmake --build build --target RangeEditsTest -j4` | 0 |
| test-6 | from `build/tests`: the same two functions, product change reverted (RED, `Totals: 2 passed, 2 failed`) | 2 |
| 4b restore | `git apply .../logs/fix.patch` | 0 |
| build-7 | `cmake --build build --target RangeEditsTest -j4` | 0 |
| test-7 | from `build/tests`: the same two functions (GREEN, `Totals: 4 passed, 0 failed`) | 0 |
| gate-1 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 |

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-274.r1/logs` (`build-1..7.log`,
`test-1..7.log`, `fix.patch`, `gate-1.log`). The gate table:

```
feature-check kads-new-p17-274 (base 34b5e30a2, 2 changed files)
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

## Registration

Both changed files are fork sources already listed: `src/core/ControlCommandsClipArrange.cpp`
(`tests/fork-sources.txt:1767`) and `tests/src/core/RangeEditsTest.cpp`
(`tests/fork-sources.txt:3024`). No new product file, no new test file, so `tests/CMakeLists.txt`
and `tests/fork-sources.txt` need no change, and no inherited file was touched.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R fix.patch` (exit 0), rebuild `build-6.log` (exit 0), run -> exit **2** with
  `Actual (scaled->warpTempoMode()): 1`, `Expected (WarpTempoMode::FollowProject): 0` and
  `Actual (Engine::projectJournal()->undoDepth()): 1`, `Expected (undoSteps): 0` (`test-6.log`).
  Restored: `git apply fix.patch` (exit 0), rebuild `build-7.log` (exit 0), run -> exit **0**,
  `Totals: 4 passed, 0 failed` (`test-7.log`). `ctest -R RangeEditsTest` is likewise exit 8 before the
  fix (`test-2.log`) and exit 0 after (`test-3.log`).
- **The test is deterministic.** No wall clock, no sleep, no thread: the test injects the song tempo
  (`Song::setTempo(120)` then `90`), uses a synthetic 1-second sample buffer at 44100 Hz so the warp
  arithmetic has a real rate, and compares the scaled clip against a twin built the same way. The only
  synchronisation-free machinery involved is the journal depth, read on the test thread.
- **The fix is at the cause and complete.** `timeScale` is the command's single handler; the identity
  branch covers both clip types, and the only other warp-mode writers (`warp.edit`,
  `LoopImportWarp`) set the mode only when asked for it, so they are unaffected. Refusals (`factor`
  range, `scaleFits`) stay ahead of the branch, and the real-scale path below it is untouched
  (`timeScaleMovesNotesOrLeadsTheSample`, `ClipJoinRippleTest`, `ClipLinkTest` all still pass,
  `test-5.log`).
- **No collateral damage.** Only the `factor == 1` call changes. No serialisation, loader, schema or
  saved attribute changed, so old projects load and render as before; the rest of `RangeEditsTest`
  still passes with the fix (`test-3.log`: ctest 1/1 passed; `test-2.log` records the same binary's
  other cases as `Totals: 16 passed, 2 failed`, the two failures being the new tests), including the
  `factor: 2` note scaling, the `factor: 20` refusal and the range edits. `ClipJoinRippleTest` and
  `ClipLinkTest`, which also drive `clip.time_scale`, pass too (`test-5.log`, 3/3). No limit was added
  that another caller could exceed.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The code that
  showed the defect is `src/core/ControlCommandsClipArrange.cpp:189-196` at `34b5e30a2` and the
  contracts it violated are `include/SampleClip.h:235` and `src/core/SampleClip.cpp:671-684`.

## Other findings

None raised; nothing outside this bug was changed.
