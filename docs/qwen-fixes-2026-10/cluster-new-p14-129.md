FIXED

Cluster new-p14-129: LADSPA dialog rebuilds accumulate signal connections (`plugins/LadspaEffect/LadspaControlDialog.cpp:129` in the finding; `:143-145` on this branch).

## Verdict evidence

REAL. `LadspaControlDialog::updateEffectView()` ended with an unconditional `connect(_ctl, SIGNAL(effectModelChanged(...)), this, SLOT(updateEffectView(...)), Qt::DirectConnection)`. Qt delivers one slot call per connection (`qobject.html`, connect: "By default, a signal is emitted for every connection you make; two signals are emitted for duplicate connections"), so every run of the slot added one more delivery of the next emission from that model.

Nuance measured this session: the only production emitter is `LadspaEffect::changeSampleRate()` (`plugins/LadspaEffect/LadspaEffect.cpp:163,168`), which emits `effectModelChanged` on the *outgoing* controls object and then deletes it. A connection added by the slot therefore lands on the *incoming* model, so with today's emitter the count stays at one per model and the doubling is latent: it fires only if a model emits `effectModelChanged(itself)` while a dialog is wired to it. The latent form is real and was reproduced deterministically: emitting `effectModelChanged(controls)` on the live model doubled the rebuild count every emission (plain dialog: 2, 4, 8 group subtrees per emission; matrix dialog: 3, 6, 12 subtrees per emission), because each slot run re-connected the same sender. The fix removes the accumulation for both dialogs regardless of emitter shape.

Sibling: `LadspaMatrixControlDialog::updateEffectView()` (`plugins/LadspaEffect/LadspaMatrixControlDialog.cpp:216-218`) had the identical unconditional connect, and it is the view `LadspaControls::createView()` actually hands out (`plugins/LadspaEffect/LadspaControls.h:63-66`). Fixed the same way.

Fix: both connects now use `Qt::DirectConnection | Qt::UniqueConnection` ("If there is already a duplicate (exact same signal to the exact same slot on the same objects), the connection will fail" — qobject.html). A new model still gets its first connection (sender differs), a repeated run on the same model does not add another, and a null model still returns early before the connect (the new-p21-207 guard at `LadspaControlDialog.cpp:78-90` is untouched). UniqueConnection is available in Qt5 and Qt6 for member-function connects, matching the dual-version CI.

## Regression tests

In `tests/src/plugins/PluginPortsMigrationTest.cpp` (which already compiles the plain dialog in and hosts the live ladspaeffect module):

- `ladspaControlDialogRebuildsOncePerEffectModelChange` — builds a live amp effect, constructs the plain dialog on its controls, installs a `ChildAddedCounter` event filter counting widget subtrees created directly under the dialog, then emits `effectModelChanged(controls)` three times. One rebuild creates one QGroupBox subtree per processor (amp is mono → two linked processors), so the count must be 2 every emission and `findChildren<QGroupBox*>().size()` must stay 2.
- `ladspaMatrixControlDialogRebuildsOncePerEffectModelChange` — same shape against the matrix dialog; asserts the per-emission subtree count stays at the first emission's value (widget construction inside the matrix adds further widgets under the dialog, so the absolute total is a widget-internals constant; the bug is the growth) and that the scroll area's widget is replaced every emission.

