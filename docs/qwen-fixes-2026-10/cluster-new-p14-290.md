FIXED

# cluster new-p14-290: queued script commands can dereference deleted objects

new-p14-290: FIXED

## Verdict: REAL

- `include/ScriptEngine.h:185` (before the fix): `ScriptCommand` carried its target as a raw
  `void* object0` and nothing else.
- `src/core/ScriptBindings.cpp:788-868` (`LuaPatternClip::*`), `:208`, `:569`, `:630`, `:647`, and
  `src/core/ScriptDawBindings.cpp:641`: every Lua wrapper holds its target in a `QPointer`, but
  it copied the raw pointer into the command, so the guard was lost once the edit was queued.
- `src/core/ScriptDawEdit.cpp:84,141,144` (`dawCommand`, `enqueueModelWrite`): the same applied to
  the DAW edits (mixer channel rename, fader/mute/solo, effect load/remove/enable).
- `src/core/ScriptEngine.cpp:481-603` (`applyAddNote`, `applyRemoveNote`, the `applyCommand` switch)
  and `src/core/ScriptDawEdit.cpp:292-316` (`applyDawEdit`): each one `static_cast`s `object0` and
  dereferences it. The only check is for null.
- A command waits in the queue until `processCommands()` runs (auto-apply off, `ScriptEngine.cpp:433`)
  or until a later flush. If the project is cleared, or a track, clip or channel is removed, before
  that point, the apply side dereferences freed memory.

The RED runs below show the crash: SIGSEGV in `MidiClip::addNote` reached through
`processCommands → drain → applyAddNote`, and SIGABRT (heap corruption) inside
`ScriptDawBindings::applyQueuedCommand`.

## Fix (at the cause: the command loses the target's lifetime)

- `include/ScriptEngine.h`: `ScriptCommand` gains `QPointer<QObject> lifetime`, the lifetime guard
  of `object0`, and the setter `setCommandTarget(command, target[, lifetime])`. The one-argument form
  works only for a QObject target. This is a compile-time check that a non-QObject target names
  its guard explicitly.
- Every enqueue site that set `object0` now calls `setCommandTarget`. Each guard is the target itself,
  or the QObject that is destroyed together with it:
  - `JournallingObject*` checkpoints are guarded by their clip or model.
  - A `MixerChannel` is not a QObject, so it is guarded by its member `m_fxChain`.
- `src/core/ScriptDawEdit.cpp`, `ScriptDawBindings::applyQueuedCommand`: `ScriptEngine::applyCommand`
  already runs this function first for every queued command. It now drops a command whose `object0`
  is set but whose guard is null, and logs
  `[error] a queued edit was dropped: the object it named was deleted before it was applied`.
  A command with no target is unaffected. A `RegistryCall` is exempt: its `object0` is the `Request`
  on the queuing script's own stack, and that script blocks in `flushCommandsForRead()` until the
  command is applied (`ScriptCommandBridge.cpp:290-307`).
- `ScriptEngine.cpp` is unchanged. The grandfathered `applyCommand` CCN does not move.

Why the guard and not "drain on clearProject": the target can also die in other ways (a removed
track, clip or channel), and a pointer-keyed dead list would be wrong under address reuse. A
`QPointer` detects destruction whatever happens to the address later.

Threading, reasoned (local TSan does not run on this box):
- The guard is copied on the producer (the script worker).
- It is checked on the apply side (the main thread), which is the only thread that deletes these
  objects.
- While a script runs, the main thread sits in the apply pump (`ScriptEngine.cpp:422-429`). It
  deletes nothing except inside an apply that the worker is waiting on, so building the guard from
  a resolved pointer cannot race a deletion.
- Copying a QPointer and releasing an old copy in a ring slot only touch an atomic weak count.
- The ring buffer default-constructs and copy-assigns `T` (`ringbuffer.h:140,199`), and its
  zero-fill in `touch()` produces the null QPointer state.
- No audio-thread code changed: `audioThreadTick()` still reads only `pending()`.
- No control commands were added. Undo is unchanged: a dropped write also drops its paired
  checkpoint, so no empty undo step is left behind.

## Regression tests

