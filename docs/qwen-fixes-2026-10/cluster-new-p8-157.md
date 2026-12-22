FIXED

# new-p8-157: A non-default swing grid is not saved when swing is zero

## Verdict evidence

REAL. `include/MidiPlayback.h:80` was `shouldPersist() { return swing() > 0.f; }` while
`src/core/MidiPlayback.cpp:54-64` `setSwing()` stores any valid grid (8th = 24) even at zero swing, and
`src/core/MidiPlayback.cpp:123` `save()` already writes the `grid` attribute when non-default and
`load()` (`MidiPlayback.cpp:127-131`) reads it. Only the persist gate dropped it: choosing the 8th-note
grid at swing 0, saving, reopening and enabling swing used the default 16th grid.

Fix (`include/MidiPlayback.h:80`):
`return swing() > 0.f || swingGrid() != DefaultSwingGrid;`

Siblings checked: `save()` writes `grid` only when non-default (unchanged); `load()` handles a missing
`grid` attribute as the default (old projects/profiles unchanged); `clear()` resets swing and grid
together so cleared state does not persist (asserted in the test). Default projects (swing 0, grid 12)
still do not persist, so they re-save byte-identically. No audio-thread, undo or command change:
`shouldPersist()` is queried on the save path only; two atomic relaxed loads, no allocation.

## Regression test

`NotePlaybackTest::nonDefaultSwingGridPersistsAtZeroSwing`
(`tests/src/core/NotePlaybackTest.cpp` declaration; `tests/src/core/NotePlaybackTestParts2.h` body):
default state does not persist; zero swing + 8th grid persists and round-trips through
`save()`/`load()` keeping grid 24; positive swing on the default grid persists; `clear()` stops persisting.
No timing/sleeps/threads.

## Commands (EXIT codes copied from logs)

- RED build: `cmake --build build --target NotePlaybackTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- RED test: `ctest -R '^NotePlaybackTest$' --output-on-failure > .../logs/test-red-1.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=8
  `FAIL! : NotePlaybackTest::nonDefaultSwingGridPersistsAtZeroSwing() 'playback.shouldPersist()' returned FALSE. (8th-note grid at zero swing must persist)`
- GREEN build: `cmake --build build --target NotePlaybackTest zene -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- GREEN test: `ctest -R '^NotePlaybackTest$' --output-on-failure > .../logs/test-green-1.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=0
- 4b revert: `git diff -- include/MidiPlayback.h > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo REVERT_EXIT=$?` -> REVERT_EXIT=0; rebuild EXIT=0 (`logs/build-red2.log`); test EXIT=8 (`logs/test-red2.log`, same FAIL line) -> test catches the bug.
- 4b restore: `git apply .../logs/fix.patch; echo APPLY_EXIT=$?` -> APPLY_EXIT=0; rebuild `NotePlaybackTest zene` EXIT=0 (`logs/build-green2.log`); test EXIT=0 (`logs/test-green2.log`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-157 > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` -> EXIT=0, RESULT: PASS (all 8 gates PASS).
- Completion: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-157 new-p8-157` -> see Self-check below.

## Self-check

- Completion check (`logs/submit-check-1.log`, EXIT=0): PASS commits on the branch; PASS working tree
  clean; PASS this report; PASS tests added or changed; PASS gates (feature_check.py). RESULT: PASS.
- Regression fails without the fix and passes with it: yes. Reverted (`git apply -R fix.patch`,
  REVERT_EXIT=0, rebuild EXIT=0): EXIT=8, `FAIL! NotePlaybackTest::nonDefaultSwingGridPersistsAtZeroSwing()
  'playback.shouldPersist()' returned FALSE`. Restored (`git apply`, APPLY_EXIT=0, rebuild EXIT=0):
  EXIT=0 (`logs/test-red2.log`, `logs/test-green2.log`). First RED before the fix also EXIT=8
  (`logs/test-red-1.log`).
- Deterministic: yes. The test calls `setSwing()`/`shouldPersist()`/`save()`/`load()` directly with
  injected values (0.f/0.25f, grid 12/24); no clock, sleep, thread or audio device.
- Fix at the cause, callers and siblings: `shouldPersist()` consumers are the ProjectSection save path;
  `save()` (`MidiPlayback.cpp:123`) already writes `grid` when non-default, `load()` (`:127-131`) reads it,
  `clear()` (`MidiPlayback.h:83`) resets both fields, and `setSwing()` (`MidiPlayback.cpp:54-64`) is the
  single writer used by the `transport.groove` command (`ControlCommandsNotePlayback.cpp:266-268`).
  Only the gate was wrong; no other path needed changing.
- No collateral damage: default state (swing 0, grid 12) still does not persist, so default projects
  re-save byte-identically; projects without `<midi-playback>` or without a `grid` attribute load the
  defaults exactly as before (`MidiPlayback.cpp:129-130`). No new limit or check added. No audio-thread,
  undo or command change.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable; verdict is FIXED (RED above).

## Other findings

None.
