FIXED

# Cluster new-p20-6 — setting a track to its current mixer channel cost an undo step

## Finding

> BUG 11: Setting a track to its current mixer channel may create a no-op undo step
> where: `src/core/ControlCommandsTrackChannel.cpp:58-62`
> what: The handler adds a journal checkpoint without checking whether the channel changes. If the
> journal retains explicit checkpoints with unchanged values, this creates an undo entry for a no-op.
> when: Call `track.set_mixer_channel` with the track's current channel, then undo; the undo may
> consume a step without changing the route.
> fix: Return without a checkpoint when `previous == channel->index()`.
> difficulty: easy, confidence: low

## Verdict: REAL

The handler took its journal checkpoint before it compared the requested channel with the one the
track already had. Line numbers are the state before this change:

- `src/core/ControlCommandsTrackChannel.cpp:82-90`: `const int previous = model->value();` then
  `model->addJournalCheckPoint();` at `:86`, then `setRange` / `setValue`. The checkpoint is pushed
  unconditionally; nothing compares `previous` with `channel->index()`.
- `ProjectJournal::addJournalCheckPoint` pushes a step whenever the journal journals, with no
  value comparison of its own: `src/core/ProjectJournal.cpp:260-276` (push at `:275`).
- `AutomatableModel::setValue` returns *before* its own checkpoint when the fitted value equals the
  stored one (`src/core/AutomatableModel.cpp:495-503`). So on a no-op the explicit checkpoint was the
  **only** step the call left — nothing followed to make it meaningful.
- The registry does not clean that up either: `mergeCheckpointsFrom` leaves a window of one step
  alone (`src/core/ProjectJournal.cpp:372`), `runHandler` merges by serial
  (`src/core/ControlRegistry.cpp:541-546`), and `changedNothing` suppresses a call only when it left
  **no** step (`src/core/ControlRegistry.cpp:322-325`: `if (step != 0 || ...) return false;`). A
  no-op therefore became `changed: true` with a reversible transaction record of its own.

Reproduced before anything was changed, `logs/0004-test-red.log` (test added, product untouched):

```
FAIL!  : TrackFolderTest::aNoOpMixerChannelSetCostsNoUndoStep() 'journal->undoDepth() == depth'
         returned FALSE. (a no-op mixer-channel set cost an undo step)
FAIL!  : TrackFolderTest::aRoutedChildNamedToItsFoldersChannelCostsNoUndoStep()
         'journal->undoDepth() == depth' returned FALSE. (naming the folder's own channel cost an undo step)
Totals: 44 passed, 2 failed
EXIT=8
```

That is the reported state exactly: the no-op pushes a journal step, so the next `control.undo`
unwinds a step that restores the value it already had and the real route change beneath it stays.

### A second half of the same defect, found while proving the first

Removing only the checkpoint is not enough if the reply still advertises `__transaction`: the
registry downgrades a journal-inverse claim with **no step behind it** to irreversible
(`ControlRegistry::recordTransactionOf`, `src/core/ControlRegistry.cpp:662-668`), and the next
`control.undo` then refuses it (`undoRecordedJournalStep`,
`src/core/ControlCommandsControl.cpp:436-438`). Measured, `logs/0006-test-green.log` — with the
checkpoint removed but the transaction kept, both slots failed at the undo, not at the depth:

```
FAIL!  : TrackFolderTest::aNoOpMixerChannelSetCostsNoUndoStep()
         'ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok' returned FALSE.
Totals: 44 passed, 2 failed
EXIT=8
```

So the fix has to remove both: the step **and** the reversible claim.

## Fix

`src/core/ControlCommandsTrackChannel.cpp:82-96` — the handler reads `previous`, derives the
previous channel id once, and returns the schema's four fields without a checkpoint, without a
write and without `__transaction` when `previous == channel->index()`:

```cpp
const int previous = model->value();
const QString channelNameBefore = channel->m_name;
const QString previousId = channelIdOf(Engine::mixer()->mixerChannel(previous));
if (previous == channel->index())
{
    return ControlResult::success(QJsonObject{{QStringLiteral("track"), trackId},
        {QStringLiteral("channel"), previousId}, {QStringLiteral("index"), channel->index()},
        {QStringLiteral("previous"), previousId}});
}
model->addJournalCheckPoint();
...
```

Choices:

- **No checkpoint and no write**, not an empty step and not a `setRange`/`setValue` pair that
  happens to be idempotent. The model is left exactly as found, which is what "the value it already
  has" means in `ControlRegistry::changedNothing`'s own comment (`src/core/ControlRegistry.cpp:320-322`).
  A later real call sets the range before writing, as before.