`tests/CMakeLists.txt` additionally compiles `LadspaMatrixControlDialog.cpp`, `LadspaControls.cpp` and `LadspaWidgetFactory.cpp` into the test binary (the matrix dialog and the model's moc were not linked before). The tests are deterministic: synchronous emission on the GUI thread, no sleeps, timers or threads.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-129.r1/logs`

| Step | Command (abbreviated) | Log | EXIT |
| --- | --- | --- | --- |
| Baseline build (both targets) | `cmake --build build --target PluginPortsMigrationTest LadspaGlobalLinkTest -j4` | `build-1-baseline.log` | 0 |
| Baseline: existing dialog null-guard slot | `./PluginPortsMigrationTest ladspaControlDialogSurvivesFailedInstantiationsDuringSampleRateChange` | `test-1-baseline-dialog.log` | 0 |
| RED build (new tests, unfixed product) | `cmake --build build --target PluginPortsMigrationTest -j4` | `build-10-red.log` | 0 |
| RED run, plain dialog | `./PluginPortsMigrationTest ladspaControlDialogRebuildsOncePerEffectModelChange` | `test-7-red-plain.log` | 1 (count 4 ≠ 2 on emission 2) |
| RED run, matrix dialog | `./PluginPortsMigrationTest ladspaMatrixControlDialogRebuildsOncePerEffectModelChange` | `test-7-red-matrix.log` | 1 |
| GREEN build (fixed) | `cmake --build build --target PluginPortsMigrationTest ladspaeffect -j4` | `build-11-green.log` | 0 |
| GREEN run (both new + null-guard slot) | `./PluginPortsMigrationTest ladspaControlDialogRebuildsOncePerEffectModelChange ladspaMatrixControlDialogRebuildsOncePerEffectModelChange ladspaControlDialogSurvivesFailedInstantiationsDuringSampleRateChange` | `test-11-green.log` | 0 |
| 4b: save fix patch | `git diff -- plugins/LadspaEffect/LadspaControlDialog.cpp plugins/LadspaEffect/LadspaMatrixControlDialog.cpp > logs/fix.patch` | `fix.patch` | 0 |
| 4b: reverse fix | `git apply -R logs/fix.patch` | - | 0 |
| 4b: rebuild unfixed | `cmake --build build --target PluginPortsMigrationTest -j4` | `build-15-4b-unfixed.log` | 0 |
| 4b: run unfixed | `./PluginPortsMigrationTest ladspaControlDialogRebuildsOncePerEffectModelChange ladspaMatrixControlDialogRebuildsOncePerEffectModelChange` | `test-12-4b-unfixed.log` | 2 (plain 4≠2, matrix 6≠3) |
| 4b: reapply fix | `git apply logs/fix.patch` | - | 0 |
| 4b: rebuild fixed (+ zene) | `cmake --build build --target PluginPortsMigrationTest ladspaeffect zene -j4` | `build-16-4b-fixed.log` | 0 |
| 4b: run fixed (4 LADSPA slots) | `./PluginPortsMigrationTest <4 slots>` | `test-17-final-green.log` | 0 |
| Full PluginPortsMigrationTest binary, fixed | `./PluginPortsMigrationTest` | `test-14-fullbinary.log` | 4 (pre-existing, see below) |
| Full binary, product fix reversed | `git apply -R` + rebuild + `./PluginPortsMigrationTest` | `test-16-unfixed-full.log`, `build-17-preexisting-check.log` | 6 (the same 4 + my 2) |
| LADSPA family build | `cmake --build build --target LadspaGlobalLinkTest LadspaChannelCountsTest LadspaPortDialogTest LadspaManagerTest LadspaDescriptionTest -j4` | `build-19-family.log`, `build-20-family2.log` | 0 |
| LADSPA family ctest | `cd build/tests && ctest -R 'Ladspa' --output-on-failure` | `test-19-ladspafamily2.log` | 0 (5/5) |
| Gates | `python3 .../qwen/feature_check.py <worktree>` | `gate-1-feature-check.log` | 0 (all PASS) |

Round 2 (external check: the new slots carried `QSKIP` guards copied from neighbouring slots): the two new slots now follow this file's `#ifndef Q_OS_WIN` precedent (`ladspaEffectProcessesAudioPortsWithoutDirectionInTheirNames`) — declarations and definitions are compiled out on Windows, where no test host can load plugin modules, and there is no `QSKIP` anywhere in the new code. Re-proven in the r2 log folder (`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-129.r2/logs`): GREEN build `build-1-green.log` EXIT 0, GREEN run `test-1-green.log` EXIT 0; 4b patch saved from the base commit (`git diff 8e48d6bd35 HEAD -- <product files> > logs/fix.patch`, EXIT 0), reversed (EXIT 0), rebuild `build-2-4b-unfixed.log` EXIT 0, unfixed run `test-2-4b-unfixed.log` EXIT 2 (plain 4≠2, matrix 6≠3), reapplied (EXIT 0), rebuild `build-3-4b-fixed.log` EXIT 0, fixed run `test-3-final-green.log` EXIT 0; LADSPA family `test-4-family.log` EXIT 0 (5/5).

The full `PluginPortsMigrationTest` binary exits 4 with the fix and 6 without it (my two new slots), so the 4 remaining failures are pre-existing on this branch tip and unrelated to this change.

## Scope

- Fixed: the `effectModelChanged` connect in both LADSPA control dialogs.
- Not changed: `LadspaEffect::changeSampleRate()` emission behaviour; the null-model detach path (new-p21-207); the dialogs' rebuild logic. Behaviour outside repeated same-model emissions is identical: first connect per model, DirectConnection delivery, auto-disconnect on sender destruction.
- No audio-thread, undo, command or persistence surface touched; no new files (registration notes appended to the existing `tests/upstream-modifications.txt` entries for both dialog .cpps and `tests/CMakeLists.txt`).

## Self-check

- **The regression test FAILS without the fix and PASSES with it.** RED: `test-7-red-plain.log` EXIT 1 (count 4 vs 2), `test-7-red-matrix.log` EXIT 1. 4b with `git apply -R`: `test-12-4b-unfixed.log` EXIT 2 (plain 4≠2, matrix 6≠3). Reapplied: `test-17-final-green.log` EXIT 0, and `test-11-green.log` EXIT 0. Round 2 re-proof (r2 logs, skip-free slots): unfixed `test-2-4b-unfixed.log` EXIT 2, fixed `test-3-final-green.log` EXIT 0. No `QSKIP`/`QEXPECT_FAIL` exists in the new test code; on Windows the slots are not compiled (the file's `#ifndef Q_OS_WIN` precedent), not skipped at runtime.
- **The test is deterministic.** Synchronous `emit controls->effectModelChanged(controls)` on the test thread feeding a `ChildAdded` event-filter counter; no wall clock, sleep, timer or race.
- **The fix is at the cause and complete.** Both dialogs that connect `effectModelChanged` in their slot (searched: only these two connect sites exist) now use UniqueConnection. The only emitter (`LadspaEffect::changeSampleRate`) is unchanged; a model change still connects the dialog to the new model exactly once.
- **No collateral damage.** UniqueConnection only suppresses exact duplicates; first-connection behaviour, delivery order and null handling are unchanged. The pre-existing `ladspaControlDialogSurvivesFailedInstantiationsDuringSampleRateChange` and `ladspaEffectSurvivesFailedInstantiationsDuringSampleRateChange` slots pass (`test-17-final-green.log`). The full-binary delta (EXIT 6 → 4) shows no new failures. Saved projects and project loading are untouched.
- **Not ALREADY-FIXED or FALSE-POSITIVE.** The unconditional connect is present on this branch at `LadspaControlDialog.cpp:143-145` and `LadspaMatrixControlDialog.cpp:216-218`; the RED runs above demonstrate the accumulation.
- **Gates.** `feature_check.py` EXIT 0, all rows PASS (`gate-1-feature-check.log`).

## Files committed

- `plugins/LadspaEffect/LadspaControlDialog.cpp`
- `plugins/LadspaEffect/LadspaMatrixControlDialog.cpp`
- `tests/CMakeLists.txt`
- `tests/src/plugins/PluginPortsMigrationTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p14-129.md` (this report)

No new source files, so no `tests/fork-sources.txt` entry is needed; both changed inherited .cpps already had `tests/upstream-modifications.txt` entries (extended in place).

## Other findings

- The full-binary run shows 4 pre-existing failing slots on this branch tip (present with the product fix reversed, EXIT 6 = 4 + my 2). Individually failing: `malletsVoiceLimitIsEnforcedPerInstrument`, `malletsVoiceLimitSurvivesDeviceChange`, `comparisonIsSensitive`, `nonRealtimeLadspaEffectsAreInvalid`, `slice5InstrumentsAreLiveAndDistinct`, `slice6PluginsAreLiveAndExact`, `slice7PluginsAreLiveAndExact`, `slice8PluginsAreLiveAndExact` (some pass in the full run; order-dependent). Not investigated here — unrelated to LADSPA dialogs.
- The migrated-vs-reference hash diffs for multitapecho, monstro and gigplayer printed during `migratedPluginsPreserveBehaviour` do not fail that slot (it PASSes); noted only as observed.
