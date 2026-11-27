FIXED

# cluster new-p16-40: same-named source channels collapse into one destination channel

new-p16-40: FIXED

## Decision: REAL

- `src/core/ControlProjectTransplantChannels.cpp:233-246` (`ChannelNeeds::noteFor`) records one `ChannelNeed` per
  source channel NUMBER (`m_seen[num]`), so two source channels both named "Twin" become two needs, each with its
  own description (volume, pan, `<hardwareio>`).
- `build()` resolves each need once (`resolved` vector, `settleChannel`, same file ~line 183-190) through
  `resolveNeed()` (~line 123). Before the fix, `resolveNeed` returned the first channel with a matching name,
  including a channel that the same build had just CREATED for the previous need. When the destination had no
  "Twin", need 0 created "Twin" from its description and need 1 then matched that new channel by name. The
  second track was routed to the first source channel's volume, pan and hardware routing, and need 1's
  description was never applied.
- Intended contract (file header comment lines 24-29 and `include/ControlProjectTransplant.h:62-66`): a channel
  that is ALREADY in this project under that name is reused as it is. Otherwise a channel is created *from the
  description*. Absorbing need 1 into need 0's freshly made channel breaks the "created from the description"
  half. The finding's suggested shape also says to keep explicit matches to existing destination channels.
- Every entry point goes through this one function: `project.import_tracks`, `project.paste_tracks` and
  `reference.copy_tracks` (`src/core/ControlCommandsImportTracks.cpp:162,262,279,292`) all call
  `transplant::buildAsOneStep` -> `build` -> `settleChannel` -> `resolveNeed`. The only caller of `resolveNeed`
  is `settleChannel`.

## Fix

`resolveNeed()` no longer answers a need by name with a channel whose id is in `created`, the channels this
build made for other needs. Each need resolves only once, so a channel in `created` always belongs to a
different need. A channel the project already had under that name is still reused by every need that names it,
unchanged. Redo calls the same `build()`, which clears `made->channels` first, so redo behaves the same way.
Doc comments are updated in the same file. No header change, no new command, and nothing on the audio thread:
this runs in the command handler on the main thread and adds only a `std::find` over a small vector. Old
projects load as before, because project loading does not use the transplant path.

## Regression test

`tests/src/core/ImportTrackIoTest.cpp`, `ImportTrackIoTest::sameNamedSourceChannelsStayApart`:
1. It saves a project with two channels named "Twin", at volume 0.5 and 0.25, and one instrument track on each.
2. It clears the song and runs `project.import_tracks`. It expects `created_channels` = 2, with each track on a
   channel at its own source volume.
3. It runs `control.undo` then `control.redo`. The redo must build the channels apart again.
4. It runs `control.undo`, adds an existing "Twin" channel at the default volume and imports again. Both tracks
   must reuse that existing channel as it is (volume 1.0), so the explicit-match half of the contract still holds.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-40.r1/logs)

Early iterations (test-1 .. test-7) used a plan-driven version of the test. It called `buildAsOneStep()`
directly, and its journal undo did not group the model-change checkpoints the way a command invocation does.
That version was replaced by the command-driven test above. Final proof runs:

- GREEN: `cmake --build build --target zene ImportTrackIoTest -j4 > logs/build-8.log 2>&1` -> EXIT=0;
  `cd build/tests && ctest -R ImportTrackIo --output-on-failure > logs/test-8.log 2>&1` -> EXIT=0 (100% tests passed out of 1)
- RED (fix reverted): `git diff -- src/core/ControlProjectTransplantChannels.cpp > logs/fix.patch && git apply -R logs/fix.patch` -> EXIT=0;
  build-9 -> EXIT=0; `ctest -R ImportTrackIo --output-on-failure > logs/test-9.log 2>&1` -> EXIT=8:
  `FAIL! : ImportTrackIoTest::sameNamedSourceChannelsStayApart() ... created_channels ... Actual 1, Expected 2, Loc ImportTrackIoTest.cpp(443)`
- GREEN again: `git apply logs/fix.patch` -> EXIT=0; build-10 -> EXIT=0; `ctest -R ImportTrackIo --output-on-failure > logs/test-10.log 2>&1` -> EXIT=0
- The other 9 functions in ImportTrackIoTest pass in test-8 and test-10. The ctest family `-R ImportTrackIo` has 1 test.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-3.log 2>&1` -> EXIT=0,
  with every row PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length). Result: PASS.

Registration: both changed files are existing fork files. The fork-sources gate passed and no list change was needed.
The test file stays at 500 lines.

Delegation: Haiku ran every build, ctest and gate run (three requests: the first RED run; GREEN/RED/GREEN plus
gates twice). I read the logs' FAIL/Totals lines myself before relying on them. Sonnet was unavailable this
session. I wrote the test and the fix myself; each was smaller than writing the request.

## Self-check

`submit_check.py <worktree> new-p16-40` -> EXIT=0, RESULT: PASS (logs/submit-1.log). Answers to its questions:

- **Fails without the fix, passes with it:** test-9 (fix reverted) EXIT=8, failing at
  ImportTrackIoTest.cpp(443) with `created_channels` 1 vs 2. test-8 and test-10 (fix applied) EXIT=0.
  The commands are listed above. The patch is logs/fix.patch.
- **Deterministic:** no timers, sleeps or threads. The test drives synchronous control commands
  (`mixer.add_channel`, `mixer.rename_channel`, `mixer.set_volume`, `track.set_mixer_channel`,
  `project.import_tracks`, `control.undo`, `control.redo`) with fixed values (volumes 0.5 and 0.25, name "Twin").
  It saves to a `QTemporaryDir` file and reads mixer state directly.
- **At the cause and complete:** the only caller of `resolveNeed` is `settleChannel`, called only from `build`.
  `build` runs from `buildAsOneStep` and its redo lambda, and those serve every transplant command
  (`ControlCommandsImportTracks.cpp:162,262,279,292`). The need side (`ChannelNeeds::noteFor`) already keyed needs
  by source channel number, so it needed no change. `describeLiveChannel` keys by number too. `dropUnservedChannels`
  and `deleteChannels` work on ids in `created`, which the fix only reads.
- **No collateral damage:** project load, save and the mixer loader do not use this path. The only behaviour
  change is for a need whose name matches a channel that THIS build created. The existing reuse cases still pass:
  `anImportKeepsItsChannelsAndTheirHardwareRouting`, `anImportIntoAnEmptyProjectCreatesBothChannels` (re-import
  creates 0 channels), `aPasteKeeps...`, and the new test's final step, where an existing "Twin" is reused by both
  needs. No limit or check was added. The data-structure change is nil, and nothing touches the audio thread.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable. The verdict is FIXED.

## Other findings

- A plan built with `control::transplant::buildAsOneStep()` outside a command invocation does not undo as one
  step through `ProjectJournal::undo()`. The volume and pan `setValue` calls in `applyDescription` push their own
  checkpoints after the action step. Command invocations group these, so users are not affected. Not changed here.
