ALREADY-FIXED

# cluster new-p15-182 — Effect parameter views can outlive their models

Verdict: **ALREADY-FIXED** on branch `bugs/qwen-new-p15-182`.

The finding says `LuaFloatModel` "returns its stored raw model pointer without
checking whether the model's owner still exists", so an effect-parameter view
kept across the removal of its effect or channel dereferences a dangling
pointer. That raw pointer is gone from this tree: commit
`c2653f17211e295d296e2543158ccc9c82f3ff8f` ("fix(script): a Lua view of a
deleted project object reports itself invalid (new-p12-229)", 2026-10-16)
turned the wrapper's model member into a `QPointer`, which nulls itself in the
model's `QObject` destructor. Every accessor then takes the sentinel / no-op
branch it already took for a wrapper that was never bound. The commit is an
ancestor of this branch's HEAD (`git merge-base --is-ancestor c2653f1721 HEAD`
→ EXIT=0).

No product code was changed by this run. The only edit is the regression test
the finding was missing: the parameter-view half of the scenario was untested
(`ScriptDawEffectsTest` covered the *device* view across a removal, never the
*parameter* view), so this run pins it.

## The claim, and what the code says today

| The finding's claim | Code today |
| --- | --- |
| `LuaFloatModel` stores a raw `AutomatableModel*` | `include/ScriptBindings.h:150` — `QPointer<AutomatableModel> m_model;`. The pre-fix shape was `AutomatableModel* m_model{nullptr};` (`git show c2653f1721^:include/ScriptBindings.h`, class `LuaFloatModel`), and `git show c2653f1721 -- include/ScriptBindings.h` shows that exact line replaced by the `QPointer` |
| `resolve()` returns the stored pointer unchecked (the finding's "line 565") | `src/core/ScriptDawBindings.cpp:606-614` — `resolve()` returns `m_model` (`:613`), which is the `QPointer`'s current value: null once the model is destroyed. Line 565 today is `LuaMixerChannel::soloModel`; the `LuaFloatModel` section the finding describes starts at `src/core/ScriptDawBindings.cpp:601` |
| a destroyed model therefore leaves a dangling pointer | every `AutomatableModel` is a `Model` is a `QObject` (`include/Model.h:36`, `include/AutomatableModel.h:109`), so `~QObject` clears the guard; `isValid()`, `value()`, `minValue()`, `maxValue()`, `name()` and `type()` all branch on `resolve() == nullptr` |
| removing the effect or its channel destroys the models | `Mixer::deleteChannel()` deletes the channel (`src/core/Mixer.cpp:1551`, `delete ch;`), whose `m_fxChain` member runs `~EffectChain()` (`src/core/EffectChain.cpp:150-153`) → `clear()` → the devices → their `EffectControls` → the parameter models |
| the parameter view is built from those models | `src/core/ScriptDawEffects.cpp:187` — `LuaEffect::parameter()` wraps the live parameter list (`controlEffectParameters`, the same list `plugin.param_get` reads) |
| a write queued against a later-destroyed model is dereferenced on the apply side | `include/ScriptEngine.h:200` — the command carries `QPointer<QObject> lifetime` (set by `setCommandTarget`, `:206`), and `queuedTargetAlive()` (`src/core/ScriptDawEdit.cpp:325-330`) drops a command whose guard is null before `applyQueuedCommand()` (`:337`) touches `object0` |

Siblings of the class, checked for consistency (definition of done item 3):
`LuaBoolModel` uses `QPointer<BoolModel>` too (`include/ScriptBindings.h:167`);
`LuaInstrument`, `LuaInstrumentTrack`, `LuaTrack` and `LuaPatternClip` were
converted by the same commit; `LuaMixerChannel`, `LuaEffectChain` and
`LuaEffect` hold no model or device pointer at all (they resolve stable ids on
every access, clusters 1663/5335). Every construction site of a model view —
`ScriptBindings::newFloatModel()` (`src/core/ScriptBindings.cpp:261`) and
`newBoolModel()` (`:271`), reached from `LuaInstrumentTrack::volumeModel()`
(`:652`), `:panningModel()` (`:657`), `LuaInstrument::parameterModel()`
(`:685`), `LuaTrack::volumeModel()` (`:755`), `LuaEffect::parameter()`
(`src/core/ScriptDawEffects.cpp:187`) and the channel's mute/solo models
(`src/core/ScriptDawBindings.cpp:548`, `:555`) — stores a `QPointer`, so the one
member is the whole guard for all of them. The mixer-gain view
(`newMixerGainModel`, `src/core/ScriptDawBindings.cpp:539`) names its channel by
id and resolves on each access instead.

## Test matrix (procedure step 3)

| Path | Where it is covered | Result this session |
| --- | --- | --- |
| normal path: a live device's parameter view reads and writes its model | `ScriptDawEffectsTest::theParametersAreTheOnesPluginParamGetReads` | PASS (`gain valid=true value=50.0 min=0.0 max=100.0`, `after=75.0`) |
| failure path in the finding: keep `p = fx:parameter(k)`, `mixer.remove_channel`, then read/write `p` | **new** `ScriptDawEffectsTest::aParameterViewKeptAcrossItsChannelsRemovalReadsNothing` (`tests/src/core/ScriptDawEffectsTest.cpp:244`) | PASS (`after value=0.0 valid=false name=[] min=0.0 max=0.0 type=unknown`, `afterWrite valid=false value=0.0`); with the pre-fix raw pointer the same test SIGSEGVs (EXIT=139) |
| sibling failure path: the device view kept across the device's removal, and across the channel's | `aWrapperKeptAcrossTheDevicesRemovalReadsNothing`, `aDeviceViewOfARemovedChannelReadsNothing` | PASS (`after valid=false id=[] plugin=[] params=0`) |
| the Boolean sibling view | `LuaBoolModel` shares the guard; covered by `ScriptBindingsTest` and `ScriptDawBindingTest` | PASS |
| exhaustion | no limit or check is added by this run; the queue-full path of the same wrapper is `ScriptDawQueueFullTest`, untouched | not re-run (see "Other findings") |
| reconfiguration | a `ch-<n>` id names a channel object, not a slot (SPEC-stable-ids.md slice 2), and a parameter view names its model rather than an id, so a later channel cannot inherit the view | covered by the new test's `after` reads |
| audio thread | no product file changed; the wrapper code runs on the script worker only and the reads flush the queue through the apply pump (`ScriptEngine::flushCommandsForRead`, `src/core/ScriptEngine.cpp:734`) | no new allocation, lock, wait or log on any render path |
| platforms | no new API, no Qt-6-only call; the `QPointer` member and its accessors are Qt 5.15 and Qt 6 | build on this box: Qt 6.12.0, GCC 16.2.1 |

## Commands, with the exit codes this session produced

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-182.r1/logs`.

1. Test written first, then built (it failed on one of my own assertions, a
   channel-count arithmetic error, not on the wrapper):
   - `{ cmake --build build --target ScriptDawEffectsTest -j4; } > logs/build-1.log 2>&1` → EXIT=0
   - `cd build/tests && { ctest -R "^ScriptDawEffectsTest$" --output-on-failure; } > logs/test-1.log 2>&1` → EXIT=8.
     The three Lua lines were already the expected ones; the failing line was my
     `QCOMPARE(numChannels(), before - 1)` (actual 3, expected 2), i.e. the test
     itself. The count is captured before the channel is created, so it is
     restored, not reduced; the assertion now compares the restored count and
     still fails if the channel is not removed.
2. GREEN on the unmodified product tree (the verdict's evidence):
   - `{ cmake --build build --target ScriptDawEffectsTest -j4; } > logs/build-2.log 2>&1` → EXIT=0
   - `cd build/tests && { ctest -R "^ScriptDawEffectsTest$" --output-on-failure; } > logs/test-2.log 2>&1` → EXIT=0
     (`100% tests passed out of 1`)
   - `cd build/tests && { ./ScriptDawEffectsTest aParameterViewKeptAcrossItsChannelsRemovalReadsNothing; } > logs/test-3.log 2>&1` → EXIT=0, transcript:
     `before valid=true value=50.0 name=Gain` /
     `after value=0.0 valid=false name=[] min=0.0 max=0.0 type=unknown` /
     `afterWrite valid=false value=0.0`
3. Control experiment (the step-4b equivalent for an already-fixed verdict): the
   pre-fix raw-pointer shape was restored by hand —
   `include/ScriptBindings.h:150` back to `AutomatableModel* m_model{nullptr};`
   and `src/core/ScriptDawBindings.cpp` `value()` back to `model = m_model;` —
   rebuilt, run, then reverted:
   - `{ cmake --build build --target ScriptDawEffectsTest -j4; } > logs/build-3-control.log 2>&1` → EXIT=0
   - `cd build/tests && { ./ScriptDawEffectsTest aParameterViewKeptAcrossItsChannelsRemovalReadsNothing; } > logs/test-4-control.log 2>&1` → EXIT=139
     (`Received signal 11 (SIGSEGV), code SEGV_MAPERR, accessing address 0x0000000000000000`, after the first `print`)
   - restored: `git diff -- include/ src/` → 0 lines; product code identical to HEAD.
   - `{ cmake --build build --target ScriptDawEffectsTest -j4; cd build/tests && ctest -R "^ScriptDawEffectsTest$" --output-on-failure; } > logs/build-4-restore-test-5.log 2>&1` → BUILD_EXIT=0, CTEST_EXIT=0 (`1/1` passed).
4. Family:
   - `{ cmake --build build --target ScriptDawBindingTest ScriptBindingsTest -j4; } > logs/build-5-family.log 2>&1` → BUILD_EXIT=0
   - `cd build/tests && { ctest -R "^ScriptDawEffectsTest$|^ScriptDawBindingTest$|^ScriptBindingsTest$" --output-on-failure; } > logs/test-6-family.log 2>&1` → EXIT=0 (`100% tests passed out of 3`, `ScriptDawEffectsTest`, `ScriptBindingsTest`, `ScriptDawBindingTest` all pass).
5. Gates: `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` → EXIT=0;
   `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
   `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`
   all PASS, `RESULT: PASS`.
6. After the commit (`748706965f`), the same two checks again, with this report
   in the tree: `python3 …/feature_check.py <worktree>` → `GATES_EXIT=0`
   (`RESULT: PASS`, 2 changed files), and
   `python3 …/submit_check.py <worktree> new-p15-182` → `SUBMIT_EXIT=0`
   (`RESULT: PASS - submit`: commits on the branch, working tree clean, report,
   tests added or changed, gates — all PASS) — `logs/gates-2-and-submit-1.log`.

Registration: the test file is a fork file already listed in
`tests/fork-sources.txt:3091`, and it is not a new file, so neither list changes.

## What this run changed

`tests/src/core/ScriptDawEffectsTest.cpp` only: one new test case,
`aParameterViewKeptAcrossItsChannelsRemovalReadsNothing` (`:244-277`), which
drives the finding's recipe through the real Lua surface
(`fx:parameter(k)` → `zene.command("mixer.remove_channel", {channel = id})` →
`p:value()`, `p:isValid()`, `p:name()`, `p:minValue()`, `p:maxValue()`,
`p:type()`, `p:setValue(80)`), asserts the mixer is back where it was, and
asserts the sentinels above. No product file changed, no command added, no
undo behaviour touched, no audio-path code touched.

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with
  it (exit codes).** There is no product change to revert: the guard the finding
  asks for is commit `c2653f1721`. Reverting *that* member to its pre-fix raw
  shape reproduces the dangling pointer, and the new test then dies with
  SIGSEGV: `test-4-control.log` → EXIT=139 (build `build-3-control.log` →
  EXIT=0). With the tree's `QPointer` shape: `test-3.log` → EXIT=0 and
  `test-6-family.log` → EXIT=0. Both runs are after a rebuild (the control log
  shows the header-induced recompile; the restore log shows the relink).
* **The test is deterministic: no wall-clock timing, sleeps or races.** The
  script's queue is drained by the wrapper's own flush (`LuaFloatModel::value()`
  calls `ScriptEngine::flushCommandsForRead()`, then re-reads the guard), and
  the reads are the script's own left-to-right concatenation; there is no wait,
  no timer and no second thread involved in the assertion. The only
  synchronisation is the engine's existing apply pump, which the wrapper's read
  path already uses. The removal happens in a `zene.command` and every later
  read sees the applied state, which is what the identical device-view test
  already relies on.
* **The fix is at the cause and complete.** One member, `QPointer<AutomatableModel>
  m_model` (`include/ScriptBindings.h:150`), guards every construction site of a
  model view (listed above, with line numbers); the sibling `LuaBoolModel` has
  the same guard; the id-resolved views hold no pointer; and the write path is
  guarded separately by the command's `lifetime` `QPointer`
  (`include/ScriptEngine.h:200`, checked at `src/core/ScriptDawEdit.cpp:325-330`).
* **No collateral damage.** No product file is changed by this run, so projects,
  saved data, limits and other callers are untouched; the new test only adds a
  case to the effect-chain test and leaves its existing six cases as they were
  (both suite runs above show them passing).
* **ALREADY-FIXED evidence.** `include/ScriptBindings.h:150` (the `QPointer`),
  `src/core/ScriptDawBindings.cpp:606-614` (`resolve()` returns its current
  value), `include/Model.h:36` and `include/AutomatableModel.h:109` (the model
  is a `QObject`, so `~QObject` clears the guard), `src/core/Mixer.cpp:1551`
  (the channel and its chain are destroyed synchronously), and the commit that
  made the change, `c2653f1721` ("the six raw pointer members in
  ScriptBindings.h become QPointers"), whose pre-image is the raw member the
  finding describes. The same conclusion for the sibling device view was already
  recorded in `docs/qwen-fixes-2026-10/cluster-new-p12-242.md`.
* **Pre-submit check.** `submit_check.py <worktree> new-p15-182` → `SUBMIT_EXIT=0`,
  `RESULT: PASS - submit`, no FAIL (`logs/gates-2-and-submit-1.log`). Nothing was
  skipped in this run; the only step not re-run is `ScriptDawQueueFullTest`
  (an unrelated wrapper path) and it is listed as untouched under "Other
  findings".

## Other findings

* `ScriptBindings::newFloatModel()` / `newBoolModel()` (`src/core/ScriptBindings.cpp:261`,
  `:271`) append a fresh wrapper to their pool on every access, with no
  per-object key, unlike the DAW pools (`src/core/ScriptDawBindings.cpp:81-112`,
  which dedupe by stable id after new-p12-245). A script that reads
  `fx:parameter(0)` in a loop therefore grows a C++ pool that the Lua memory
  budget does not count. That is a resource-growth issue, not a lifetime one,
  and it is outside this finding; not fixed here.
* The parameter view's `isValid()`, `name()`, `minValue()`, `maxValue()` and
  `type()` do not drain the script's queue before answering, while `value()`
  does. Immediately after a queued structural change they can report the
  pre-change state. That is the same staleness the fixed `value()` path
  addresses for itself, not a dangling pointer; not changed here.
