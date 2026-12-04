FIXED

# Cluster new-p17-10 (BUG 2): `mixer.adjust` overstated how many channels changed

Worktree `kads-new-p17-10`, branch `bugs/qwen-new-p17-10`, base `8e48d6bd35`.
Logs: round 2 in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-10.r2/logs/`, round 1 in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-10.r1/logs/`. Every EXIT code below is copied from a
file there.

Commits on the branch: `66e60ffc2e` (round 1: the count), `98f0f68d5d` (round-2 QA correction: count the
values held after the write), and the commit that carries this report (round 2: the fitted guard, its
regression test, this report).

## Verdict: REAL, fixed

The command wrote every named channel and answered with the size of the list it was handed, not with the
number of channels it moved (`src/core/ControlCommandsMixerTools.cpp:280` before any change:
`static_cast<int>(channels.size())`). A fader already at its top with its pan at a stop keeps its values
and was still counted. Verdict: REAL.

**Round-2 review point, fixed.** The round-1 count compared the *requested* values with the current ones
before the models fitted them. `AutomatableModel::setValue` stores `fittedValue(value)`
(`src/core/AutomatableModel.cpp:495-525`, `:530-549`), and `fittedValue` (`:637-650`) clamps to the
model's range and snaps a value `lmms::roundAt` holds within `F_EPSILON * step` of 0 or of a stop
(`include/lmms_math.h:253-261`, `F_EPSILON = 1.0e-10f` in `include/lmms_constants.h:35`). A pan of
`1e-15` therefore becomes `0`, yet round 1 counted it as a change. The count now reads the values the
models hold **after** the write: `moveChannel` (`src/core/ControlCommandsMixerTools.cpp:291-302`) keeps
each channel's old fader and pan, writes, and returns whether the model values actually moved. The
regression is `MixerAdjustGainTest::roundedAwayPanDoesNotCountAsAChange`
(`tests/src/core/MixerAdjustGainTest.cpp:167-179`).

**Remaining gap this round closed.** The same pre-fit comparison still decided the "would anything move"
guard (`movesChannel`/`adjustWouldChange`), which runs *before* `addUndoStep` because a checkpoint records
the models at call time. So a move whose only request fitting rounds away recorded an undo step and marked
the project modified while replying `adjusted: 0` - the "nothing to move, no undo step" contract the
product already pins for the clamp case (`MixerToolsTest::aClampOnlyAdjustmentDoesNothing`). The guard now
compares what the models will store: `storedValue` (`:251-265`) mirrors `fittedValue` without the strict
step (the mixer's fader and pan models are built without one - `m_hasStrictStepSize(false)`,
`src/core/AutomatableModel.cpp:150`; only `InstrumentTrack`'s pitch model enables it,
`src/tracks/InstrumentTrack.cpp:81`). The count itself stays the authoritative post-write read-back, so a
mismatch could only over-report a change to the guard, never hide one in the reply.

## The fix (product file `src/core/ControlCommandsMixerTools.cpp`, after the change)

- `:237-241` - `gainFromDb` (BUG 12, unchanged here).
- `:243-249` - `movedValues`: the requested fader and pan, clamped to the channel's range before fitting.
- `:251-265` - `storedValue`: what a model will hold for a requested value, mirroring
  `AutomatableModel::fittedValue` (`src/core/AutomatableModel.cpp:637-650`) for models without a strict
  step. `fittedValue` itself is protected, and the undo step has to be planned before the write.
- `:267-279` - `movesChannel`: the guard's per-channel answer, from `storedValue`.
- `:281-289` - `adjustWouldChange`: unchanged contract (any channel moving?).
- `:291-302` - `moveChannel`: keeps the old values, writes both, and reports whether the models ended
  elsewhere - the post-write comparison the review asked for.
- `:322-328` - `adjust` counts `moveChannel`'s answer and replies with it.
- `:315`, `:318` - the 0-dB/0-pan early return and the no-change early return are untouched, so a no-op
  still records no undo step and reports 0.

Values written, their order, the single `addUndoStep` (`:319-321`), `setModified()`, the validation, the
registration text (`:588`) and the reversibility entry
(`src/core/ControlReversibilityTableDevices.cpp:287`) are unchanged: the reply integer and the guard's
fitted comparison are the only behaviour that moves.

