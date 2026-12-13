FALSE-POSITIVE

# cluster new-p16-49: redoing an emptying effect removal "can leave the chain enabled"

## Verdict

FALSE-POSITIVE. The finding says the removal record's redo "only removes the rebuilt
device" and so does not replay the emptied-chain switch-off that the original removal
performs. The redo removes the device through `EffectChain::removeEffect`, which is the
same function (and the same state change) the original removal runs, so the redo cannot
leave an emptied chain enabled. The recorded enabled value exists for the UNDO, because
appending a device switches a chain on; a redo that restored it would switch the emptied
chain back on, which is the bug the finding proposes to add.

## Code evidence (this branch, 34b5e30a2)

The reported path, end to end:

| step | code | what it does under test |
|---|---|---|
| forward removal, `plugin.unload` | `src/core/ControlCommandsPlugin.cpp:383-385` | `journalEffectRemoval(...)`, then `detachEffect(chain, effect)` |
| forward removal, script | `src/core/ScriptDawEdit.cpp:260-269` | same recorder, then `detachEffect` |
| forward removal, device replace | `src/core/ControlCommandsTrackPresets.cpp:137-138` | same recorder, then `chain->removeEffect(old)` |
| the detach itself | `src/core/ControlStructuralSupport.cpp:680-687` | `JournalPause`, then `chain->removeEffect(effect)` at `:686` |
| `EffectChain::removeEffect` | `src/core/EffectChain.cpp:309`, switch-off at `:339-342` | after the erase: `if (m_effects.empty()) { m_enabledModel.setValue(false); }` |
| the record's undo | `src/core/ControlStructuralSupport.cpp:741-760` | rebuilds the device, `appendEffect` (`EffectChain.cpp:293` sets the flag TRUE), then `live->setEnabledUnjournalled(wasEnabled)` at `:757` |
| the record's redo | `src/core/ControlStructuralSupport.cpp:761-764` | `removeBuiltDevice(...)` at `:764` -> `removeRecordedEffect` (`:627-635`), which calls `chain->removeEffect(effect)` at `:631` |

So the redo runs exactly the forward removal's removal call. `EffectChain::removeEffect`
is the code that notes and performs "an emptying removal switches the chain off"
(`src/core/EffectChain.cpp:339-342`); the redo replays it rather than skipping it. The
captured `wasEnabled` (`ControlStructuralSupport.cpp:735`) is restored only by the undo,
which must restore it because `appendEffect` turns the chain on. There is no gap to fill
in the redo, and no sibling path with a hand-written redo: all three forward removals
above share the one record.

The intended contract is already pinned by the suite, in tests that predate this cluster:
`tests/src/core/ScriptDawRemovalUndoTest.cpp:187` and `:230` both assert, after
`journal->redo()`, that the chain is empty AND `!chain->isEnabled()`. They pass at HEAD
(baseline run below, 12 passed, 0 skipped).

## What I ran, and what it showed