- `tests/src/core/ScriptBindingsTest.cpp`, `queuedEditsOnADeletedTargetAreDropped`:
  1. A first live edit applies (control).
  2. The test queues 11 edits: on the clip, AddNote, RemoveNote, ClearNotes, SetClipName,
     SetClipLength and AddCheckPoint; on the track, SetTrackVolume, panning, SetTrackName,
     volume model and mute model.
  3. It calls `Song::clearProject()`, then `processCommands()`.
  4. It checks that 11 commands were drained and 11 were reported dropped.
- `tests/src/core/ScriptDawQueueFullTest.cpp`, `queuedEditsOnADeletedChannelAreDropped`:
  1. The test queues an effect switch, a channel rename and a fader write (checkpoint plus value)
     on a fresh channel that holds an effect.
  2. It deletes the channel with `Mixer::deleteChannel`, then calls `processCommands()`.
  3. It checks that 4 commands were drained and 4 were reported dropped.

An earlier version of this test was in `ScriptDawBindingTest.cpp`. It moved to
`ScriptDawQueueFullTest.cpp` because it pushed that file over the 500-line file-length gate
(`file-length NEW: ... ScriptDawBindingTest.cpp (507)`). The final diff leaves
`ScriptDawBindingTest.cpp` unchanged.

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-290.r1/logs/`.

### RED (product fix reversed), step 4b

```
git diff -- include/ScriptEngine.h include/ScriptDawBindings.h src/core/ScriptBindings.cpp src/core/ScriptDawBindings.cpp src/core/ScriptDawEdit.cpp > .../logs/fix.patch   # identical to the saved patch (cmp: same)
git apply -R .../logs/fix.patch                                                  EXIT=0
cmake --build build -j4 --target zene ScriptBindingsTest ScriptDawQueueFullTest > 20-build-red.log   EXIT=0
cd build/tests && ctest -R 'ScriptBindingsTest|ScriptDawQueueFullTest' --output-on-failure > 21-test-red.log   EXIT=8
  304 - ScriptBindingsTest (SEGFAULT)      in queuedEditsOnADeletedTargetAreDropped
  412 - ScriptDawQueueFullTest (Subprocess aborted, SIGABRT)  in queuedEditsOnADeletedChannelAreDropped,
        stack: processCommands -> drain -> applyCommand -> ScriptDawBindings::applyQueuedCommand
  0% tests passed, 2 tests failed out of 2
```

The red failure is a crash, because the unfixed code performs the use-after-free. The test can
only pass if the code reports every dropped edit, which the unfixed code never does. So without
the fix the test always fails, either at the count assertion or by crashing first.

### GREEN (fix re-applied)

```
git apply .../logs/fix.patch                                                     EXIT=0
cmake --build build -j4 --target zene ScriptBindingsTest ScriptDawQueueFullTest ScriptDawBindingTest > 22-build-green.log   EXIT=0
cd build/tests && ctest -R 'ScriptBindingsTest|ScriptDawQueueFullTest|ScriptDawBindingTest' --output-on-failure > 23-test-green.log   EXIT=0
  100% tests passed out of 3
./ScriptDawQueueFullTest queuedEditsOnADeletedChannelAreDropped > 24-direct-channel.log    EXIT=0  (PASS, Totals: 3 passed, 0 failed)
./ScriptBindingsTest queuedEditsOnADeletedTargetAreDropped > 24b-direct-target.log         EXIT=0  (PASS, Totals: 3 passed, 0 failed)
```

The first RED/GREEN pair, before the DAW test moved, is in `02-build-red.log`/`03-test-red.log`
(EXIT 0 / EXIT 8: SEGFAULT and SIGABRT in the two new tests) and `07-direct-target.log` /
`08-direct-channel.log` (EXIT 0).

### Script test family (every test target that includes ScriptEngine.h)

```
cmake --build build -j4 --target zene ScriptBindingsTest ScriptDawBindingTest ControlAutomationScriptTest ScriptCommandBridgeTest ScriptDawEffectsTest ScriptDawModelRegistrationTest ScriptDawPairReservationTest ScriptDawQueueFullTest ScriptDawRemovalUndoTest ScriptEngineTest ScriptImportTest ScriptMemoryBudgetTest ScriptStabilisationTest LivecodePanelTest ScriptBudgetActionTest > 11-build-green2.log   EXIT=0
ctest -R '<those 15>' --output-on-failure > 13-test-family2.log   EXIT=8   (80% tests passed, 3 tests failed out of 15)
```

The three failures were there before this change. They come from the environment (no instrument
plugins found, and an "impossible" allocation that this system satisfies), and the same six
`FAIL!` lines appear with the fix reversed:

```
(fix reversed) cmake --build build -j4 --target zene ControlAutomationScriptTest ScriptEngineTest ScriptMemoryBudgetTest   EXIT=0 (built by the DeepSeek worker; binaries timestamped 00:47-00:48, after the 00:41 reversal)
ctest -R 'ControlAutomationScriptTest|ScriptEngineTest|ScriptMemoryBudgetTest' --output-on-failure > 10-test-baseline3.log   EXIT=8  (0% tests passed, 3 tests failed out of 3)
  ControlAutomationScriptTest: ControlAutomationScriptTestParts1.h(180), (229), (285), (342)
  ScriptEngineTest::testInstrumentParameterReadWrite  ScriptEngineTest.cpp(645) ("tripleoscillator" not found)
  ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion  ScriptMemoryBudgetTest.cpp(265)