## Callers, siblings and types checked

- One registration (`:588`), one handler; nothing else calls `adjust`.
- `src/gui/shell/ShellCommandMenus.cpp:427-434` ("Adjust Channels Together...") calls the command by name
  and ignores the reply, so no GUI text depends on the count.
- The published schema is a bare `"result_schema": {"type": "object"}`
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json:14427-14429`): no snapshot or docs change,
  and `ControlCommandsSnapshot` passes (`logs/test-5.log`).
- The family convention is counting real changes: `vca.color_members` replies with `colored`, the number
  it actually repainted (`MixerToolsTest::colouringWhatIsAlreadyColoured` asserts 0).
- The other fader writers in `src/core/Control*.cpp` set one absolute value each
  (`ControlCommandsMixer.cpp:186-191`, `:243-248`, `ControlCommandsMixerStrip.cpp:200`) and report no
  count, so nothing else shares the pattern.
- The wider types: `FloatModel::value()` and the model's `fittedValue` are `float`; `storedValue`,
  `movedValues`, `movesChannel` and `moveChannel` all take and return `float`, no narrowing.

## Test matrix

| case | test | what it pins |
|---|---|---|
| normal path (both move) | `MixerAdjustGainTest::theCountNamesEveryChannelThatMoved` (`:203-217`) | two channels that both move report 2, so the count is not pinned to 1; a channel named twice is one channel (`{ch(1), ch(1)}` -> 1), matching the de-duplicating write |
| the bug | `MixerAdjustGainTest::theCountNamesOnlyTheChannelsTheMoveChanged` (`:148-165`) | a fader at `maxValue()` with pan at `1.f` stays put and is not counted: reply 1, and the other channel really moved |
| fitting rounds a change away | `MixerAdjustGainTest::roundedAwayPanDoesNotCountAsAChange` (`:167-179`) | a pan of `1e-15` snaps to 0 in both channels, a zero fader under a +6 dB gain stays 0: only the channel whose fader moved is counted (1, not 2) |
| exhaustion / all fitting-rounded | `MixerAdjustGainTest::aPanRoundedAwayOnEveryChannelChangesNothing` (`:181-201`) | a pan of `1e-15` with `volume_db` 0 changes nothing: reply 0, `journal->undoDepth() == 0`, both pans and faders untouched |
| exhaustion / clamped | `MixerToolsTest::aClampOnlyAdjustmentDoesNothing`, `MixerAdjustGainTest::anExtremeFiniteGainNeverWritesNaNIntoAZeroFader` | nothing moves -> 0 and no undo step; a zero fader under a saturated gain stays 0 and is not counted (1, not 2) |
| undo | `MixerAdjustGainTest::theCountNamesOnlyTheChannelsTheMoveChanged`, `MixerToolsTest::channelsMoveTogether` | one undo step still restores the move; recorded before the write, as before |
| failure path | `MixerToolsTest::mixerAdjustRejectsNaNDecibels`, `mixerAdjustRejectsNaNPan` | non-finite arguments are still refused with `InvalidArgs` and write nothing |
| audio thread | - | the handler runs on the control thread (`ControlRegistry::invoke`); the helpers only read and write `FloatModel` values and add no allocation, lock, wait or log |
| platforms | - | `std::clamp`, `lmms::roundAt` and float arithmetic already used by the models; nothing Qt-version- or compiler-specific added |

`MixerAdjustGainTest.cpp:109-112` (round 1) still carries the corrected count from 2 to 1 in
`anExtremeFiniteGainNeverWritesNaNIntoAZeroFader`: its own scenario keeps channel 1 at zero ("silence
stays silence"), so that channel genuinely does not change. Every NaN assertion there is untouched.

## Commands and EXIT codes (round 2)

All run in `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-10`; logs in
`.../new-p17-10.r2/logs/`.

1. Product file rolled back to the round-1 version (`66e60ffc2e`), QA correction absent, new tests present:

```
cmake --build build --target zene MixerAdjustGainTest MixerToolsTest -j4 > .../build-1.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^MixerAdjustGainTest$' --output-on-failure > .../test-1.log 2>&1; echo EXIT=$?
   -> EXIT=8: FAIL! roundedAwayPanDoesNotCountAsAChange Actual 2 Expected 1 (line 178)
              FAIL! aPanRoundedAwayOnEveryChannelChangesNothing Actual 2 Expected 0 (line 196)