The suite's own assertions refute the claim, and an experiment shows what the finding's
proposed redo would do. To test the proposal rather than argue about it, I applied the
finding's fix in a scratch copy of the product file ("record and restore the [captured]
enabled state in the redo closure"): the redo closure was changed to
`removeBuiltDevice(...); live->setEnabledUnjournalled(wasEnabled);`. That is not a fix:
it re-enables the emptied chain, and three tests fail on it, two of them pre-existing
(`ScriptDawRemovalUndoTest.cpp:187` and `:230`). The product file was then restored from
a byte-identical copy (sha256 `644015d2eb9b9fb5de5cc5bfd000811b1abd1cc882204a72b43bccc6018d54e7`
before and after) and the suite went green again. No product change is left in this
branch: `git status` lists only the test file and this report.

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-49.r1/logs`.

| step | command | exit | log |
|---|---|---|---|
| baseline build | `cmake --build build --target ScriptDawRemovalUndoTest zene -j4` | 0 | `build-baseline-1.log` |
| baseline run | `cd build/tests && ctest -R '^ScriptDawRemovalUndoTest$' --output-on-failure` | **0** (1/1) | `test-baseline-2.log` |
| baseline, per case | `cd build/tests && ./ScriptDawRemovalUndoTest -v1` | 0 (12 passed, 0 failed, 0 skipped) | `test-baseline-3-verbose.log` |
| new test build | `cmake --build build --target ScriptDawRemovalUndoTest -j4` | 0 | `build-probe-1.log` |
| new test run | `cd build/tests && ctest -R '^ScriptDawRemovalUndoTest$' --output-on-failure` | **0** (1/1) | `test-probe-1.log` |
| new test, per case | `cd build/tests && ./ScriptDawRemovalUndoTest -v1` | 0 (13 passed, 0 failed, 0 skipped) | `test-probe-2-verbose.log` |
| finding's redo applied (scratch), build | `cmake --build build --target ScriptDawRemovalUndoTest -j4` | 0 | `build-proposed-fix-1.log` |
| finding's redo applied (scratch), run | `cd build/tests && ctest -R '^ScriptDawRemovalUndoTest$' --output-on-failure` | **8** (3 failed, 10 passed) | `test-proposed-fix-1.log` |
| product file restored (sha256 match), build | `cmake --build build --target ScriptDawRemovalUndoTest zene -j4` | 0 | `build-restored-1.log` |
| restored, run | `cd build/tests && ctest -R '^ScriptDawRemovalUndoTest$' --output-on-failure` | **0** (1/1) | `test-restored-1.log` |
| sibling suite build | `cmake --build build --target ReversibilityUndoDeviceTest -j4` | 0 | `build-sibling-1.log` |
| family run | `cd build/tests && ctest -R '^(ScriptDawRemovalUndoTest\|ReversibilityUndoDeviceTest)$' --output-on-failure` | **0** (2/2) | `test-family-1.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (RESULT: PASS, all rows PASS) | `feature-1.log` |
| completion check (before the commit) | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-49` | 1 (nothing committed yet, report missing) | `submit-1.log` |
| gates on the committed tree (2 files) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (RESULT: PASS, every row PASS) | `feature-2.log` |
| completion check on the committed tree | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-49` | **0** (RESULT: PASS - submit) | `submit-2.log` |

The failing run with the finding's redo applied, verbatim from `test-proposed-fix-1.log`:

```
FAIL!  : ScriptDawRemovalUndoTest::aScriptsRemovedEffectIsUndoneOnceAtTheUndoCap() '!chain->isEnabled()' returned FALSE. ()
   Loc: [../../tests/src/core/ScriptDawRemovalUndoTest.cpp(187)]
FAIL!  : ScriptDawRemovalUndoTest::aScriptsRemovedEffectIsUndoneOnceAtCapOne() '!chain->isEnabled()' returned FALSE. ()
   Loc: [../../tests/src/core/ScriptDawRemovalUndoTest.cpp(230)]
FAIL!  : ScriptDawRemovalUndoTest::aRedoneUnloadOfTheSoleEffectLeavesTheEmptyChainOff() '!chain->isEnabled()' returned FALSE. (the redo left the emptied chain enabled; the removal it replays switches it off)
   Loc: [../../tests/src/core/ScriptDawRemovalUndoTest.cpp(423)]
Totals: 10 passed, 3 failed, 0 skipped, 0 blacklisted, 600ms
```

## Test added

