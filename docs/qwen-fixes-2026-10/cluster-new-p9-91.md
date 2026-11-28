ALREADY-FIXED

# cluster new-p9-91 - Redo after a failed effect restore can remove a same-plugin sibling

## Verdict

The defect was **real**, and on this branch it is **already fixed at the cause** in
`src/core/ControlStructuralSupport.cpp`. The fix landed in `d3a5b4b89f` ("fix(rework 51e7da51f): a redo
after a refused undo removes nothing", 2026-10-08), which is an ancestor of this branch's HEAD
(`git merge-base --is-ancestor d3a5b4b89f HEAD` -> EXIT=0, `logs/commands.log`; the branch was cut from
`23cd3568d9`). This session changed **no product code**; it added the regression test that pins the fix
(the existing test, as it stands after new-p14-82, no longer reaches the product's redo - see below).

The two halves of the finding, against the code at HEAD:

* **Where the fallback lives.** `removeRecordedEffect()` (`ControlStructuralSupport.cpp:627-635`) takes the
  device `madeEffect()` finds (`:613-621`): the recorded device while it is still on the chain, else the
  device at the recorded `slot` when its plugin name matches. That slot fallback is exactly what could
  "identify an unrelated sibling".
* **Where the redo now goes.** The redo of a recorded removal, `journalRemovalDocument()`'s second closure
  (`:762-765`), calls **`removeBuiltDevice()`** (`:640-650`), not `removeRecordedEffect()`.
  `removeBuiltDevice()` returns before touching the chain when `built.isNull()` - and a failed restore
  leaves `*made` null on both failure exits of the undo (`:752` when the device cannot be instantiated,
  `:755` when it cannot be attached). It also returns when the built device is no longer on the chain
  (`:644-648`). So with a failed restore the redo removes nothing, and the same-plugin sibling at the
  recorded slot is untouched.

Before the fix the redo called `removeRecordedEffect(chainOf(), *made, index, plugin)` directly; the
commit message of `d3a5b4b89f` records that the old code removed `B` from a chain `[X, B]` of two
BassBooster devices.

## The regression test, and why the branch needed one

New case in the existing area file `tests/src/core/ScriptDawRemovalUndoTest.cpp`:
`aRedoOfARemovalWhoseUndoBuiltNothingRemovesNoSibling()` (`:548-604`).

It drives the **product's own step** end to end, not a copy of it: the removal goes through the script
binding (`chain:removeEffect(0)`, `ScriptDawEdit.cpp:259` -> `control::journalEffectRemoval` ->
`journalRemovalDocument`), and the undo/redo are the project journal's. Chain `[X, B]`, both the same
native device. `X` (slot 0) is removed, then the undo's rebuild is made to fail at `attachRecordedDevice()`
by the audio engine's own registration-failure seam,
`AudioEngine::setAutomatableModelRegistrationFailureForTest` (`include/AudioEngine.h:632`,
`src/core/AudioEngine.cpp:657-661`; the same seam `ReversibilityUndoDeviceTest.cpp:382` and
`ScriptDawModelRegistrationTest.cpp:197` use). The undo therefore builds nothing (`:752`/`:755`), `B` stays
at slot 0, and the redo must remove nothing.

**Review round 2 - no skip.** The first version of the case copied the file's older prologue
`if (!loadableDevice(...)) { QSKIP(...); }`, and the external check (`kads_submit_extra.py`) reads an
**added** `QSKIP` in a test file as a weakened test
(`kads_submit_extra.py:weakening()`, `SKIP_RE`). The case now **asserts** the prerequisite instead
(`:552-556`):

```cpp
// An assertion, not a skip: this case is the product-level pin for the
// redo rule, so a build without a loadable effect module must fail here
// rather than retire the case silently.
QVERIFY2(loadableDevice(&device, &deviceName),
	"this build lists no loadable effect module, so the case cannot run");
```

That is stricter than the eleven older cases in the file, not weaker: a build without a loadable effect
module now fails this case instead of retiring it. Nothing else in the file changed, and no assertion was
removed (the check's `lost = removed - added` is 0 for the file).

The case that already existed, `aRedoAfterAFailedUndoRemovesNothing()` (`:454-537`), documents the rule but
does **not** pin the product: since new-p14-82 made `journalRemovalDocument()` refuse an unusable document
(`removalDocumentRecordable` -> `deviceDocumentIsUsable`), that case writes its own structural step through
`control::addStructuralUndoStep()` with its **own** redo closure (`:494-522`), which checks `*made !=
nullptr` itself. Reverting the product's guard does not fail it - the red run below shows the rest of the
suite stayed green with the guard undone while the new case failed.

## Test matrix

| Path | What the test does | Result |
|---|---|---|
| Normal (removal undo builds the device) | existing `aScriptsRemovedEffectIsUndoneByItsOwnStep`, `aPluginUnloadOfTheLastEffectOfAnEnabledChainRestoresItOnUndo`; the device is rebuilt at its slot and the redo takes exactly that device out | PASS (`test-1-green-family.log`, TEST_EXIT=0) |
| Failure (restore refused) | new `aRedoOfARemovalWhoseUndoBuiltNothingRemovesNoSibling`: undo builds nothing, redo removes nothing, `takeStructuralRestoreFailure()` reports the refusal | PASS (same run); RED without the guard, TEST_EXIT=8 |
| Exhaustion | existing `aScriptsRemovedEffectIsUndoneOnceAtTheUndoCap`, `...AtCapOne`: the removal is still one step at the undo cap and no checkpoint is left behind | PASS (same run) |
| Reconfiguration (chain rebuilt) | `madeEffect()`'s slot fallback stays for the callers that need it after a rebuild; `removeBuiltDevice()` is used only by the removal redo, where the journal's ordering cannot rebuild the chain between that undo and its redo | not changed by this session (no product diff) |
| Audio thread | no product code changed; the seam flips an atomic flag on the control thread only (`AudioEngine.cpp:645-648`) | n/a |
| Platform/build | test-only Qt/QtTest code, no Qt-6-only API, no POSIX path; the test file is already registered in `tests/CMakeLists.txt` (ctest #415) and unchanged in `tests/fork-sources.txt` / `tests/upstream-modifications.txt` | n/a (no new product code) |

## Commands and their exit codes

Worktree `kads-new-p9-91`, logs in `~/.config/kads/zene/state/runs/new-p9-91.r2/logs`, build tree
`build/`. Every command below was run in this session (round 2, on top of the round-1 commits); the exit
code is the one the log holds.

1. GREEN baseline with the new assertion (test file only changed):

   ```
   cmake --build build --target ScriptDawRemovalUndoTest -j4 > logs/build-1.log 2>&1
                                                                                BUILD_EXIT=0
   cd build/tests && ctest -R '^(ScriptDawRemovalUndoTest|ReversibilityUndoDeviceTest|UndoHonestyTest|DeviceMovesUndoTest|ScriptDawBindingTest)$' \
        --output-on-failure > logs/test-1-green-family.log 2>&1                    TEST_EXIT=0
   ```
   `test-1-green-family.log`: `100% tests passed out of 5`.

2. RED - the already-present fix undone. `pre-fix.patch` is the **pre-fix** body of
   `removeBuiltDevice()` (no `built.isNull()` guard, straight to `removeRecordedEffect()`); it is named
   `pre-fix` on purpose, because this session made no product change to save as `fix.patch`.

   ```
   git diff -- src/core/ControlStructuralSupport.cpp > logs/pre-fix.patch      PATCH_EXIT=0  (19 lines)
   cmake --build build --target zene ScriptDawRemovalUndoTest -j4 > logs/build-2-pre-fix.log 2>&1
                                                                                BUILD_EXIT=0
   cd build/tests && ctest -R ScriptDawRemovalUndoTest --output-on-failure \
        > logs/test-2-red.log 2>&1                                               TEST_EXIT=8
   ```
   `test-2-red.log`:
   `FAIL!  : ScriptDawRemovalUndoTest::aRedoOfARemovalWhoseUndoBuiltNothingRemovesNoSibling() Compared
   values are not the same / Actual (static_cast<int>(chain->effects().size())): 0 / Expected (1): 1 /
   Loc: [../../tests/src/core/ScriptDawRemovalUndoTest.cpp(599)]`, and
   `Totals: 12 passed, 1 failed, 0 skipped, 0 blacklisted`. Every other case in the class stayed green.

3. GREEN - the fix restored.

   ```
   git apply -R logs/pre-fix.patch                                              APPLY_R_EXIT=0
   cmake --build build --target zene ScriptDawRemovalUndoTest -j4 > logs/build-3-green.log 2>&1
                                                                                BUILD_EXIT=0
   cd build/tests && ctest -R '^(ScriptDawRemovalUndoTest|ReversibilityUndoDeviceTest|UndoHonestyTest|DeviceMovesUndoTest|ScriptDawBindingTest)$' \
        --output-on-failure > logs/test-3-green-final.log 2>&1                      TEST_EXIT=0
   ```
   `test-3-green-final.log`: `100% tests passed out of 5` - ReversibilityUndoDeviceTest, UndoHonestyTest,
   DeviceMovesUndoTest, ScriptDawBindingTest, ScriptDawRemovalUndoTest.
   After the reverse apply, `git diff --quiet -- src/core/ControlStructuralSupport.cpp` exits 0
   ("PRODUCT_IDENTICAL_TO_HEAD"), so the product tree is exactly the committed one.

4. Product file unchanged by this session (see 3), recorded in `logs/commands.log`.

5. Gates. `feature_check.py` **cannot complete in a Bunny lane**: its baseline bootstrap runs
   `git -C …/gate-baselines/tree checkout -q --detach 23cd3568…`, which the lane guard denies, and the
   cache directory is on a read-only mount, so a lane cannot populate it either. Each gate row was run
   directly instead, from the worktree:

   | Gate | Command | Result |
   |---|---|---|
   | fork-sources | `bash tests/fork-sources-gate.sh` | `PASS: every tracked source in scope is registered (2818 fork-NEW, 1214 inherited, 49 tooling).` EXIT=0 (`logs/gate-fork-sources.log`) |
   | all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | EXIT=0 (`logs/gate-all-sources.log`) |
   | no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | EXIT=0 (`logs/gate-upstream.log`) |
   | check-namespace | `tests/scripted/check-namespace` | EXIT=0 (`logs/gate-namespace.log`) |
   | no-tautology | `bash tests/no-tautology-gate.sh` | EXIT=0 (`logs/gate-tautology.log`) |
   | doc-figures | `python3 tests/doc-figures-gate.py` | EXIT=0 (`logs/gate-docfigures.log`) |
   | complexity (ratchet) | `bash tests/complexity-gate.sh --check` | **cannot run here:** `lizard is not installed`, EXIT=2 (`logs/gate-raw-complexity.log`) |
   | file-length (ratchet) | `bash tests/file-length-gate.sh --check` | `PASS (check mode: no regressions; baseline not written)`, EXIT=0 (`logs/gate-raw-file-length.log`) |
   | `kads_submit_extra.py` (the external check that sent round 1 back) | `python3 …/kads_submit_extra.py --worktree <worktree>` | `kads_submit_extra: weakening, registration and ratchet checks pass against base 23cd3568d9`, EXIT=0 (`logs/extra-1.log`) |

   The two ratchet rows only judge *new* items in *my* files; my only changed source file is a test file.
   The file-length gate reports no regression, and the complexity gate produces no listing without
   `lizard`. Neither is affected by the missing base cache (an empty baseline can only report *more*
   items, never hide one).

## Realtime, undo, commands, registration

* **Realtime:** the diff contains no `src/` or `include/` change at all. The test flips
  `AudioEngine::setAutomatableModelRegistrationFailureForTest` from the test thread; the flag is an atomic
  read on the engine's registration path, not on the render loop.
* **Undo:** the test asserts the removal is one step (`journal->undoDepth() == 1`, `:582`) and that the
  failed undo then leaves the chain exactly as it was. No product undo behaviour changed.
* **Commands:** no command added, changed or removed; the command snapshot is untouched.
* **Registration:** no product file added; the test file already exists and is registered (`ctest` #415,
  `tests/CMakeLists.txt`), so neither `tests/fork-sources.txt` nor `tests/upstream-modifications.txt`
  changes.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** The
  product change here is the fix that pre-dates this session, so the "reverted" state is
  `logs/pre-fix.patch` (the guard removed, `zene` rebuilt): `TEST_EXIT=8`, `Actual 0 / Expected 1` at
  `ScriptDawRemovalUndoTest.cpp(599)`, `12 passed, 1 failed` (`logs/test-2-red.log`, BUILD_EXIT=0).
  Restored (`git apply -R`, rebuilt): `TEST_EXIT=0`, `100% tests passed out of 5`
  (`logs/test-3-green-final.log`, BUILD_EXIT=0). With the guard undone the other twelve cases of the class
  still pass, so the new case is the one that detects the defect.
* **The test is deterministic: no wall-clock timing, sleeps or races.** The only injected value is the
  audio engine's registration-failure flag (`setAutomatableModelRegistrationFailureForTest(true)`), set and
  cleared synchronously on the test thread with a `qScopeGuard`; no timers, no threads, no sleeps. The
  failing condition is a boolean the engine reads directly (`AudioEngine.cpp:660`). The prerequisite is a
  hard assertion (`:555-556`), so the case can never pass or retire itself because a module is missing.
* **The external check that sent round 1 back (`kads_submit_extra.py`) - weakening.** Round 1's report was
  bounced for one thing: the new case added `if (!loadableDevice(...)) { QSKIP(...); }`, and
  `kads_submit_extra.py:weakening()` flags any **added** `QSKIP` in a test file as a weakened test. That
  line is gone; the case asserts the prerequisite with `QVERIFY2` (`:552-556`). No assertion was removed
  from the file (the test diff touches only this case), so the same check's `lost = removed - added` is 0.
  Re-run after the fix commit:

  ```
  python3 …/kads_submit_extra.py --worktree <worktree> > logs/extra-1.log 2>&1      EXTRA_EXIT=0
  ```
  `logs/extra-1.log`: `kads_submit_extra: weakening, registration and ratchet checks pass against base
  23cd3568d9`. (That run also exercises the two ratchet gates in --check mode through its own path, with
  the same result as the table above.)
* **The fix is at the cause and complete: every caller and sibling checked.** `removeRecordedEffect()`'s
  remaining callers, and why each is consistent: `journalEffectLoad()`'s undo
  (`ControlStructuralSupport.cpp:775`) and `ControlDeviceMoves.cpp:74` (`recordRecreation`'s undo) and
  `:150` (the device-move undo) still go through the slot fallback, because for them the fallback is the
  documented way to find a device after the chain was REBUILT (`madeEffect`'s comment, `:610-612`) - a
  step's undo may run after a track removal's undo rebuilt the chain and its devices, when the kept
  pointer is gone. The removal redo is the one step where "the undo built nothing" and "the chain was
  rebuilt" cannot both be true (the journal rewinds in order, and a redo of the removal is impossible
  until the steps above it have been redone), which is why it got its own function rather than a change to
  `madeEffect()` - a change there would break the load/move cases. The three others are listed under Other
  findings; they are a different direction (undo after a failed redo) and out of this finding's scope.
* **No collateral damage.** The committed change is a test and this report; `git diff --quiet --
  src/core/ControlStructuralSupport.cpp` exits 0, so no saved-data path, format, limit or check changed.
  Old projects load exactly as before. The new test adds no limit and no check.
* **Verdict evidence (ALREADY-FIXED):** `src/core/ControlStructuralSupport.cpp:640-650`
  (`removeBuiltDevice`), `:762-765` (the removal redo calling it), `:752`/`:755` (`*made = nullptr` on
  either failed restore), and the ancestry of the fix commit `d3a5b4b89f` (2026-10-08) in HEAD.
* **`submit_check.py` FAIL "gates (feature_check.py)" - environmental, not a gate result.**
  `feature_check.py` aborts before it prints any table, inside `base_listings()`. It runs
  `git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9…`, which
  the lane guard denies (`bunny-guard: '…' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)`,
  then a `CalledProcessError`; `logs/gates-1.log`), and the cache file it wants is on a read-only mount
  (`~/.local/share/zene-bunny-fix` is `ro,nosuid,nodev,noatime,…` per `findmnt -T …/qwen/gate-baselines`;
  `touch` there answers `Read-only file system`), so a lane can neither run the checkout nor write
  `gate-baselines/23cd3568d9….json`. The base is the train tip (`FIX-BASE` = `050/m0-train-54`,
  `git merge-base HEAD 050/m0-train-54` = `23cd3568d9`), so no lane cut from it has a cached baseline and
  this is not specific to this change. Every gate row was therefore run directly (table above): the six
  simple gates EXIT=0, file-length EXIT=0, complexity cannot run here (`lizard is not installed`, EXIT=2).

## Other findings

1. **Same shape, different direction (not fixed here; out of scope).** After a *failed redo* of a device
   load, `journalEffectLoad()`'s undo (`ControlStructuralSupport.cpp:775`) and the device-move step
   (`ControlDeviceMoves.cpp:74`, `:150`) call `removeRecordedEffect()` with a null `made`, so the slot
   fallback can still name a same-plugin sibling. These need the failure recorded per step (the finding's
   suggested shape) without losing the rebuilt-chain fallback, i.e. a real design change; the earlier
   rework tracked this explicitly (`docs/bunny-fixes-2026-10-05/script/rework-2026-10-08.md:359-361`).
2. **The external check treats a copied prologue as a new skip.** `kads_submit_extra.py`'s `weakening()`
   looks at added lines only, so re-using the file's own `if (!loadableDevice(...)) { QSKIP(...); }`
   prologue in a new case is reported as weakening even though eleven older cases carry the identical
   line. The new case asserts instead; the eleven older lines are untouched (this job must not rewrite
   them).
3. **The existing case `aRedoAfterAFailedUndoRemovesNothing` no longer covers the product's redo** after
   new-p14-82 forced it onto `addStructuralUndoStep()` with its own closure (`:487-522`). Left as it is
   (the rule it documents is still worth asserting); the new case is the product-level pin.
4. **Environment, not the change:** this build tree had no `amplifier`/`bassbooster` plugin modules in
   round 1, so `DeviceMovesUndoTest` failed with `'the amplifier fixture must be built'` until those
   targets were built. They are built now, and the family passes.
5. **Gate tooling:** `feature_check.py` cannot bootstrap its ratchet baseline in a Bunny lane
   (`git checkout --detach` is denied by the lane guard, and `~/.local/share/zene-bunny-fix` is mounted
   read-only), and `lizard` is not installed here, so the complexity gate cannot run.