```

2. QA correction back in place, guard still pre-fit (RED for this round's change):

```
cmake --build build --target zene MixerAdjustGainTest MixerToolsTest -j4 > .../build-2.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^MixerAdjustGainTest$' --output-on-failure > .../test-2.log 2>&1; echo EXIT=$?
   -> EXIT=8: FAIL! aPanRoundedAwayOnEveryChannelChangesNothing Actual (undoDepth) 1 Expected 0 (line 197)
```

3. Two compile errors of mine on the way to the guard, both fixed (recorded, not hidden):

```
cmake --build ... > .../build-3.log 2>&1   -> EXIT=2: "'float lmms::AutomatableModel::fittedValue(float) const' is protected within this context"
cmake --build ... > .../build-4.log 2>&1   -> EXIT=2: "no matching function for call to 'lmms::FloatModel::step() const'" (needs step<float>())
```

4. GREEN with the guard, family run:

```
cmake --build build --target zene MixerAdjustGainTest MixerToolsTest -j4 > .../build-5.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^(MixerAdjustGainTest|MixerToolsTest|MixerOrderByTracksTest|ControlCommandsSnapshot)$' --output-on-failure > .../test-3.log 2>&1; echo EXIT=$?
   -> EXIT=0, 4/4 passed
```

5. Step 4b, the test proves the guard fix:

```
git diff -- src/core/ControlCommandsMixerTools.cpp > .../fix.patch   -> DIFF_EXIT=0
git apply -R .../fix.patch                                          -> REVERT_EXIT=0
cmake --build build --target zene MixerAdjustGainTest MixerToolsTest -j4 > .../build-6.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^MixerAdjustGainTest$' --output-on-failure > .../test-4.log 2>&1; echo EXIT=$?
   -> EXIT=8: FAIL! aPanRoundedAwayOnEveryChannelChangesNothing Actual (undoDepth) 1 Expected 0 (line 197)
git apply .../fix.patch                                             -> REAPPLY_EXIT=0
cmake --build build --target zene MixerAdjustGainTest MixerToolsTest -j4 > .../build-7.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^(MixerAdjustGainTest|MixerToolsTest|MixerOrderByTracksTest|ControlCommandsSnapshot)$' --output-on-failure > .../test-5.log 2>&1; echo EXIT=$?
   -> EXIT=0, 4/4 passed
```

6. The other commands registered in the changed file keep their behaviour:

```
cmake --build build --target ControlChainPresetTest DeviceCopyTest MeterTapTest -j4 > .../build-8.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^(ControlChainPresetTest|DeviceCopyTest|MeterTapTest)$' --output-on-failure > .../test-6.log 2>&1; echo EXIT=$?
   -> EXIT=0, 3/3 passed
```

7. Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1; echo EXIT=$?
   -> EXIT=0
   PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology / doc-figures
   PASS complexity ("no new item in your files") / file-length ("no new item in your files")
   RESULT: PASS
```

No new file: `tests/fork-sources.txt:3823` (test) and `:1866` (product) already list the two changed files,
so the registration lists are unchanged.

Round 1's evidence is in `.../new-p17-10.r1/logs/`: `test-1.log` EXIT=8 before any fix,
`test-3.log` EXIT=0 4/4, `test-4.log` EXIT=8 with the product change reverted, `test-5.log` EXIT=0 2/2,
`gates-1.log` EXIT=0.

## Self-check

Answers to the pre-submit check's ASK items, with the evidence above.

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** The
  patch dance in section 5: revert `fix.patch` -> `test-4.log` EXIT=8 on
  `aPanRoundedAwayOnEveryChannelChangesNothing` (`undoDepth` 1, expected 0); reapply -> `test-5.log`
  EXIT=0, 4/4. The QA correction's own regression is proven in section 1: with the round-1 product file in
  place, `roundedAwayPanDoesNotCountAsAChange` fails (Actual 2, Expected 1) in `test-1.log` EXIT=8.
  Round 1's logs prove the original defect the same way (`r1/test-1.log` EXIT=8, `r1/test-4.log` EXIT=8).
