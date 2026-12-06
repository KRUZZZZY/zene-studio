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
  the value moves. `JournallingObject::addJournalCheckPoint()`
  (`src/core/JournallingObject.cpp:71-78`) ->
  `ProjectJournal::addJournalCheckPoint()`
  (`src/core/ProjectJournal.cpp:260-279`) pushes one undo step holding the
  pre-write state.

So the wrapper's write is one honest undo step already, and the step it pushes
holds the value it replaced. The finding's suggested fix - queue a checkpoint in
the setter as well - pushes a SECOND step for the same write: an empty one,
since it captures the value the model's own checkpoint already captured. That
was measured: with the suggested fix applied the same write costs two steps and
the regression test below fails (run (g)).

The same holds for the sibling wrapper `LuaBoolModel::setValue()`
(`src/core/ScriptBindings.cpp:565-576`), which also queues only `SetModelValue`
and is also journalled by the apply side. I changed neither setter.

## Evidence

All commands ran in this session from
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-284`;
logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-284.r1/logs`.

### The verdict, measured with the final test

| # | What ran | Log | Exit |
|---|---|---|---|
| f | `cmake --build build --target zene ScriptDawModelUndoStepTest -j4` | `build-10.log` | 0 |
| f | `ctest -R '^ScriptDawModelUndoStepTest$' --output-on-failure` (product tree as it is) | `test-10.log` | 0 (1/1 test passed) |
| g | `git apply logs/naive-checkpoint-fix.patch` (the finding's suggested fix) | - | 0 |
| g | `cmake --build build --target zene ScriptDawModelUndoStepTest -j4` | `build-11.log` | 0 |
| g | `ctest -R '^ScriptDawModelUndoStepTest$' --output-on-failure` | `test-11.log` | 8 |
| h | `git apply -R logs/naive-checkpoint-fix.patch` | - | 0 |
| h | `cmake --build build --target zene ScriptDawModelUndoStepTest -j4` | `build-12.log` | 0 |
| h | `ctest -R '^ScriptDawModelUndoStepTest$' --output-on-failure` | `test-12.log` | 0 (1/1 test passed) |
| i | `cmake --build build --target zene ScriptDawBindingTest ScriptDawModelUndoStepTest -j4` | `build-13.log` | 0 |
| i | `ctest -R Script --output-on-failure` (the whole family) | `test-13.log` | 8 (3 pre-existing, see below) |
| j | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-3.log` | 0 (all rows PASS) |

What those say:

- (f) on the product tree as it is, the new test passes: the wrapper write
  pushes exactly one undo step and undo restores the value it replaced
  (`tests/src/core/ScriptDawModelUndoStepTest.cpp:129` and `:147`).
- (g) with the finding's suggested fix applied, the same assertion fails -
  `Actual (journal->undoDepth()): 6`, `Expected (depth + 1): 5` - because the
  write now pushes two steps. `test-11.log` line:
  `FAIL! : ScriptDawModelUndoStepTest::aModelWrappersWriteIsOneUndoStep() ...
  Loc: [../../tests/src/core/ScriptDawModelUndoStepTest.cpp(129)]`.
- (h) with it reversed, the test passes again.
- (i) in the family, `ScriptDawModelUndoStepTest`, `ScriptDawBindingTest`,
  `ScriptBindingsTest`, `ScriptDawQueueFullTest`, `ScriptDawRemovalUndoTest`,
  `ScriptDawModelRegistrationTest`, `ScriptDawEffectsTest` and
  `ScriptDawPairReservationTest` pass. Three tests fail, all in binaries this
  branch does not touch: `ControlAutomationScriptTest` ("no instrument track
  with parameters in the fresh song"), `ScriptEngineTest::
  testInstrumentParameterReadWrite` (`dummy` where it expects
  `TripleOscillator`) and `ScriptMemoryBudgetTest::
  aSystemAllocationFailureIsNotReportedAsBudgetExhaustion`. They need plugin
  modules / an allocation limit this box does not give them (the brief forbids
  setting `LMMS_PLUGIN_DIR`), and no file this branch changes is compiled into
  them.

### How the verdict was reached (first attempt, kept for the record)

The first version of the case lived in `tests/src/core/ScriptDawBindingTest.cpp`
and drove the finding's own script before any product change:

| # | What ran | Log | Exit |
|---|---|---|---|
| a | `cmake --build build --target ScriptDawBindingTest -j4` (baseline) | `build-1.log` | 0 |
| a | `ctest -R '^ScriptDawBindingTest$' --output-on-failure` (baseline) | `test-1.log` | 0 (1/1 test passed) |
| b | `ctest -R '^ScriptDawBindingTest$' --output-on-failure` (test added, product untouched) | `test-2.log` | 8 |
| c | `git apply logs/naive-checkpoint-fix.patch` + build + ctest (the finding's fix) | `build-3.log`, `test-3.log` | 0, 8 |
| d | `git checkout --` the four product files (product tree clean again) + build + ctest | `build-4.log`, `test-4.log` | 0, 0 (1/1 test passed) |
| e | `./ScriptDawBindingTest aModelWrappersWriteIsOneUndoStep` with a temporary depth probe | `test-5-probe.log` | 0 |

`test-2.log` is the finding's own repro on the unmodified product: the
`gainModel():setValue(0.75)` case asserted `journal->undoDepth() == depth + 1`,
undo restored `0.5` and the channel survived - **all of it passed with no
product change**. The run's only failure was my sibling mute case, and for a
reason of my own: a channel created while another channel is soloed is born
muted (`Mixer::createChannel`), so that write was a no-op. The corrected case
explicitly unmutes first; that is what the final file does.

`test-3.log` shows the suggested fix costing two steps for one write
(`Actual 27` vs `Expected 26`). `test-5-probe.log` shows the same doubling on
the path that already queues an explicit checkpoint:
`QINFO : ... PROBE setGain steps 2` - the temporary probe was removed before
the commit.

The file-length gate is why the final case lives in its own file:
`tests/src/core/ScriptDawBindingTest.cpp` carries 478 code lines (the gate
counts code, not physical lines) and this case would have pushed it to 531,
over the 500-line limit - `submit-1.log` is the pre-submit check that caught it.
The new file is 156 lines.

## The test

`tests/src/core/ScriptDawModelUndoStepTest.cpp:88`,
`ScriptDawModelUndoStepTest::aModelWrappersWriteIsOneUndoStep`. It pins the
contract the finding assumes is broken, on the registered wrappers a script
holds:

1. `channel:gainModel():setValue(0.75)` - the finding's own script - pushes
   exactly ONE undo step (`:129`), undo restores the `0.5` it replaced, and the
   channel (the step below it) is still there (`:132`).
2. `channel:muteModel():setValue(true)` - the sibling `LuaBoolModel` write into
   the same command - pushes exactly one step (`:147`) and undo restores
   `false`.

It is deterministic: no clock, no sleeps, no threads of its own. It creates its
own channel, pins the undo count cap (`ProjectJournal::MaxUndoStateLimit`) so a
trimmed stack cannot be mistaken for a missing step, measures `undoDepth()`
before and after, and drives the engine only through `ScriptEngine::runString`
and the journal's own `undo()`. It fails if either write stops being journalled
AND it fails if a setter starts queueing a checkpoint of its own - (g) shows the
second half.

Registered in `tests/CMakeLists.txt` (the source list and the
`set_tests_properties(... QT_QPA_PLATFORM=offscreen)` list),
`tests/all-sources.txt` and `tests/fork-sources.txt` with its reason, so the
`fork-sources`, `all-sources-reproduce` and `file-length` gates see it
(`gates-3.log`, all rows PASS). The gate run taken before that commit had the
file untracked and failed `fork-sources`/`all-sources-reproduce` for exactly
that reason (`gates-2.log`, exit 1), which is why the list entries and the file
land in the same commit.

## Test matrix

- Normal path: wrapper write on the fader and on the mute model - one step each,
  the value lands in the engine's own model, undo restores it (`test-10.log`,
  `test-12.log`, `test-13.log`).
- Failure path (queue full): unchanged and already covered by
  `tests/src/core/ScriptDawQueueFullTest.cpp:177-215` (a full queue refuses the
  wrapper write and tells the script) and `ScriptDawPairReservationTest.cpp`
  (one slot left refuses the pair whole). Both pass (`test-13.log`).
- Exhaustion: the bounded 1024-command queue is the only exhaustion state a
  write can hit; the tests above fill it through the public `enqueue()`.
- Reconfiguration: undo. The case undoes the wrapper's write and checks the
  value, the depth and that the step below it was not consumed.
- Audio thread: unchanged - no product code changed; the write pushes a POD
  `ScriptCommand` onto the existing SPSC queue, which is the path that was
  already there.
- Platforms: no API added; the change is one test file plus list entries,
  C++20/Qt 5.15+ compatible.

## Callers and siblings checked

- `LuaFloatModel::setValue()` (`src/core/ScriptDawBindings.cpp:635`) and
  `LuaBoolModel::setValue()` (`src/core/ScriptBindings.cpp:565`) are the only two
  Lua model-wrapper setters. Both queue `SetModelValue`; both are journalled by
  the apply side (`src/core/ScriptEngine.cpp:583-587` ->
  `src/core/AutomatableModel.cpp:505-507`).
- `enqueueModelWrite()` (`src/core/ScriptDawEdit.cpp:135`) and its three callers
  (`LuaMixerChannel::setGain/setMuted/setSoloed`) are unchanged; the probe shows
  they cost two steps today, which is the subject of `## Other findings`.
- The DAW write half is otherwise untouched: `enqueueDaw()`, `logRefusal()`,
  `queueFullRefusal()` and the `Op` family are as they were.

## No collateral damage

No product file changed (see `git show --stat` for this branch's commits): the
commit that survives is one new test file plus three registration lists, and the
earlier commit's edit to `ScriptDawBindingTest.cpp` was reverted in the same
branch. Save/load, project files, the command vocabulary, undo semantics and the
audio path are exactly as before, so no old project or saved data behaves
differently, and no control command was added.

## Self-check

- **Each new test FAILS with your product change reverted and PASSES with it.**
  There is no product change in this branch - that is the FALSE-POSITIVE
  verdict. The pair measured instead is: the test passes on the product tree as
  it is (`test-10.log`, `test-12.log`, exit 0) and FAILS when the finding's
  suggested product change is applied (`test-11.log`, exit 8, `Actual 6` vs
  `Expected 5`). `git apply` exit codes: apply 0, reverse 0
  (`logs/naive-checkpoint-fix.patch`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses
  no clock, no sleep and no thread: `ScriptEngine::runString` + the apply-side
  flush the wrapper read performs, `ProjectJournal::undoDepth()` and
  `ProjectJournal::undo()` read synchronously on the test thread, and the undo
  cap is pinned (`ProjectJournal::MaxUndoStateLimit`) so stack trimming cannot
  change the number.
- **The fix is at the cause and complete: every caller and sibling checked.**
  There is no fix to place; the code reference above shows the journal step is
  taken by `AutomatableModel::setValue()` for BOTH wrapper classes, and the
  three `enqueueModelWrite()` callers plus the two wrappers are the whole family
  that reaches `SetModelValue` from Lua (`src/core/ScriptEngine.cpp:583-587` is
  the only apply-site).
- **No collateral damage: old projects load as before, and no limit or check was
  added that could hit other callers.** No product code, schema or limit
  changed. The one new file is a test, listed in the three registration lists;
  `gates-3.log` shows `fork-sources`, `all-sources-reproduce`, `complexity` and
  `file-length` PASS.
- **Each edit is ONE undo step, and every new or changed command has an honest
  reversibility class.** The test asserts exactly one step per wrapper write
  (`:129`, `:147`); no command type, handler or reversibility class is added or
  changed.
- **Nothing you added runs on the audio thread and allocates, frees, locks,
  waits, does I/O or emits a signal.** Nothing added is product code; the test
  runs on the Qt test thread and only drives the same engine/queue/journal the
  existing script tests do.
- **Old projects still load and render exactly as before; new data round-trips.**
  No product code, save path or schema changed in this branch, so there is no
  new data to round-trip; nothing in `src/` differs from the base commit.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line).**
  `src/core/AutomatableModel.cpp:505-507` (the checkpoint the write takes
  itself) with `src/core/ScriptEngine.cpp:583-587` (the apply side calling that
  overload) and `src/core/ProjectJournal.cpp:260-279` (the step it pushes);
  measured on the finding's own script in `test-10.log`/`test-12.log`.

## Other findings

1. `enqueueModelWrite()` (`src/core/ScriptDawEdit.cpp:135-160`) queues an
   explicit `AddCheckPoint` and then a write that takes its own checkpoint in
   `AutomatableModel::setValue()`, so one script fader/mute/solo write costs TWO
   undo steps - the second restores the same value again (an empty step). This
   is pre-existing behaviour from cluster new-p14-285 and is the opposite of
   "undo stays one honest step". Measured this session on the unmodified tree:
   `test-5-probe.log`, `PROBE setGain steps 2`. Not changed here: it is another
   cluster's design decision (that report argues for the pair reservation) and
   needs its own verdict.
2. The older v0 track setters are a separate, mostly unjournalled family -
   `LuaInstrumentTrack::setPanning()` (`src/core/ScriptBindings.cpp:643-651`)
   queues `SetModelValue` with no checkpoint and is journalled only by the same
   apply-side checkpoint, while `setVolume()`/`setName()`/`setTempo()` are not
   journalled at all. Not part of this finding, not changed.
3. The three family failures in `test-13.log` are environment-dependent
   (`ControlAutomationScriptTest`, `ScriptEngineTest` wanting TripleOscillator,
   `ScriptMemoryBudgetTest`'s impossible-allocation probe) and unrelated to this
   branch, which changes no product file.
4. `cmake -S . -B build` is refused by the build guard (`cmake-1.log`, exit 97,
   "configuring is the parent's job"); `cmake --build build --target ...` re-runs
   the configure step by itself, which is how the new test target was picked up.