```

A full `cmake --build build` is refused by the build guard (`bunny-guard: build a named target ...
(full builds are the parent's job)`, `04-build-green.log`, EXIT=97). For that reason every target
that includes the changed headers was built by name, as listed above.

### Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > 25-gates.log   EXIT=0
  PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity (no new item), file-length (no new item); RESULT: PASS
```

No new product file and no inherited (upstream) file was changed, so no registration-list edit was
needed. The fork-sources gate passes.

## Self-check

- Evidence for REAL: the file:line citations above and the RED crash stacks in `03-test-red.log`
  and `21-test-red.log`.
- The test fails without the fix (21-test-red.log, EXIT=8) and passes with it (23-test-green.log,
  EXIT=0). It is deterministic: no timing, sleeps or threads. Edits are queued from the test thread
  and drained by `processCommands()`.
- Siblings: every `object0` producer was found with an fff search for `object0` and covered:
  - ScriptBindings.cpp: 10 sites.
  - ScriptDawBindings.cpp: 1 site.
  - ScriptDawEdit.cpp: `dawCommand`, `namedDawCommand` and `enqueueModelWrite`.
  - ScriptCommandBridge.cpp `RegistryCall`: synchronous, exempt with a reason.
  - Tests: `ScriptBindingsTest.cpp:68` (RegistryCall) and `ScriptDawPairReservationTest.cpp:66`
    (nullptr), both still valid.
  - Both apply paths are covered: the main `applyCommand` switch and the DAW dispatcher. Both go
    through `applyQueuedCommand`.
- No collateral damage:
  - A command whose target is alive applies exactly as before. The control step in the first test
    passes, and all ScriptBindings, ScriptDawBinding and ScriptDawQueueFull tests pass.
  - Commands without a target (tempo, play/stop, add track, MIDI out) skip the check.
  - Nothing is saved or loaded differently.
- Realtime: no audio-thread code changed. The new check runs on the apply side (main thread).
- Undo: a dropped fader write drops both its checkpoint and its write. No control commands were added.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable; the verdict is FIXED (the bug is real, see RED).
- Not verified: TSan (not available on this box; threading is reasoned above). Hosted
  Qt 5 / MSVC builds were not run here. `QPointer<QObject>` and `isNull()` exist in Qt 5 as well.

Delegation:
- Haiku (5 starts): the baseline gate run (01), the first RED build and test (02/03), a full GREEN
  build that the build guard refused (04, EXIT=97), the first GREEN named-target build and family
  test run (04b–08), and the second GREEN build, family run and gates (11–16).
- DeepSeek: built the three failing family tests with the fix reversed, as a pre-existing-failure
  baseline. Its own logs went to a sandbox /tmp I cannot read, so I re-ran that ctest myself on the
  binaries it built (10-test-baseline3.log).
- Sonnet: unavailable this session.
- I did the design, the product edits, the tests, the final RED/GREEN (20–24b), the gates (25),
  the report and the commit myself. The Haiku start budget (5) was spent by then, and DeepSeek
  cannot write to the log folder.

## Other findings

- `ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` fails on this
  box: an "impossible" allocation succeeds. `ScriptEngineTest::testInstrumentParameterReadWrite`
  and four `ControlAutomationScriptTest` cases need instrument plugins that the test environment
  does not find. All of these fail without this change as well. They were not touched.
