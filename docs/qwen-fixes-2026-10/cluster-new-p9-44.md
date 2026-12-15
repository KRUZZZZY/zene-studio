FALSE-POSITIVE

# cluster new-p9-44 - "Mixer model checkpoints may outlive the channel that owns them"

Finding (Luna patrol, confidence low, tier `new:needs_context`), `src/core/ControlCommandsMixer.cpp:159`
at the time it was filed:

> Volume and pan checkpoints are attached to models owned by a `MixerChannel`. `mixer.remove_channel` can
> destroy that channel without an undo step, while the journal may still need those models for an earlier
> checkpoint. […] If the journal retains the model reference, replay dereferences a destroyed model.

The conditional in the finding is the whole question, and the answer is no: **the journal never retains a
model reference.** A checkpoint is an ID and a serialised state document; the ID is released by the model's
own destructor and then resolves to nothing. The consequence the finding predicts - replay dereferencing a
destroyed model - cannot happen, and does not happen when the sequence is driven for real (log below).

## Evidence: a checkpoint holds no model reference

| What | Where |
| --- | --- |
| A captured object is `joID` + `DataFile` (serialised XML) + byte count. No pointer. | `include/ProjectJournal.h:433-450` |
| A step is `QVector<SavedObject>` plus closures. No pointer. | `include/ProjectJournal.h:452-471` |
| A checkpoint is taken by serialising the object right then: `jo->saveState(...)`. | `src/core/ProjectJournal.cpp:64-70` |
| The multi-object form (`addUndoStep(QVector<JournallingObject*>)`) serialises each object immediately as well - the pointer vector does not outlive the call. | `src/core/ProjectJournal.cpp:288-310`; `src/core/ControlReversibility.cpp:154-159` |
| Replay resolves the ID through the id map and returns early on `nullptr`. | `src/core/ProjectJournal.cpp:75-78` (`restoreState`), `:106-116` (`restoreStep`) |
| `journallingObject(id)` answers `nullptr` for a freed id. | `include/ProjectJournal.h:411-418` |
| A destroyed journalling object releases its id in its destructor. | `src/core/JournallingObject.cpp:60-66` |
| `freeID()` is `reallocID(id, nullptr)` - the key stays, the value becomes `nullptr`. | `include/ProjectJournal.h:384-387`; `src/core/ProjectJournal.cpp:342-349` |
| An id is never handed out twice: `allocID()` skips every key already in the map, including freed ones. | `src/core/ProjectJournal.cpp:333-339` |

A `MixerChannel` owns its fader and pan as member models (`include/Mixer.h:128`, `m_volumeModel`), so
`Mixer::deleteChannel`'s `delete ch` (`src/core/Mixer.cpp:1550-1551`) runs both models' destructors, hence
`freeID()` for both journal ids. `mixer.remove_channel` is exactly that path
(`src/core/ControlCommandsMixer.cpp:333-386`).

## Evidence: the sequence driven, not argued

A temporary probe in `tests/src/core/MixerToolsTest.cpp` (removed again; the committed test below asserts the
same two facts) drove: `mixer.set_volume ch-2` -> `mixer.remove_channel ch-2` -> undo. Log
`test-1-experiment.log`:

```
EXPERIMENT after the delete: journallingObject(8414655) = nullptr, undo depth 2
EXPERIMENT control.undo after the delete: ok=0 kind=irreversible message=cannot undo 'mixer.remove_channel'
  (class 'snapshot'): the channel's full state is in the transaction's before-state, but there is no command
  that recreates a channel WITH state ... ; instead: recreate the channel with mixer.add_channel and
  re-apply name, gain, mute/solo and sends from before ...
EXPERIMENT Ctrl+Z: ch-1 fader now 1.000, undo depth 2 -> 0
```

The deleted channel's fader id resolves to `nullptr`: nothing live is named, nothing is dereferenced, and the
run completed with 3 passed / 0 failed. That is the finding's "if" answered by measurement.

## The one thing in the finding that is true, and is intended

The dead step does stay on the stack until an undo consumes it, and `ProjectJournal::undo()` then *skips* it
and unwinds the next step down (`src/core/ProjectJournal.cpp:170`, `if( !did ) { continue; }`) - which is the
`depth 2 -> 0` line above. That is documented, deliberate behaviour with a named contract, not a defect:

- `docs/UNDO-BOUNDS.md:210-213`: "A step whose objects are GENUINELY gone is still skipped rather than
  refused: that remains `ProjectJournal::undo()`'s documented historical behaviour and is not what this fix
  addresses."
- `include/ProjectJournal.h:189-192` says the newer `rollBackTopStep()` behaves differently *on purpose*:
  "unlike undo(), a step whose objects are gone does not reach the step below it".

