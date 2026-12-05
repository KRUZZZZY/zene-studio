FIXED

# Cluster new-p16-52: mixer submix roles are lost on import

## Verdict: REAL

- Export: `src/core/DawProjectSession.cpp` `roleForMixerChannel` writes a bus strip (`MixerChannel::isBus()`) as `role="submix"`, master as `master`, anything else `regular`; `dawProjectModelFromSong` stores it in `DawProjectMixerChannel::role`.
- Import (before the fix): the strip loop in `applyDawProjectModel` created/reused strips by position and applied name, volume, mute and solo, but never read `entry.role`, so every bus came back as a generic channel. A strip reused from the replaced session also kept its old bus flag, even when the file called it `regular`.
- The reader does parse the role (`src/core/DawProjectReadTracks.cpp:406`, `:524`) and the writer emits it (`src/core/DawProjectWrite.cpp:410`), so the loss was only in the apply step.

## Fix

`src/core/DawProjectSession.cpp`: new helper `applyMixerChannelRole(channel, role)`, called from the strip loop in `applyDawProjectModel`.
- `submix` sets `setIsBus(true)`; any other non-empty role clears it (the engine has only the one bus flag, so `regular`/`effect`/`vca` map to "not a bus").
- Slot 0 (master) and an empty role (file written before roles were read) are left as they were, so old files load as before.
- The flag is read by the render thread, so the write happens inside `AudioEngine::requestChangeInModel()` / `doneChangeInModel()`, the same window `Mixer::createBusChannel` uses. Nothing is added to the audio thread.
- Siblings: the redo closure in `src/core/ControlCommandsDawProject.cpp:548-551` re-applies the model through the same function, so it gets the role too. Undo uses `restoreSession` (a snapshot), unchanged. No control command added.

## Regression test

New `tests/src/core/DawProjectMixerRoleImportTest.cpp` (new file, because `DawProjectInterchangeRoundTripTest.cpp` is already 3175 lines). Registered in `tests/CMakeLists.txt` (source list and the `QT_QPA_PLATFORM` property line) and `tests/fork-sources.txt`.
- `aSubmixChannelStaysABusAcrossExportAndImport`: master + regular + bus, `dawProjectModelFromSong`, `mixer->clear()`, `applyDawProjectModel`; the bus must be a bus, the regular strip and master must not.
- `aRegularChannelDoesNotKeepAStaleBusFlag`: a strip that is a bus in the live session but `regular` in the model must not stay a bus.
It uses only code that exists on the base (`createBusChannel`, `dawProjectModelFromSong`, `applyDawProjectModel`), no timing.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-52.r1/logs)

Test matrix: normal path (round trip), reconfiguration (stale bus flag on a reused strip), master untouched; failure/exhaustion paths are unchanged (the helper cannot fail); audio thread: write inside the change window only.

RED (fix reverted with `git diff -- src/core/DawProjectSession.cpp > fix.patch && git apply -R fix.patch`, EXIT=0):
- `cmake -S . -B build` (red-configure.log): EXIT=97, refused by the lane guard (configure is not allowed); not used.
- `cmake --build build --target DawProjectMixerRoleImportTest` (red-build.log): EXIT=2, no such target before regeneration.
- `cmake --build build --target DawProjectDeflateImportTest -j4` (red2-regen.log): EXIT=0 (regenerates CMake, creates the new target).
- `cmake --build build --target DawProjectMixerRoleImportTest -j4` (red2-build.log): EXIT=0.
- `cd build/tests && ctest -R DawProjectMixerRoleImportTest --output-on-failure` (red2-test.log): **EXIT=8**; both cases FAIL on their behaviour assertions (`DawProjectMixerRoleImportTest.cpp(72)` "the submix role was dropped", `(91)` "a stale bus flag survived").

GREEN (`git apply fix.patch`, EXIT=0):
- `cmake --build build --target DawProjectMixerRoleImportTest DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest -j4` (green-build.log): EXIT=0.
- `cd build/tests && ctest -R DawProject --output-on-failure` (green-test.log): **EXIT=0**; DawProjectInterchangeRoundTripTest, DawProjectDeflateImportTest, DawProjectMixerRoleImportTest and ControlDawProjectExportLoss all passed (4/4).

Gates: `python3 .../feature_check.py <worktree>` (gates.log): EXIT=0, RESULT: PASS. (Registration: the recipe derives the new test into `tests/all-sources.txt` only once it is tracked, and it is also in `tests/fork-sources.txt`, as in the train-repair companion-file commit; both lists have it. Before the commit the gate passed with the file untracked and listed only in fork-sources; after the commit it failed until all-sources.txt was added, which is the second commit.)

Not verified: ThreadSanitizer (does not run on this box); the render-thread safety is by design (same change-window as `createBusChannel`).

## Self-check

- Test fails reverted / passes with the fix: red2-test.log EXIT=8 (2 cases FAIL at DawProjectMixerRoleImportTest.cpp:72 and :91); green-test.log EXIT=0 (`ctest -R DawProject`, 4/4 passed). The red build used only base APIs, so the test built and failed on its behaviour assertions.
- Deterministic: no timers, sleeps or threads; it drives `Mixer::createBusChannel`, `dawProjectModelFromSong` and `applyDawProjectModel` synchronously with fixed channel counts.
- Complete: the only apply path is `applyDawProjectModel` (callers: the dawproject.import handler `ControlCommandsDawProject.cpp:539` and its redo closure `:550`); both go through the changed loop. Undo restores a snapshot via `restoreSession`, which is unchanged. Master (slot 0) is never made a bus.
- No collateral damage: an empty role leaves the strip untouched, so files without roles load as before; channels count, names, fader, mute and solo are unchanged; no limit added; no new command; the change-window write is not on the audio thread.
- Not ALREADY-FIXED / FALSE-POSITIVE: the verdict is FIXED.

## Other findings

- `tests/CMakeLists.txt` contains per-test name lists elsewhere (e.g. the `LMMS_TEST_NAME STREQUAL` blocks); the new test needed none of them.

Delegation: Haiku ran the three build/test passes (RED regen+build+ctest, GREEN build+ctest); the first RED attempt hit the configure guard and was rerun; I read the diff and logs, wrote the fix, test and report.