`tests/src/core/ScriptDawRemovalUndoTest.cpp:385`,
`aRedoneUnloadOfTheSoleEffectLeavesTheEmptyChainOff()`: on a mixer channel it loads one
device through the script binding (the chain comes out enabled), clears the journal, runs
`plugin.unload` on that device through `zene.command`, then `journal->undo()` and
`journal->redo()`. It asserts the finding's exact end state: after the removal and after
the redo the chain is empty and `!chain->isEnabled()` (`:421-423`), and after the undo the
device is back and the chain is enabled. The plugin.unload path had undo coverage
(`aPluginUnloadOfTheLastEffectOfAnEnabledChainRestoresItOnUndo`) but no redo coverage; the
script path's two redo cases (`:187`, `:230`) already existed. The test contains no
`QSKIP`: the device fixture is a `QVERIFY2` because this build lists a loadable module
(the run logs `Lv2 plugin SUMMARY: 36 of 36 loaded`, and the case loads the first
catalogue device the suite's own helper returns).

## Test matrix

| path | case | covered by |
|---|---|---|
| normal: enabled chain, sole effect, remove / undo / redo | the finding | new test `:385`; `:187`, `:230` |
| disabled chain, sole effect, remove / undo / redo | flag restore is not a re-enable | `aScriptsRemovedLastEffectOfADisabledChainStaysDisabledOnUndo`, `aPluginUnloadOfTheLastEffectOfADisabledChainStaysDisabledOnUndo` |
| non-emptying removal (two devices, chain off) | no flag change on either side | `aScriptsRemovedEffectFromADisabledChainWithTwoStaysDisabledOnUndo` |
| failure: the undo cannot rebuild the device | redo must remove nothing | `aRedoAfterAFailedUndoRemovesNothing` |
| capture refusal (no inverse recorded) | device stays, no step | `aScriptsRemovalThatCannotBeUndoneIsRefused` |
| exhaustion: undo stack at the cap and at cap 1 | one removal is one step | `aScriptsRemovedEffectIsUndoneOnceAtTheUndoCap`, `...AtCapOne` |
| reconfiguration: rack chain / clip chain / device replace | same recorder, same redo | `src/core/ControlCommandsTrackPresets.cpp:137-138`, `src/core/ScriptDawEdit.cpp:260-269` (read, not re-driven) |
| audio thread | unchanged: the redo runs `removeEffect` and `deleteLater`, no new allocation, lock, wait or log on the render path | product code unchanged |
| platforms | the test uses `QTEST_MAIN`, `QString::fromUtf8`, `QDomDocument`, the existing script binding: no Qt-6-only API | builds with the Qt 5.15 / MSVC CI |

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with it
  (exit codes).** There is no product change to revert: the verdict is FALSE-POSITIVE, so
  the equivalent proof is the finding's own fix. With the finding's redo applied in a
  scratch copy (`removeBuiltDevice(...)` followed by `setEnabledUnjournalled(wasEnabled)`),
  `test-proposed-fix-1.log` is exit **8** with three failures, two of them the pre-existing
  assertions at `:187` and `:230`; with the product file restored (sha256 identical,
  `644015d2...`), `test-restored-1.log` is exit **0** and `test-probe-2-verbose.log` shows
  13 passed, 0 skipped. The new test therefore fails in the direction the finding
  describes (an emptied chain left enabled) and passes on the branch as it stands.
* **The test is deterministic: no wall-clock timing, sleeps or races.** It injects no
  clock and waits on nothing: it creates a mixer channel, loads one catalogue device
  through the script binding, calls `journal->clearJournal()`, drives `plugin.unload`
  through `zene.command`, then calls `journal->undo()` and `journal->redo()` synchronously
  and reads `chain->effects()` and `chain->isEnabled()`. The only state it relies on is
  the journal's own step record, cleared explicitly with `clearJournal()`; `deleteLater`
  is only used by the product code and is not needed for any assertion.
* **The fix is at the cause and complete: every caller and sibling of what you changed was
  checked and stays consistent.** Nothing in the product changed. The three forward
  removals (`ControlCommandsPlugin.cpp:383-385`, `ScriptDawEdit.cpp:260-269`,
  `ControlCommandsTrackPresets.cpp:137-138`) all record through `journalEffectRemoval` /
  `journalRemovalDocument` and all remove through `EffectChain::removeEffect`, and all
  three share the one redo closure (`ControlStructuralSupport.cpp:761-764`). The other
  removal-shaped step, `journalEffectLoad`, has its own closure and was not touched.
* **No collateral damage.** The patch adds one test function to an existing fork test file
  and this report; no product file, no save format, no project loader, no command and no
  gate is touched, so old projects load exactly as before. The file is already registered
  (`tests/all-sources.txt:3311`; `tests/fork-sources.txt` carries it in its fork-file
  list, and the `fork-sources` gate row is PASS), so no registration entry was needed. The family run
  (`ScriptDawRemovalUndoTest`, `ReversibilityUndoDeviceTest`) is 2/2, and the gate table is
  all PASS including `complexity` and `file-length` ("no new item in your files"). No
  limit or check was added, so no other caller can be rejected by one.
* **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) that shows
  it.** The redo removes through `RemoveRecordedEffect`'s `chain->removeEffect(effect)`
  (`src/core/ControlStructuralSupport.cpp:631`, reached from `:764`), and
  `EffectChain::removeEffect` itself switches an emptied chain off at
  `src/core/EffectChain.cpp:339-342` - the same call the forward removal makes at
  `src/core/ControlStructuralSupport.cpp:686`. The intended contract is already asserted
  at `tests/src/core/ScriptDawRemovalUndoTest.cpp:187` and `:230`, which pass at HEAD. With
  the finding's proposed change the emptied chain is left enabled and those tests fail
  (`test-proposed-fix-1.log`, exit 8).

## Other findings

* The neighbouring tests in this file (all older than this cluster) guard their device
  fixture with `QSKIP`; the new test uses `QVERIFY2` instead. Left as they are, since they
  are not part of this unit.
* `ProjectJournal::undo()`/`redo()` still run their closures with journalling on and rely
  on each closure pausing it locally (recorded in
  `docs/bunny-fixes-2026-10-05/script/rework-2026-10-08.md`, "Scope left open"). Not
  changed here.