The command surface never reaches the skip in this scenario anyway: `mixer.remove_channel` is declared
`RC::Snapshot, false` (`src/core/ControlReversibilityTableSnapshot.cpp:125-132`) and records
`reversible:false` (`src/core/ControlCommandsMixer.cpp:376`), and `control.undo` answers a typed
`irreversible` refusal instead of unwinding an older step
(`src/core/ControlCommandsControl.cpp:423-429`, reached from `:473`; message in the log above). Only the GUI's Ctrl+Z
(`MainWindow::undo`, `src/gui/MainWindow.cpp:1759-1762`) walks the journal directly, and there the skip is the
behaviour the two documents above declare. Changing it would be a project-wide undo-semantics decision
(every deleted track/clip/device step), not a mixer bug fix, and it is outside this finding's scope.

## Siblings the finding names, checked one by one

| Path | Step it records | Retains a model/channel pointer? |
| --- | --- | --- |
| `mixer.set_volume` | `channel->m_volumeModel.addJournalCheckPoint()` (`src/core/ControlCommandsMixer.cpp:190`) | no - `src/core/ProjectJournal.cpp:64-70` |
| `mixer.set_pan` | `channel->m_panModel.addJournalCheckPoint()` (`src/core/ControlCommandsMixer.cpp:247`) | no - same call |
| `mixer.adjust` (multi-channel) | `QVector<JournallingObject*> models` -> `addUndoStep(models)` *before* the writes (`src/core/ControlCommandsMixerTools.cpp:270-278`) | no - `addJournalCheckPoint` serialises each object at push time (`src/core/ProjectJournal.cpp:292-299`) |
| `mixer.crossfader` | position: closure over two `float`s; side: `addUndoStep({&channel->m_crossfadeSideModel})` (`src/core/ControlCommandsMixerMeters.cpp:141-150`) | no - values, and a state capture |
| `mixer.create_return` | closure over the new channel's persistent `int` id, held in a `shared_ptr<int>` (`src/core/ControlCommandsMixerTools.cpp:185-192`) | no - an id, re-resolved by `deleteChannel` on replay |
| `mixer.add_channel` / `bus.create` | closures over the `Mixer*` singleton and a channel count (`src/core/ControlCommandsMixer.cpp:295-302`, `src/core/ControlCommandsBus.cpp:112-119`) | no - `Engine::mixer()` outlives every channel |
| mixer snapshots (store/recall) | `MixerChannelState {int id; float volume; float pan; ...}` (`include/MixerSnapshots.h:50-58`) | no - ids and values |

Every one of them either serialises at push time or records a value/id, and all of them resolve their target
again when the step runs. Nothing in this family keeps a `MixerChannel*` or a model pointer past the call.

## The committed test

`tests/src/core/MixerChannelPanTest.cpp`: `aRemovedChannelsPanCheckpointResolvesToNothing` (new slot,
appended last). It drives the finding's own sequence through the real commands on a live engine -
`mixer.set_pan` on a channel, `mixer.remove_channel` on it, then one undo - and asserts the two facts the
verdict rests on: the removed channel's pan-model id resolves to `nullptr` in the journal after being
verified non-null while the channel lived, so the check is not vacuous (the fader model of the same channel
takes the same destructor path - measured for the fader id by the probe above, `journallingObject(8414655) =
nullptr`); and `control.undo` refuses the irreversible removal typed instead of unwinding an older step. It is a
**characterisation test for the verdict, not a regression test**: there is no product change, so it passes
before and after - nothing is claimed that a reversed patch could fail.

The slot was first written in `tests/src/core/MixerToolsTest.cpp` (`test-3-newslot.log`) and moved here when
the file-length gate flagged that file at 521 code lines: `submit-1.log` records `FAIL file-length - NEW: new
file over 500 lines: tests/src/core/MixerToolsTest.cpp (521)`. `MixerToolsTest.cpp` is byte-identical to the
branch tip again (`git diff HEAD~1 -- tests/src/core/MixerToolsTest.cpp` is empty), and the gate is green in
`gates-2.log`. No gate, limit or baseline was touched.

## Commands and exit codes (copied from the logs in the run's log folder)