- **The test is deterministic.** Every value is injected through the models (`setValue(maxValue())`, pan
  `1.f`/`0.5f`/`0.f`, pan `1e-15`) and the command is invoked synchronously through
  `ControlRegistry::instance()->invoke`; the comparisons are exact float compares of values the test chose.
  Sessions start from a clean project: `init()` clears it and rebuilds three channels
  (`MixerAdjustGainTest.cpp:93-97`), and `initTestCase` stops the audio device
  (`:82-84`, `Engine::audioEngine()->audioDev()->stopProcessing()`), so no audio period touches the faders.
  No sleeps, clocks, timers or threads were added, and no skip/`QEXPECT_FAIL` exists in the file.
- **The fix is at the cause and complete: every caller and sibling was checked.** The count comes from
  `moveChannel`'s post-write model read (`:291-302`) and the guard from the same fitting rule the write
  applies (`storedValue`, `:251-265`), so no decision compares requested values any more. One registration
  (`:588`), one handler; the GUI ignores the reply; the schema is a bare object, so
  `ControlCommandsSnapshot` passes; the reversibility entry still describes the same checkpoint mechanism.
  The other writers in `src/core/Control*.cpp` set absolute values and report no count. Siblings in the
  changed file (listed below) do not call the helpers. The `float` types are used end to end.
- **No collateral damage.** No save, load, schema, snapshot, project-file or settings code was touched:
  the product change is the reply integer and the fitted guard, so old projects and saved data load as
  before. No limit or check was added, so no caller can be newly rejected; the validation and the 0-dB
  early return are unchanged. Undo is still one step, recorded in the same place for the same models; the
  no-op contract now also holds for fitting-rounded moves (`aPanRoundedAwayOnEveryChannelChangesNothing`),
  while the clamp and NaN tests still pass (`test-5.log`).
- **ALREADY-FIXED or FALSE-POSITIVE evidence: not applicable.** The verdict is FIXED; the reverted runs
  show the old answers coming back (2 channels counted; an undo step for a rounded-away pan).
- **Sibling commands in the changed command file.** This file registers `mixer.options` (`:556`),
  `mixer.send_enable` (`:560`), `mixer.create_return` (`:564`), `mixer.channel_eq` (`:569`),
  `meter.set_reference` (`:574`), `meter.input` (`:577`), `track.set_delay` (`:579`), `routing.usage`
  (`:582`), `routing.matrix` (`:584`), `mixer.find` (`:586`), `mixer.adjust` (`:588`),
  `mixer.order_by_tracks` (`:592`), `vca.color_members` (`:594`), `chain.bypass_all` (`:599`) and
  `chain.clean` (`:602`). Each is a separate handler; none calls `adjust` or any helper this change
  added or altered (the only uses of `movedValues`, `storedValue`, `movesChannel` and `moveChannel` are
  inside the adjust family), and the diff touches no other part of the file. `chain.apply`, `chain.copy`,
  `chain.get_state`, `chain.list`, `chain.receive`, `chain.remove`, `chain.rename`, `chain.save`,
  `meter.arm`, `meter.get_state`, `meter.inputs` and `meter.measure_file` are registered in other command
  files, untouched here. Their tests pass: `test-6.log` EXIT=0 (3/3) and `ControlCommandsSnapshot` in
  `test-5.log` EXIT=0.
- **git status.** After the commit the working tree is clean; `git status --porcelain` printed nothing,
  and no untracked `Testing/` directory exists in this worktree (`ls` of the worktree root shows none).

## Other findings

- `MixerAdjustGainTest`'s `anExtremeFiniteGainNeverWritesNaNIntoAZeroFader` carried the overstated count
  (2) next to its own "silence stays silence" assertion; corrected here to 1.
- `AutomatableModel::fittedValue` is protected, so the command cannot ask a model what it would store;
  `storedValue` restates the non-strict part of it. If a future change enables a strict step on the mixer
  models, the guard could over-report a change - the reply, which reads the models after the write, stays
  exact. Exposing a public "what would you store" accessor would remove that duplication.
- Round-2 `build-3.log`/`build-4.log` are my own compile errors (protected `fittedValue`, `step<float>()`),
  kept in the log folder rather than deleted.
