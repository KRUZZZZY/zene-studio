ALREADY-FIXED

# Cluster new-p14-286 - effect parameter wrappers can outlive their effect

## Verdict

ALREADY-FIXED on this branch, with a branch-local regression test added (test file only; no product
file is changed by this branch).

The finding was REAL in the tree the patrol read, and I can name that tree: the pre-fix files carry
the finding's own line numbers.

- `git show c2653f1721^:include/ScriptBindings.h` line 141: `AutomatableModel* m_model{nullptr};`
  - a raw model pointer, exactly as reported.
- `git show c2653f1721^:src/core/ScriptDawEffects.cpp` lines 175-183: `LuaFloatModel&
  LuaEffect::parameter(int index) const` - the finding's `175-182`.
- `git show c2653f1721^:src/core/ScriptDawBindings.cpp` lines 586-595: `LuaFloatModel::setValue()`
  set `command.object0 = model;` and queued it with **no lifetime guard**, so a write queued
  before the device's deferred deletion was applied to the freed model.

Both halves are closed at this branch's HEAD, and both closing commits are ancestors of HEAD
(`git merge-base --is-ancestor <commit> HEAD` -> 0 for each):

| commit | date | what it closed |
|---|---|---|
| `c2653f1721` (new-p12-229) | 2026-10-16 | the wrapper holds a `QPointer`, so a destroyed model clears it |
| `7af4441e8f` (new-p14-290) | 2026-11-27 | a queued command carries a `QPointer` lifetime guard; the apply side drops it when the target is gone |

## The code that makes the finding impossible now

- `src/core/ScriptDawEffects.cpp:187-195` - `LuaEffect::parameter()` still returns
  `ScriptBindings::newFloatModel(models.at(index))`; it did not need changing. The wrapper it
  returns is now a tracked view, not a raw pointer.
- `include/ScriptBindings.h:150` - `QPointer<AutomatableModel> m_model;` and the class comment at
  `:116-122` states the contract: "every project object a view names is a Model, hence a QObject,
  and a script can have that object deleted while the view is still on the Lua stack. QPointer
  clears itself in the QObject destructor, so a view of a removed object reports isValid() == false".
- `src/core/ScriptDawBindings.cpp:604` - the constructor stores the model in that `QPointer`.
- `src/core/ScriptDawBindings.cpp:635-643` - `LuaFloatModel::setValue()` resolves the live model and
  returns without queueing when `resolve()` is null (`:637-638`), i.e. a write made after the
  deletion is refused where it is made.