| Command | Log | Exit |
| --- | --- | --- |
| `cmake --build build --target MixerToolsTest -j4` (temporary probe) | `build-1-experiment.log` | 0 |
| `cd build/tests && ./MixerToolsTest experimentRemovedChannelCheckpoint` | `test-1-experiment.log` | 0 |
| `cmake --build build --target MixerToolsTest -j4` (test, first home) | `build-2-test.log` | 0 |
| `cd build/tests && ctest -R MixerTools --output-on-failure` | `test-2-mixertools.log` | 0 |
| `cd build/tests && ./MixerToolsTest aRemovedChannelsFaderCheckpointResolvesToNothing` | `test-3-newslot.log` | 0 |
| `cd build/tests && ctest -R Mixer` | `test-4-mixer-family.log` | 8 - see below |
| `cmake --build build --target MixerChannelPanTest MixerListenTest MixerAdjustGainTest MixerOrderByTracksTest -j4` | `build-3-family.log` | 0 |
| `cd build/tests && ctest -R "MixerToolsTest\|MixerChannelPanTest\|MixerListenTest\|MixerAdjustGainTest\|MixerOrderByTracksTest" --output-on-failure` | `test-5-family.log` | 0 (5/5 passed) |
| `cmake --build build --target MixerChannelPanTest MixerToolsTest -j4` (test moved) | `build-4-moved.log` | 0 |
| `cd build/tests && ctest -R "MixerToolsTest\|MixerChannelPanTest\|MixerListenTest\|MixerAdjustGainTest\|MixerOrderByTracksTest" --output-on-failure` | `test-6-family-moved.log` | 0 (5/5 passed) |
| `cd build/tests && ./MixerChannelPanTest aRemovedChannelsPanCheckpointResolvesToNothing` | `test-7-panslot.log` | 0 (`PASS`, 3 passed / 0 failed) |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (first run, before the move) | `gates-1.log` | 0 (8/8 PASS) |
| `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-44` (first run) | `submit-1.log` | 1 - the file-length FAIL quoted above |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (after the move) | `gates-2.log` | 0 (8/8 PASS) |
| `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-44` (after the move) | `submit-2.log` | 0 (`RESULT: PASS - submit`) |
| `git status --porcelain` (after the commits of the test and this report) | `status-1.log`, `status-2.log` | 0, no output - tree clean |

The completion check was run once per commit that changed the report; its newest log in this folder is the
one after the last commit, always `RESULT: PASS - submit`, exit 0.

Why `ctest -R Mixer` exited 8 and why it is not a regression: this build tree has only `zene` and the test
targets I built, so 24 of the 26 matching tests are `***Not Run` ("Could not find executable
…/build/tests/MixerBusFreezeTest"), and the two that exist ran and passed (`MixerFadersPortability`).
`test-4-mixer-family.log` names all 24. After building the four mixer tests this finding touches, the same
selection passes 5/5 (`test-5-family.log`, `test-6-family-moved.log`, exit 0), including `MixerListenTest`,
whose own `aSendPanUndoFollowsItsChannelsThroughAReorder` already covers "send pan -> delete the channel ->
undo".

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it"** - not applicable and
   said so plainly: the verdict is FALSE-POSITIVE, there is **no product change** (`git diff` for
   `src/`, `include/`, `plugins/` is empty), so step 4b cannot produce a red/green pair. The committed test
   is a characterisation test; it passed the first time it was run, in either home
   (`test-3-newslot.log`, `test-7-panslot.log`, both exit 0).
2. **"The test is deterministic"** - no clock, no sleep, no thread. It drives commands on the engine's UI
   thread (`ControlRegistry::setReady(true)` in `initTestCase`) and asserts values: an id that was non-null
   becomes null, and a command's typed refusal. No injected timestamp is needed because nothing is timed.
3. **"The fix is at the cause and complete"** - there is no cause to fix; the completeness work was checking
   every caller and sibling of the checkpoint machinery, listed in the table above. The product declarations
   the finding points at (`addJournalCheckPoint` in all three forms, `restoreStep`, `restoreState`, `undo`,
   `freeID`) were read end to end, together with every mixer command that pushes a step - and none of them
   was changed.
4. **"No collateral damage"** - no product file changed, so no behaviour, format or bound changes. The only
   tracked change is a new test slot, and `git status` is clean after the commit.
5. **"If your verdict is FALSE-POSITIVE: the code (file:line) or the intended contract"** - both:
   `include/ProjectJournal.h:433-471`, `src/core/ProjectJournal.cpp:64-78`, `:288-310`, `:333-349`,
   `src/core/JournallingObject.cpp:60-66` (the storage design), and `docs/UNDO-BOUNDS.md:210-213` with
   `include/ProjectJournal.h:189-192` (the skip contract).

## Other findings (not fixed here)

- **GUI Ctrl+Z and the command surface disagree about a step whose objects are gone.** `MainWindow::undo`
  (`src/gui/MainWindow.cpp:1759-1762`) calls `ProjectJournal::undo()` directly and so skips the dead step and
  unwinds the next one down (measured: one Ctrl+Z took the stack from depth 2 to 0), while `control.undo`
  refuses typed. Both behaviours are documented (`docs/UNDO-BOUNDS.md:210-213`,
  `include/ProjectJournal.h:189-192`), so this is a design question for the queue, not a bug this job may
  change: making `undo()` stop at a dead step would change undo semantics for every deleted track, clip and
  device in the project.
- `ctest -R Mixer` cannot run 24 of its 26 tests in this build tree because their binaries were never built
  here (`test-4-mixer-family.log`). Building the whole test tree before a family sweep would avoid reading
  "Not Run" as a regression.