- **No `__transaction`.** A record with no step is one `control.undo` refuses; the honest answer for
  a call that changed nothing is the shape the registry already reads as unchanged (the note-verb
  family, `tests/src/core/ControlNoteNoOpUndoTest.cpp`, and `ControlRegistry.cpp:560` "a value it already
  has"). The reply keeps every field the result schema promises, so no client loses a field.
- **One early return covers both paths into the decision**: a plain track naming its own channel,
  and a routed child naming its folder's channel (the no-op the BUG-4536 comment at
  `src/core/ControlCommandsTrackChannel.cpp:59-66` says must stay allowed). The BUG-4536 refusal
  check runs before it, unchanged.
- The real-change path is byte-for-byte what it was: one checkpoint, `setRange`, `setValue`, the
  Q050-212 channel-name branch, and the same `control.undo` transaction.

### Callers and siblings checked

- Callers of `track.set_mixer_channel`: the control socket/Lua registry, the track header and the
  Inspector's channel menu (`src/gui/shell/InspectorPanel.cpp:240-247`, which only reads `.ok`), and
  `tests/control-workflow-models.py:155`, `tests/control-engine-wiring.py:91-95`,
  `tests/control-mixing-routing.py`, `tests/ImportTrackIoTest.cpp:105`,
  `tests/src/gui/TrackRouteDropTest.cpp` — every one of them names a *different* channel, so the
  reply they get is unchanged. `tests/control-engine-wiring.py:94` re-sets the previous channel
  after an undo (a no-op) and reads `previous`; that field is still answered.
- Sibling in the same command family: `track.set_routing`'s no-op returns early without a
  checkpoint too (`src/core/ControlCommandsTrackFolder.cpp:236-250`). Its reply does still carry a
  transaction; that difference is recorded under Other findings rather than changed here.
- The refusal path (BUG 4535/4536) is untouched and its regression
  (`TrackFolderTest::reassigningARoutedChildsMixerChannelIsRefused`) still passes.
- No audio-thread code is touched: the handler runs on the caller's thread through the registry,
  writes an `IntModel` and a journal step, exactly as before. The new branch allocates nothing
  beyond the `QJsonObject` the success reply already built, and does so only on the control thread,
  never per period.

## Test matrix

| Path | Test | Result |
|---|---|---|
| Normal: a real change still costs exactly one step and one undo takes it back | `TrackFolderTest::aNoOpMixerChannelSetCostsNoUndoStep` (positive control inside the slot) | PASS |
| Failure/no-op: naming the current channel leaves no step, no record, and the next undo still work | `TrackFolderTest::aNoOpMixerChannelSetCostsNoUndoStep` | PASS |
| Reconfiguration: a routed child naming its folder's own channel is a no-op and costs no step; the routing switch beneath it still undoes | `TrackFolderTest::aRoutedChildNamedToItsFoldersChannelCostsNoUndoStep` | PASS |
| Refusal (BUG 4535/4536): a routed child naming another channel is refused typed and costs no step | `TrackFolderTest::reassigningARoutedChildsMixerChannelIsRefused` (existing) | PASS |
| Exhaustion/bounds: the no-op pushes nothing, so `ProjectJournal`'s count/byte bounds and the eviction hold are untouched | — (no code path reaches them) | n/a |
| Audio thread: the handler is not called from the render path | — (see above) | n/a |
| Supported platforms: C++20, Qt 5/6-compatible API only (`QJsonObject`, `QStringLiteral`); no Qt-6-only call added | build (below) | PASS |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-6.r1/logs`.

| # | Command (worktree root unless `build/tests`) | Log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target TrackFolderTest -j4` | `0001-build-baseline.log` | 0 |
| 2 | `ctest -R "^TrackFolderTest$" --output-on-failure` | `0002-test-baseline.log` | 0 |
| 3 | `cmake --build build --target TrackFolderTest -j4` (tests added) | `0003-build-red.log` | 0 |
| 4 | `ctest -R "^TrackFolderTest$" --output-on-failure` — RED | `0004-test-red.log` | 8 |
| 5 | `cmake --build build --target zene TrackFolderTest -j4` | `0005-build-green.log` | 0 |
| 6 | `ctest -R "^TrackFolderTest$" --output-on-failure` — checkpoint-only fix | `0006-test-green.log` | 8 |
| 7 | `cmake --build build --target zene TrackFolderTest -j4` | `0007-build-green2.log` | 0 |
| 8 | `ctest -R "^TrackFolderTest$" --output-on-failure` — test 2 driving `setMode` directly | `0008-test-green2.log` | 8 |
| 9 | `cmake --build build --target zene TrackFolderTest -j4` | `0009-build-green3.log` | 0 |
| 10 | `ctest -R "TrackFolder" --output-on-failure` (family; menu binary not built yet) | `0010-test-green3.log` | 8 |
| 11 | `cmake --build build --target TrackFolderMenuTest -j4` | `0011-build-menu.log` | 0 |
| 12 | `ctest -R "TrackFolder" --output-on-failure` — GREEN | `0012-test-family-green.log` | 0 |
| 13 | `git diff -- src/core/ControlCommandsTrackChannel.cpp > .../fix.patch` | `0013-patch.log` | 0 |
| 14 | `git apply -R .../fix.patch` (product fix removed, test kept) | `0013-patch.log` | 0 |
| 15 | `cmake --build build --target zene TrackFolderTest -j4` | `0014-build-4b-red.log` | 0 |
| 16 | `ctest -R "^TrackFolderTest$" --output-on-failure` — 4b RED | `0015-test-4b-red.log` | 8 |
| 17 | `git apply .../fix.patch` (product fix restored) | `0016-patch-restore.log` | 0 |
| 18 | `cmake --build build --target zene TrackFolderTest -j4` | `0017-build-4b-green.log` | 0 |
| 19 | `ctest -R "TrackFolder" --output-on-failure` — GREEN again | `0018-test-family-after-restore.log` | 0 |
| 20 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `0019-gates.log` | 0 |

