ALREADY-FIXED

# cluster new-p15-197: queued script commands can retain pointers to deleted models

new-p15-197: ALREADY-FIXED

## Verdict: ALREADY-FIXED (duplicate of cluster new-p14-290)

The finding describes the pre-fix state of `src/core/ScriptBindings.cpp`. On this branch the
defect is fixed: commit `7af4441e8f` ("Guard queued script commands against deleted targets
(cluster new-p14-290)") is an ancestor of HEAD, and no product file it touched has changed
since.

```
git merge-base --is-ancestor 7af4441e8f HEAD          -> EXIT=0
git log --oneline 7af4441e8f..HEAD -- include/ScriptEngine.h \
    src/core/ScriptBindings.cpp src/core/ScriptDawBindings.cpp src/core/ScriptDawEdit.cpp
                                                       -> no output (nothing changed since)
```

The finding's own words - "Lua wrappers use `QPointer`, but mutating methods copy the live
object into a queued `ScriptCommand` as a raw pointer" - are exactly what that commit removed.

## The code that shows it (product tree at 8e48d6bd35, unchanged by this report's commits)

- `include/ScriptEngine.h:194-200`: `ScriptCommand` no longer carries a bare target. It carries
  `QPointer<QObject> lifetime` next to `void* object0`, documented as the lifetime guard of
  `object0`: "The apply side skips a command whose object0 is set while this guard is null".
- `include/ScriptEngine.h:203-217`: `setCommandTarget(command, target[, lifetime])` is the only
  way a target is named; the one-argument form statically requires the target to be the QObject
  whose destruction guards it.
- Every Lua clip mutation now goes through it, so the queued command keeps the guard the wrapper
  holds instead of a raw copy:
  `src/core/ScriptBindings.cpp:788` (SetClipName), `:804` (SetClipLength), `:838` (AddNote),
  `:851` (RemoveNote), `:860` (ClearNotes), `:868` (AddCheckPoint, guarded by the clip).
- The model and track siblings: `src/core/ScriptBindings.cpp:208` (track rename), `:569`
  (`LuaBoolModel::setValue`), `:630` (SetTrackVolume), `:647` (SetModelValue on the panning
  model) - each is `setCommandTarget(command, m_model.data())` / `m_track.data()`, so a deleted
  model or track nulls the guard.
- The DAW family is the same shape: `src/core/ScriptDawEdit.cpp:81-90` (`dawCommand` sets the
  guard), `:136-146` (`enqueueModelWrite`: checkpoint and write both guarded by the model),
  call sites `:369` (CreateChannel, guarded by the Mixer), `:438` (LoadEffect, by the chain),
  `:457` (RemoveEffect, by the chain), `:475` (SetEffectEnabled, by the Effect itself).
- Apply side: `src/core/ScriptDawEdit.cpp:322-334` (`queuedTargetAlive`) and `:337-350`
  (`applyQueuedCommand`) drop a command whose `object0` is set and whose guard is null, and log
  `[error] a queued edit was dropped: the object it named was deleted before it was applied`.
  `src/core/ScriptEngine.cpp:516` runs `applyQueuedCommand` FIRST, before the `switch`, so no
  command type (AddNote, RemoveNote, ClearNotes, SetClipName, SetClipLength, SetTrackName,
  SetTrackVolume, SetModelValue, AddCheckPoint, DawEdit) can reach its `static_cast`/dereference
  with a deleted target.
- The finding's second trigger, "opens another project": `Song::loadProject` calls
  `clearProject()` at `src/core/Song.cpp:2167`, and `clearProject()` deletes the pattern-store
  tracks, the song's tracks and the mixer channels (`src/core/Song.cpp:1833-1837`), so the
  guards go null on exactly that path.
- The only enqueue site that still writes `object0` directly is
  `src/core/ScriptCommandBridge.cpp:294` (a `zene.command` RegistryCall). That `Request` lives on
  the calling script's stack and the script blocks in `flushCommandsForRead()`
  (`src/core/ScriptCommandBridge.cpp:306`, `src/core/ScriptEngine.cpp:734-754`) until the apply
  side has drained it, so the pointer cannot dangle; `queuedTargetAlive` exempts it by opcode.
  This is a different lifetime from the finding's (wrappers outliving a deletion), not a hole.

## The regression tests already in the tree (this commit)

- `tests/src/core/ScriptBindingsTest.cpp:635` `queuedEditsOnADeletedTargetAreDropped`: queues 11
  edits (AddNote, RemoveNote, ClearNotes, SetClipName, SetClipLength, AddCheckPoint on the clip;
  SetTrackVolume, panning, SetTrackName, volume model, mute model on the track), then
  `Song::clearProject()`, then `processCommands()`; asserts all 11 are dropped and reported and
  none is applied to freed memory.
- `tests/src/core/ScriptDawQueueFullTest.cpp:251` `queuedEditsOnADeletedChannelAreDropped`: the
  same for the mixer channel/effect family.

## Proof the tests catch the bug (run this session)

There is no product change of mine to reverse, so I reversed the fix's mechanism instead - the
apply-side guard - and measured the tests with and without it.

1. Disabled the guard in `src/core/ScriptDawEdit.cpp` (`queuedTargetAlive` returned `true`, the
   pre-fix behaviour: only a null check) and saved the change:
   `git diff -- src/core/ScriptDawEdit.cpp > .../logs/guard-disable.patch` -> EXIT=0 (patch below).
2. RED: `cmake --build build --target ScriptBindingsTest ScriptDawQueueFullTest -j4` -> EXIT=0
   (`build-red-1.log`); `cd build/tests && ctest -R "ScriptBindingsTest|ScriptDawQueueFullTest"
   --output-on-failure` -> **EXIT=8**: `323 - ScriptBindingsTest (SEGFAULT)` with stack frame
   `#11 ... in ScriptBindingsTest::queuedEditsOnADeletedTargetAreDropped()` and
   `437 - ScriptDawQueueFullTest (Subprocess aborted)` (`test-red-1.log`).
3. Restored: `git apply -R .../logs/guard-disable.patch` -> EXIT=0; then
   `git diff --exit-code -- src/core/ScriptDawEdit.cpp` -> EXIT=0 (file identical to HEAD).
4. GREEN: rebuilt (`build-green-1.log`, EXIT=0), same `ctest` -> **EXIT=0**, `2/2` passed
   (`test-green-1.log`).

The patch that produces the RED run (`logs/guard-disable.patch`, sha256
`2b51a5cef9f5cb854c36015eadc16f399ac19f6c33be8c0fc5c65112c53fc7cf`):

```
-	if (command.object0 == nullptr || !command.lifetime.isNull()) { return true; }
-	return command.type == ScriptCommand::Type::DawEdit
-		&& static_cast<ScriptDawBindings::Op>(command.i0) == ScriptDawBindings::Op::RegistryCall;
+	// TEMPORARY RED PROOF: the pre-new-p14-290 apply side only checked for null.
+	(void)command;
+	return true;
```

## Commands and exit codes (all from this session)

| # | command | EXIT |
|---|---------|------|
| 1 | `git merge-base --is-ancestor 7af4441e8f HEAD` | 0 |
| 2 | `cmake --build build --target ScriptBindingsTest ScriptDawQueueFullTest -j4` (`build-1.log`) | 0 |
| 3 | `cmake --build build --target ScriptDawEffectsTest ScriptCommandBridgeTest ScriptDawBindingTest ScriptDawRemovalUndoTest ScriptDawModelRegistrationTest ScriptDawPairReservationTest ScriptDawModelUndoStepTest -j4` (`build-2.log`) | 0 |
| 4 | `cd build/tests && ctest -R "ScriptBindingsTest\|ScriptDaw\|ScriptCommandBridge" --output-on-failure` (`test-2.log`) - 9/9 pass | 0 |
| 5 | build with the guard disabled (`build-red-1.log`) | 0 |
| 6 | `cd build/tests && ctest -R "ScriptBindingsTest\|ScriptDawQueueFullTest" --output-on-failure` (`test-red-1.log`) - SEGFAULT + aborted | 8 |
| 7 | `git apply -R .../logs/guard-disable.patch` | 0 |
| 8 | `git diff --exit-code -- src/core/ScriptDawEdit.cpp` | 0 |
| 9 | rebuild with the guard restored (`build-green-1.log`) | 0 |
| 10 | same `ctest` (`test-green-1.log`) - 2/2 pass | 0 |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1.log`) | 0 |

An earlier run `test-1.log` (EXIT=8) was my mistake, not a defect: I ran the whole `Script*`
family before the sibling test binaries existed, so seven tests reported `Not Run`. After
building them (row 3) the family passes 9/9 (row 4).

## Gates

```
feature-check kads-new-p15-197 (base 8e48d6bd3, 0 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
GATES_EXIT=0
```

## Self-check

- **Each new test FAILS with your product change reverted ... then PASSES restored.** There is no
  new test and no product change: the two regression tests already exist in
  `7af4441e8f`. I reversed the fix's mechanism (the apply-side guard) and measured:
  `ctest -R "ScriptBindingsTest|ScriptDawQueueFullTest"` -> EXIT=8 (SEGFAULT in
  `queuedEditsOnADeletedTargetAreDropped`; the DAW test aborted), restored -> EXIT=0 (`test-red-1.log`,
  `test-green-1.log`, and the restore commands' EXIT=0 above).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses).** Both tests are fully synchronous on the test thread: they call the binding
  methods directly (so `ScriptEngine::m_autoApply`, `include/ScriptEngine.h:504`, never runs - the
  queue is drained only by the explicit `processCommands()` call), delete the target with
  `Song::clearProject()` / `Mixer::deleteChannel()` on that same thread, and assert on command
  counts (`pendingCommandCount() == 11` / `== 4`, `processCommands()` return values, the count of
  drop messages). No `QTest::qWait`, no timer, no sleep, no worker thread, no random or clock
  value is involved; the "seam" is the direct deletion call between queueing and applying. The RED
  and GREEN runs above use that same path, so the only difference between them is the guard.
- **Every acceptance criterion is proven by a test you ran yourself.** The criterion is the
  finding's `when`: "a script queues a clip edit or model change, then removes the target or opens
  another project before the command is applied; the apply side may dereference the deleted
  object." `ScriptBindingsTest::queuedEditsOnADeletedTargetAreDropped` drives exactly that
  (queue, `Song::clearProject()`, apply) and passes; with the guard removed it segfaults in that
  frame. The DAW sibling covers the channel/effect variant. `Song::loadProject` ->
  `clearProject()` (`src/core/Song.cpp:2167`) is the "opens another project" route through the
  same deletion code.
- **Each edit is ONE undo step, and every new or changed command has an honest reversibility
  class.** No product change, so no undo behaviour and no command/reversibility class changed
  (`git log --oneline 7af4441e8f..HEAD -- include/ScriptEngine.h src/core/ScriptBindings.cpp
  src/core/ScriptDawBindings.cpp src/core/ScriptDawEdit.cpp` prints nothing - the four product files
  of the fix are unchanged since the fix).
- **Nothing you added runs on the audio thread and allocates, frees, locks, waits, does I/O or
  emits a signal.** Nothing was added. The guard is producer-side bookkeeping on the script worker
  and one `QPointer::isNull()` on the apply side (main thread); the audio path
  (`ScriptEngine::audioThreadTick`, `src/core/ScriptEngine.cpp:635-639`) only reads `pending()` and is
  untouched by this verdict.
- **Old projects still load and render exactly as before; new data round-trips through save and
  load.** No serialization, project format or save path was touched; the verdict adds no code.
- **Completeness: walk each acceptance criterion through the REAL user path and the agent path.**
  User path: a Lua script (Lua console / `zene.script`) queues clip and model edits, then the user
  opens another project or clears it before the edits are applied; apply side now drops and logs
  them. Agent path: the same queue is driven by `ScriptEngine::processCommands()` from the control
  surface. Edge case tried: the *whole* command family (clip, track, model, mixer channel, effect)
  - all nine `Script*` tests pass, including the two that delete targets mid-queue.
- **The GUI test drives the visible control ...** No GUI file changed, so there is no GUI entry
  point to drive and no screenshot is claimed.
- **Qt 5.15 / MSVC / macOS portability.** No code changed; `QPointer` is available in Qt 5 and 6,
  and the guard code compiles under the same toolchain that built this branch.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** Given above: `include/ScriptEngine.h:194-217`,
  `src/core/ScriptBindings.cpp:208,569,630,647,788,804,838,851,860,868`,
  `src/core/ScriptDawEdit.cpp:81-90,136-146,322-350`, `src/core/ScriptEngine.cpp:516`, plus the
  commit `7af4441e8f` that introduced them and the ancestry check.

## Other findings

- `test-1.log` is kept as the record of a mis-scoped family run (unbuilt siblings reported
  `Not Run`); it is not evidence about the product.
- No new defect found in the paths this finding covers. The `RegistryCall` exemption in
  `queuedTargetAlive` is correct today because the request is stack-based and the script waits
  for the apply (`ScriptCommandBridge.cpp:294-307`); if a future change ever makes
  `zene.command()` asynchronous, that exemption has to be revisited - noted here, not changed.
