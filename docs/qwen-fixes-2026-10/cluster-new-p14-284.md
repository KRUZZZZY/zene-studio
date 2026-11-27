FALSE-POSITIVE

# Cluster new-p14-284: a Lua model write already takes its own undo checkpoint

Luna's patrol ("BUG 9") says `LuaFloatModel::setValue()` queues `SetModelValue`
without the `AddCheckPoint` that `enqueueModelWrite()` queues, so
`zene.mixer():channel(0):gainModel():setValue(0.75)` changes the value with "no
checkpoint for that write" and Ctrl+Z "may undo an earlier action instead". The
first half describes the code correctly; the conclusion does not hold: the write
is journalled where it is APPLIED, not where it is queued.

## Verdict

FALSE-POSITIVE.

- `src/core/ScriptDawBindings.cpp:635-643` (the finding's `:588`, moved) -
  `LuaFloatModel::setValue()` queues exactly one command,
  `ScriptCommand::Type::SetModelValue` - as reported.
- `src/core/ScriptEngine.cpp:583-587` - the apply side runs that command as
  `model->setValue(command.f0)`.
- `src/core/AutomatableModel.cpp:495-507` - that overload is
  `setValue(const float value, const bool isAutomated = false, const bool journal = true)`
  and, for a non-automated write that actually changes the value, takes the
  checkpoint ITSELF at `:507` (`if (journal) { addJournalCheckPoint(); }`) before
  the value moves. `JournallingObject::addJournalCheckPoint()` ->
  `ProjectJournal::addJournalCheckPoint()` (`src/core/JournallingObject.cpp:71-78`,
  `src/core/ProjectJournal.cpp:260-279`) pushes one undo step holding the
  pre-write state.

So the wrapper's write is one honest undo step already, and the step it pushes
holds the value it replaced. The finding's suggested fix - queue a checkpoint in
the setter as well - pushes a SECOND step for the same write: an empty one,
since it captures the value the model's own checkpoint already captured. That
was measured: with the suggested fix applied the same write costs two steps, and
the regression test below fails (run (c)).

The same holds for the sibling wrapper `LuaBoolModel::setValue()`
(`src/core/ScriptBindings.cpp:565-576`), which also queues only `SetModelValue`
and is also journalled by the apply side. I did not change either setter.

## Evidence

All commands ran in this session from
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-284`;
logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-284.r1/logs`.

| # | What ran | Log | Exit |
|---|---|---|---|
| a | `cmake --build build --target ScriptDawBindingTest -j4` (baseline, before any edit) | `build-1.log` | 0 |
| a | `ctest -R '^ScriptDawBindingTest$' --output-on-failure` (baseline) | `test-1.log` | 0 (17 passed) |
| b | `cmake --build build --target ScriptDawBindingTest -j4` (test added, product untouched) | `build-2.log` | 0 |
| b | `ctest -R '^ScriptDawBindingTest$' --output-on-failure` | `test-2.log` | 8 |
| c | `git apply logs/naive-checkpoint-fix.patch` (the finding's fix) | - | 0 |
| c | `cmake --build build --target zene ScriptDawBindingTest -j4` | `build-3.log` | 0 |
| c | `ctest -R '^ScriptDawBindingTest$' --output-on-failure` | `test-3.log` | 8 |
| d | `git checkout --` the four product files, corrected test | - | 0 |
| d | `cmake --build build --target zene ScriptDawBindingTest -j4` | `build-4.log` | 0 |
| d | `ctest -R '^ScriptDawBindingTest$' --output-on-failure` | `test-4.log` | 0 (18 passed) |
| e | `./ScriptDawBindingTest aModelWrappersWriteIsOneUndoStep` (probe build) | `test-5-probe.log` | 0 |
| f | `cmake --build build --target zene ScriptDawBindingTest -j4` (final test, probe removed) | `build-6.log` | 0 |
| f | `ctest -R '^ScriptDawBindingTest$' --output-on-failure` | `test-6.log` | 0 (18 passed) |
| g | `git apply logs/naive-checkpoint-fix.patch` + build + ctest | `build-7.log`, `test-7.log` | 0, 8 |
| h | `git apply -R logs/naive-checkpoint-fix.patch` + build + ctest | `build-8.log`, `test-8.log` | 0, 0 (18 passed) |
| i | `cmake --build build --target <15 Script* tests> -j4` | `build-9.log` | 0 |
| i | `ctest -R Script --output-on-failure` | `test-9.log` | 8 (3 pre-existing, see below) |
| j | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 (RESULT: PASS) |

What the runs say:

- (b) `test-2.log`: the first version of the test drove exactly the finding's
  script and asserted `journal->undoDepth() == depth + 1` after
  `channel:gainModel():setValue(0.75)`. **That assertion passed on the
  unmodified product** (the run's only failure was the sibling mute case, at
  `ScriptDawBindingTest.cpp:488`, and for a reason of my own: the channel is
  born muted because an earlier slot leaves a solo behind, so that write was a
  no-op). The fader's undo assertions - depth + 1, undo restores `0.5`,
  the channel survives - all passed with no product change.
- (c) `test-3.log`: with the finding's fix applied the same assertion fails,
  `Actual (journal->undoDepth()): 27`, `Expected (depth + 1): 26` - two steps
  for one write.
- (e) `test-5-probe.log` (temporary probe, removed before commit):
  `PROBE setGain steps 2` - the existing `enqueueModelWrite()` path
  (`src/core/ScriptDawEdit.cpp:135-160`, an explicit `AddCheckPoint` plus the
  write) genuinely costs two undo steps, which is the opposite of what the
  finding asks the wrapper path to copy.
- (g)/(h) the controlled pair on the final test: rejected with the suggested fix
  applied (`test-7.log`, `Actual 29`, `Expected 28`, exit 8), accepted on the
  product tree as it is (`test-8.log`, exit 0).
- (i) `test-9.log`: in the whole `Script` family `ScriptDawBindingTest`,
  `ScriptBindingsTest`, `ScriptDawQueueFullTest`, `ScriptDawRemovalUndoTest`,
  `ScriptDawModelRegistrationTest` and `ScriptDawEffectsTest` pass. Three tests
  fail, all in binaries whose sources this branch does not touch:
  `ControlAutomationScriptTest` ("no instrument track with parameters in the
  fresh song"), `ScriptEngineTest::testInstrumentParameterReadWrite`
  (`dummy` where it expects `TripleOscillator`) and
  `ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion`.
  They need plugin modules / an allocation limit this box does not give them
  (the brief forbids setting `LMMS_PLUGIN_DIR`), and the only file this branch
  changes is `tests/src/core/ScriptDawBindingTest.cpp`, which none of the three
  links.

## The test

`tests/src/core/ScriptDawBindingTest.cpp:438`,
`ScriptDawBindingTest::aModelWrappersWriteIsOneUndoStep`. It pins the contract
the finding assumes is broken, on the registered wrappers a script holds:

1. `channel:gainModel():setValue(0.75)` - the finding's own script - pushes
   exactly ONE undo step (`:480`), undo restores the `0.5` it replaced, and the
   channel (the step below it) is still there.
2. `channel:muteModel():setValue(true)` - the sibling `LuaBoolModel` write into
   the same command - pushes exactly one step (`:498`) and undo restores
   `false`.

It is deterministic: no clock, no sleeps. It creates its own channel, unpins the
undo count cap (`ProjectJournal::MaxUndoStateLimit`) so a trimmed stack cannot
be mistaken for a missing step, measures `undoDepth()` before and after, and
drives the engine only through the Lua wrapper and the journal's own `undo()`.
It fails if either write stops being journalled AND it fails if a setter starts
queueing a checkpoint of its own (that is what (c) and (g) show).

## Test matrix

- Normal path: wrapper write on the fader and on the mute model - one step each,
  the value lands in the engine's own model, undo restores it (test 1 and 2
  above; `test-6.log`, `test-8.log`).
- Failure path (queue full): unchanged and already covered by
  `tests/src/core/ScriptDawQueueFullTest.cpp:177-215` (a full queue refuses the
  wrapper write and tells the script) and
  `ScriptDawPairReservationTest.cpp` (one slot left refuses the pair whole).
  Both pass (`test-9.log`).
- Exhaustion: the bounded 1024-command queue is the only exhaustion state a
  write can hit; the tests above fill it through the public `enqueue()`.
- Reconfiguration: undo/redo. The test undoes the wrapper's write and checks the
  value, the depth and that the step below it was not consumed.
- Audio thread: unchanged - no product code changed; `setValue()` only pushes a
  POD `ScriptCommand` onto the existing SPSC queue, which is the path that was
  already there.
- Platforms: no API added; the change is a test-only assertion, C++20/Qt 5.15+
  compatible.

## Callers and siblings checked

- `LuaFloatModel::setValue()` (`src/core/ScriptDawBindings.cpp:635`) and
  `LuaBoolModel::setValue()` (`src/core/ScriptBindings.cpp:566`) are the only two
  Lua model-wrapper setters. Both queue `SetModelValue`; both are journalled by
  the apply side (`src/core/ScriptEngine.cpp:583-587` ->
  `src/core/AutomatableModel.cpp:505-507`).
- `enqueueModelWrite()` (`src/core/ScriptDawEdit.cpp:135`) and its three callers
  (`LuaMixerChannel::setGain/setMuted/setSoloed`) are unchanged; the probe shows
  they cost two steps today, which is the subject of `## Other findings`.
- The DAW write half is otherwise untouched: `enqueueDaw()`, `logRefusal()`,
  `queueFullRefusal()` and the `Op` family are as they were.

## No collateral damage

No product file changed: `git show --stat HEAD` lists only
`tests/src/core/ScriptDawBindingTest.cpp` and this report. Save/load, project
files, the command vocabulary, undo semantics and the audio path are exactly as
before, so no old project or saved data behaves differently, and no control
command was added.

## Self-check

- **Each new test FAILS with your product change reverted ... and PASSES
  restored.** There is no product change to revert: this is the FALSE-POSITIVE
  verdict. The test fails when the finding's suggested product change is applied
  (`test-7.log`, exit 8, `Actual 29` vs `Expected 28`) and passes on the product
  tree as it is (`test-6.log`, `test-8.log`, exit 0). `git apply` exit codes:
  apply 0, reverse 0 (`logs/naive-checkpoint-fix.patch`).
- **Every acceptance criterion is proven by a test you ran yourself.** The
  finding's criterion is "undo has a checkpoint for that write and does not undo
  an earlier action". `ScriptDawBindingTest::aModelWrappersWriteIsOneUndoStep`
  (`tests/src/core/ScriptDawBindingTest.cpp:438`) asserts depth + 1 and the
  restored `0.5` / `false` with the channel intact - `test-6.log` exit 0,
  `test-8.log` exit 0, `test-9.log` (family run) exit 0 for this binary.
- **Each edit is ONE undo step, and every new or changed command has an honest
  reversibility class.** The test asserts exactly one step per wrapper write
  (`:480`, `:498`); no command type, handler or reversibility class is added or
  changed.
- **Nothing you added runs on the audio thread.** Nothing added is product code;
  the test runs on the Qt test thread and drives the same queue/project journal
  the existing cases do. The pass-through under test allocates nothing new on
  the render thread (nothing changed there).
- **Old projects still load and render exactly as before; new data round-trips.**
  No product code, no schema, no save path changed in this commit, so there is
  nothing new to round-trip; the load/save suites in `test-9.log` are untouched
  by this branch.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)
  that shows it.** `src/core/AutomatableModel.cpp:505-507` (the checkpoint the
  write takes itself) with `src/core/ScriptEngine.cpp:583-587` (the apply side
  calling that overload), and `src/core/ProjectJournal.cpp:260-279` (the step it
  pushes). Measured on the finding's own script: `test-2.log` and `test-8.log`.

## Other findings

1. `enqueueModelWrite()` (`src/core/ScriptDawEdit.cpp:135-160`) queues an
   explicit `AddCheckPoint` and then a write that takes its own checkpoint in
   `AutomatableModel::setValue()`, so one script fader/mute/solo write costs TWO
   undo steps - the second restores the same value again (an empty step). This
   is pre-existing behaviour from cluster new-p14-285 and is the opposite of
   "undo stays one honest step". Measured this session on the unmodified tree:
   `test-5-probe.log` line `PROBE setGain steps 2`. Not changed here: it is a
   different cluster's design decision (that report argues for the pair
   reservation) and needs its own verdict.
2. The older v0 track setters are a separate, wholly unjournalled family -
   `LuaInstrumentTrack::setPanning()` (`src/core/ScriptBindings.cpp:643-651`,
   `SetModelValue` with no checkpoint of its own) is journalled only by the same
   apply-side checkpoint, while `setVolume()`/`setName()`/`setTempo()` are not
   journalled at all. Not part of this finding, not changed.
3. The three family failures in `test-9.log` are environment-dependent
   (`ControlAutomationScriptTest`, `ScriptEngineTest` wanting TripleOscillator,
   `ScriptMemoryBudgetTest`'s impossible-allocation probe) and unrelated to this
   branch, which changes no product file.