Step 16 output (the failing half of 4b), from `0015-test-4b-red.log`:

```
FAIL!  : TrackFolderTest::aNoOpMixerChannelSetCostsNoUndoStep() 'journal->undoDepth() == depth'
         returned FALSE. (a no-op mixer-channel set cost an undo step)
FAIL!  : TrackFolderTest::aRoutedChildNamedToItsFoldersChannelCostsNoUndoStep()
         'journal->undoDepth() == depth' returned FALSE. (naming the folder's own channel cost an undo step)
1/1 Test #472: TrackFolderTest ..................***Failed
EXIT=8
```

Step 19 output, from `0018-test-family-after-restore.log`:

```
1/3 Test #472: TrackFolderTest ..................   Passed    1.22 sec
2/3 Test #546: TrackFolderMenuTest ..............   Passed    4.04 sec
3/3 Test #960: ControlTrackFolderTranscript .....***Skipped   3.32 sec
100% tests passed out of 3
EXIT=0
```

`ControlTrackFolderTranscript` reports `***Skipped` (its Python driver exits through ctest's skip
code in this environment, with no output) both before and after this change; it is not a skip added
by this job, and no test was weakened, skipped or removed here.

Gates (`0019-gates.log`):

```
feature-check kads-new-p20-6 (base 8e48d6bd3, 3 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Registration

`src/core/ControlCommandsTrackChannel.cpp` is already a fork source (`tests/fork-sources.txt`).
The changed test file, `tests/src/core/TrackFolderTest.cpp`, is an inherited file and gets one new
reason line in `tests/upstream-modifications.txt` for cluster new-p20-6, committed with the fix and
the test.

## Other findings

Not fixed here (different commands, outside this job's scope):

1. **`track.set_pinned` has the same no-op checkpoint.** `src/core/ControlCommandsTrackFolder.cpp:192-200`
   takes `folder->addJournalCheckPoint()` before `setPinned(value)` compares anything, so pinning a
   folder to the pin state it already has leaves a journal step that restores the value it had.
2. **`track.set_routing`'s no-op reply records a step-less reversible transaction.**
   `src/core/ControlCommandsTrackFolder.cpp:236-250` returns early (no step) but still inserts
   `__transaction`; `ControlRegistry::recordTransactionOf` (`src/core/ControlRegistry.cpp:662-668`)
   downgrades it to irreversible, so the next `control.undo` refuses with `irreversible`
   (`src/core/ControlCommandsControl.cpp:436-438`) even though the routing switch beneath is a real
   step. This job's command now avoids that shape; the sibling was left alone.
3. **A test helper that never runs.** `tests/src/core/TrackFolderTest.cpp` has a private member
   `aNoOpRoutingReportsReversibleWithoutStealingTheNextUndo()` declared below `private:`, i.e. it is
   not a slot and never executes: `./build/tests/TrackFolderTest aNoOpRoutingReportsReversibleWithoutStealingTheNextUndo`
   answers `Unknown test function` and `-functions` does not list it. Its assertions about item 2
   are therefore unverified by the suite.

## Self-check

(filled in from the completion check below)