- `src/core/ScriptDawBindings.cpp:621-634` - `LuaFloatModel::value()` re-reads the `QPointer` after
  its `flushCommandsForRead()`, so a flush that frees the model cannot be followed by a dereference
  (new-p16-209's rework).
- `include/ScriptEngine.h:194-200` - `QPointer<QObject> lifetime;` on `ScriptCommand`, and
  `setCommandTarget()` (`:203-217`) sets it to the target itself.
- `src/core/ScriptDawEdit.cpp:325-330` - `queuedTargetAlive()` is false when `object0` is set and
  the guard is null; `src/core/ScriptDawEdit.cpp:337-346` (`applyQueuedCommand`) then drops the
  command and reports `[error] a queued edit was dropped: the object it named was deleted before it
  was applied`. `src/core/ScriptEngine.cpp:510-519` runs that function before its own switch, for
  every queued command, `SetModelValue` included.

The wrapper is deliberately not re-resolved through the effect id: `src/core/ScriptDawEffects.cpp`
`:33-38` and `include/ScriptBindings.h:116-122` record why. A parameter's model is its exact
identity; an id-based re-resolve would land on whichever device later took that id (fx ids are
renumbered after a removal - a verified fact), while the `QPointer` fails closed.

Siblings that share the same machinery and were checked, not changed: `LuaBoolModel::setValue`
(`src/core/ScriptBindings.cpp:567-569`, same `QPointer` + `setCommandTarget`) behind
`LuaMixerChannel::muteModel()/soloModel()` and `LuaTrack::muteModel()`;
`LuaInstrument::parameterModel()` and `LuaMixerChannel::gainModel()` (pooled `LuaFloatModel`s);
`enqueueModelWrite()` (`src/core/ScriptDawEdit.cpp:131-158`), whose `SetModelValue` is guarded the
same way.

## Regression test (this branch's only change)

`tests/src/core/ScriptDawEffectsTest.cpp` (already registered; the file is in `tests/fork-sources.txt`
and was not added here):

- `aParameterWrapperIsRefusedOnceItsDeviceIsDeleted` - the wrapper is taken the way a script takes
  it (`channel(i):chain():effect(0):parameter(gain)`, over a real `racktest::RackParamEffect`), the
  device is removed through the chain wrapper, the deferred deletion is delivered, and then the
  wrapper must be invalid and must queue nothing.
- `aParameterWriteQueuedBeforeTheDeletionIsDropped` - the finding's order: keep the wrapper, remove
  the device, queue the write while the model is still alive, deliver the deferred deletion (which
  frees the model - a separate `QPointer` witness proves it), then `processCommands()` must drop the
  command and report it.

Deterministic seam: `autoApply` is off for the duration (restored by a `QScopeGuard`), the deletion
is delivered by `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` - the same
step `DeviceAbUndoTest.cpp:214` uses - and the apply side is driven by explicit
`processCommands()`. No sleeps, no wall clock, no threads of the test's own.

## RED / GREEN evidence

Every command below was run in this session; the log file named is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-286.r1/logs/`.

GREEN at HEAD:

| command | exit | log |
|---|---:|---|
| `cmake --build build --target ScriptDawEffectsTest -j4` | 0 | `build-6.log` |
| `ctest -R "^ScriptDawEffectsTest$" --output-on-failure` (from `build/tests`) | 0 (1/1) | `test-5-green.log` |
| `./ScriptDawEffectsTest -v1` (from `build/tests`) | 0 (10 passed) | `test-6-functions.log` |

RED, first half - the pre-new-p12-229 raw pointer, restored by `logs/red-b-qpointer.patch`
(`QPointer<AutomatableModel> m_model;` -> `AutomatableModel* m_model{nullptr};` plus the
`m_model.data()` re-read at `src/core/ScriptDawBindings.cpp:631`):

| command | exit | log |
|---|---:|---|
| `git apply .../logs/red-b-qpointer.patch` | 0 | - |
| `cmake --build build --target ScriptDawEffectsTest -j4` | 0 | `build-7-red-b.log` |
| `./ScriptDawEffectsTest aParameterWrapperIsRefusedOnceItsDeviceIsDeleted` | **1** | `test-7-red-b.log` |
| `git apply -R .../logs/red-b-qpointer.patch` | 0 | - |

```
FAIL!  : ScriptDawEffectsTest::aParameterWrapperIsRefusedOnceItsDeviceIsDeleted() '!tested.parameter->isValid()' returned FALSE. (the parameter wrapper outlived the model it holds)
   Loc: [../../tests/src/core/ScriptDawEffectsTest.cpp(273)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 491ms
EXIT=1
```

RED, second half - the pre-new-p14-290 unguarded apply side, restored by `logs/red-a-guard.patch`
(`queuedTargetAlive()` returning `true` unconditionally):

| command | exit | log |
|---|---:|---|
| `git apply .../logs/red-a-guard.patch` | 0 | - |
| `cmake --build build --target ScriptDawEffectsTest -j4` | 0 | `build-8-red-a.log` |
| `./ScriptDawEffectsTest aParameterWriteQueuedBeforeTheDeletionIsDropped` | **134** (SIGABRT) | `test-8-red-a.log` |
| `git apply -R .../logs/red-a-guard.patch` | 0 | - |

```
PASS   : ScriptDawEffectsTest::initTestCase()
pure virtual method called
Received signal 6 (SIGABRT)
EXIT=134
```

The unguarded apply side called into the freed model: that is the finding's "the queued write can
dereference the freed model", observed directly.

GREEN restored, then the whole `ctest -R` family (the seven siblings had to be built first -
they were not in this build tree):

| command | exit | log |
|---|---:|---|
| `cmake --build build --target ScriptDawEffectsTest -j4` | 0 | `build-9-green.log` |
| `cmake --build build -j4 --target ScriptBindingsTest ScriptDawBindingTest ScriptDawQueueFullTest ScriptDawModelRegistrationTest ScriptDawModelUndoStepTest ScriptDawPairReservationTest ScriptDawRemovalUndoTest` | 0 | `build-10-family.log` |
| `ctest -R "^(ScriptDawEffectsTest\|ScriptBindingsTest\|ScriptDawBindingTest\|ScriptDawQueueFullTest\|ScriptDawRemovalUndoTest\|ScriptDawModelRegistrationTest\|ScriptDawModelUndoStepTest\|ScriptDawPairReservationTest)$" --output-on-failure` (from `build/tests`) | 0 (8/8) | `test-10-family.log` |

Gates:

| command | exit | log |
|---|---:|---|
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` |

```
feature-check kads-new-p14-286 (base 8e48d6bd3, 1 changed files; logs in .../build/feature-check)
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

`git diff` at this branch's HEAD is `tests/src/core/ScriptDawEffectsTest.cpp` only: both RED patches
were reverted (`git apply -R`, exit 0 each), so no product file is modified by the branch.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Two mechanisms
  had to be reverted, one per half of the finding; both are product code that predates this branch,
  so each RED is the reversal of an ancestor commit's hunk on top of HEAD.
  `aParameterWrapperIsRefusedOnceItsDeviceIsDeleted` exits 1 with the QPointer reverted
  (`test-7-red-b.log`, `EXIT=1`, `FAIL! ... '!tested.parameter->isValid()' returned FALSE`) and 0
  with it (`test-6-functions.log`, `EXIT=0`). `aParameterWriteQueuedBeforeTheDeletionIsDropped`
  aborts with the apply-side guard reverted (`test-8-red-a.log`, `EXIT=134`, `pure virtual method
  called`) and passes with it (`test-10-family.log`, `EXIT=0`, 8/8 including both new cases).
- **The test is deterministic.** No sleeps, no wall clock, no thread of its own. The seams are
  `ScriptEngine::setAutoApply(false)` (restored by `QScopeGuard`), explicit `processCommands()`, and
  `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` for the removal's deferred
  deletion. A `QPointer<AutomatableModel>` witness outside the wrapper asserts that the deletion
  really freed the model, so a pass cannot come from "nothing was deleted".
- **The fix is at the cause and complete.** The cause was two raw pointers: the wrapper's model and
  the queued command's target. Both are `QPointer`s at HEAD (`include/ScriptBindings.h:150`,
  `include/ScriptEngine.h:200`) and both consumers fail closed
  (`src/core/ScriptDawBindings.cpp:637-638`, `src/core/ScriptDawEdit.cpp:325-346`). Every path into
  the queued write was checked: `LuaFloatModel::setValue` (`src/core/ScriptDawBindings.cpp:635`),
  `LuaBoolModel::setValue` (`src/core/ScriptBindings.cpp:565`), `enqueueModelWrite`
  (`src/core/ScriptDawEdit.cpp:131`) and the sample-queue refusal wording - all use
  `setCommandTarget`, and the apply side's single `SetModelValue` case
  (`src/core/ScriptEngine.cpp:583`) is reached only after `applyQueuedCommand()` has vetted the
  guard. `LuaInstrument::parameterModel()`, `LuaMixerChannel::gainModel()/muteModel()/soloModel()`
  and `LuaTrack::volumeModel()/panningModel()` are the same pooled wrappers over the same
  `QPointer` and are covered by the same family run (`ScriptBindingsTest`,
  `ScriptDawQueueFullTest` pass).
- **No collateral damage.** This branch changes one test file. No product file, save format, command
  table or limit is touched: old projects load exactly as before, and no new check rejects any
  caller. The only behaviour the new tests drive is inside their own scope (their own mixer channel
  and test device, `autoApply` restored on exit), and every other case of
  `ScriptDawEffectsTest` still passes in `test-10-family.log`.
- **Verdict is ALREADY-FIXED, not FIXED.** The evidence is the code above plus the ancestor
  commits: `git merge-base --is-ancestor c2653f1721 HEAD` -> 0 and
  `git merge-base --is-ancestor 7af4441e8f HEAD` -> 0 in this session, and the pre-fix files
  (`git show c2653f1721^:...`) show the raw pointer and the unguarded setter the finding describes.
  The task's prescribed fix ("make parameter wrappers resolve through a live effect owner") is not
  applied, deliberately: re-resolving a parameter through its device's id would be weaker than the
  identity the `QPointer` tracks, because fx ids are renumbered after a removal.
- **Sibling commands / realtime / undo.** No `ControlCommands*`, `ControlReversibilityTable*` or
  `ControlRegistry*` file is touched (one test file only), so no command sibling and no
  `ControlCommandsSnapshot` change. Nothing added runs on the audio thread: the new code is test
  code, and the product paths it exercises (`LuaFloatModel::setValue`, `applyQueuedCommand`,
  `deleteLater`) are the control-thread paths they already were. No undo step is added or merged.

## Other findings

- A write made after the device is gone is refused silently by `LuaFloatModel::setValue()`
  (`src/core/ScriptDawBindings.cpp:638`, `if (!model) { return; }`), whereas a write already in the
  queue is reported. That silence is the same for every null-model wrapper in this binding
  (`LuaBoolModel::setValue`, `LuaTrack::volumeModel()`, the mixer models), so changing it is a
  console-behaviour decision for the binding as a whole, not part of this finding. Not changed here.
- The two new cases leave the mixer channel they create in place, exactly like the neighbouring
  `aWrapperKeptAcrossTheDevicesRemovalReadsNothing`; the device itself is deleted by the test.
