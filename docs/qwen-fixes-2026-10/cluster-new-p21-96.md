FIXED

# cluster new-p21-96: a transplanted track kept the source project's mixer-channel number

new-p21-96: FIXED

## Round 2: what the reviewer blocked on, and where it now stands

The blocking item: *a named source channel stored as a `<mixch>` element was not described by channel planning, so the
imported track fell back to Master instead of transplanting its channel* (`created_channels` 0 where 1 was expected).

That is now handled. The branch already carried `a5b5377aa6 qa-fix(new-p21-96): preserve named automated channel
routing`, which makes the plan and the clipboard read the element form; I verified it, added the missing
clipboard-side regression test, and re-ran everything in this session (logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-96.r2/logs`):

- `ImportTrackIoTest::anAutomatedSourceChannelWithANameIsTransplanted` - the reviewer's case: a named channel saved as
  an element is now created and the track lands on it (`created_channels` 1).
- `ImportTrackIoTest::anAutomatedSourceChannelIsNotKeptByItsNumber` - the round-1 case kept: an unnamed/unresolved
  channel still falls back to Master, never to the source's number.
- `ProjectToolsTest::aCopiedAutomatedChannelIsTransplantedOnPaste` (new this round) - the clipboard copy side:
  `copy_tracks`'s `noteLiveChannel` records the number and the description from the element form, and the paste puts
  the track on the channel of that name.

Reversing the product change reproduces exactly the reviewer's failure: `created_channels` actual 0, expected 1
(`test-6-red-import.log`). With the change restored the same test passes (`test-8-green-import.log`).

## Decision: REAL (the symptom is real; its cause sat one input form further in than the finding said)

The finding: `settleChannel` only overwrites `mixch` when the plan has a need for the track, so a track whose channel
is not transplanted keeps the source project's channel NUMBER and `Track::create` resolves it against the destination
mixer.

- The attribute form was already covered before this unit's work. `detach()` zeroes `mixch` on every copied element
  (`src/core/ControlCommandsImportTracks.cpp:93`) and runs on the copy before the plan is built - import at `:172-173`,
  paste at `:229-230`, and `chosen()` (`:151`) serves `reference.copy_tracks` too. With that one line removed, the
  attribute-form regression test lands on the destination channel with the source's number (round-1 log
  `.../new-p21-96.r1/logs/test-2-mutationA.log`, EXIT=8, Actual "Alpha"); with it, the test passes.
- The symptom is real in the other form a saved model takes: `AutomatableModel::saveSettings`
  (`src/core/AutomatableModel.cpp:249-282`) writes an automated model as an ELEMENT (`<mixch id=... value="N"/>`), and
  `AutomatableModel::loadSettings` (`:331`, the element branch at `:401`) reads that element BEFORE an attribute of the
  same name. `detach()` only rewrote the attribute and `channelSettingsOf` only looked for the attribute, so a copied
  track that carried its channel as an element kept the source NUMBER - the reported symptom, through a channel the
  finding did not name.

## Fix (all in `src/core/ControlProjectTransplantChannels.cpp`; no header change, no command, nothing on the audio thread)

- `channelSettingsOf()` (`:235`) returns the settings element when it holds the channel either as the attribute or as a
  `<mixch>` element, which is what "the element of a saved <track> that holds its 'mixch'"
  (`include/ControlProjectTransplant.h:81`) says it is.
- `channelNumberText()` (`:61`) reads a channel number in the form the loader prefers - the `<mixch>` element's
  `value`, else the attribute.
- `ChannelNeeds::noteFor()` (`:263-267`) uses it when planning an import (`'mixch'`), and `noteLiveChannel()`
  (`:254-258`) uses it for the clipboard (`'source-mixch'`), so both planning paths see the element form.
- `setChannelNumber()` (`:191`) writes a number in the form the settings element holds, and `settleChannel()`
  (`:201`) always decides the number: the resolved channel index, or 0 (the master) when the plan has no channel for
  the track - no need, a need index outside the plan, or a description that does not parse. One choke point: `build()`
  calls it for every document of every transplant (`buildAsOneStep` and its redo), which is how
  `project.import_tracks`, `project.paste_tracks` and `reference.copy_tracks` are all covered.

Author note, for an honest record: the element-form reads (`channelNumberText`, `noteLiveChannel`, `noteFor`) come from
the QA commit `a5b5377aa6` already on this branch; the settle/write half and the attribute-form guard are from
`1ecd51c066`. This round I verified both, added the clipboard test and the `id` attribute a real automated model's
element carries, and re-ran the proof.

## Regression tests (focused, all deterministic)

`tests/src/core/ImportTrackIoTest.cpp`:
- `anAutomatedSourceChannelWithANameIsTransplanted()` (`:576`) - the reviewer's case. Source channel 1 is named "Drums
  Bus"; the track's channel is saved as `<mixch id=1 value="1"/>`; this project has a channel 1 called "Alpha". The
  import must CREATE "Drums Bus" (`created_channels` 1) and put the track on it. RED before the element-form read
  (`Actual 0 / Expected 1`), GREEN after.
- `anAutomatedSourceChannelIsNotKeptByItsNumber()` (`:557`) - the element form with the channel UNNAMED: the track must
  land on Master, never on "Alpha". RED before the settle half (`Actual "Alpha" / Expected "Master"`), GREEN after.
- `anUndescribedSourceChannelLeavesItsTrackOnTheMaster()` (`:537`) - the attribute form of the same case, which
  `detach()` already handled; this is the guard the round-1 mutation proves (remove `detach()`'s zeroing and it lands
  on "Alpha").
- Helpers `projectAt`, `saveProjectAt`, `savedMixchOf`, `moveMixchToElement` (`:200-262`); `savedMixchOf` reads the
  saved file itself (not the product's `channelSettingsOf`), and `moveMixchToElement` writes the `id` a saved automated
  model carries - without that id the loader tries the element name as a plug-in name.

`tests/src/core/ProjectToolsTest.cpp`:
- `aCopiedAutomatedChannelIsTransplantedOnPaste()` (`:362`) - builds the clipboard document the way `copy_tracks` does
  (`noteLiveChannel` then `detach`) for a track whose channel is the element form, asserts the number and the
  description reached the clipboard, sets the clipboard and runs `project.paste_tracks`: the pasted track must land on
  the channel of that name ("Copied Bus"), not on Master. RED before the fix (`source-mixch` actual 0, expected 1),
  GREEN after.

Determinism: no timers, sleeps, threads or wall clock in any of them. They drive synchronous control commands
(`mixer.add_channel`, `mixer.rename_channel`, `project.import_tracks`, `project.paste_tracks`, `mixer.get_state`) with
fixed values, write to a `QTemporaryDir` and read back the XML they wrote.

## Test matrix

- Normal path: a named source channel is resolved by name or created, in both save forms - attribute form
  (`anImportKeepsItsChannels...`, `anImportIntoAnEmptyProjectCreatesBothChannels`, `aPasteKeepsItsChannels...`,
  `sameNamedSourceChannelsStayApart`) and element form (`anAutomatedSourceChannelWithANameIsTransplanted`,
  `aCopiedAutomatedChannelIsTransplantedOnPaste`).
- Failure path: the source channel is unnamed (`:557`), missing from the source `<mixer>` (round-1 log) or has no
  description: no channel is made and the track plays into the master.
- Exhaustion: a description that does not parse (`anUnparsableChannelDescriptionLeavesItsTrackOnTheMaster`): the need
  resolves to -1 and `settleChannel` writes 0 instead of leaving whatever the copy carried.
- Reconfiguration: undo/redo of one build (`anImportKeepsItsChannels...`, `sameNamedSourceChannelsStayApart`) - the
  redo re-runs `build()`, which re-decides every number the same way; the QA commit's read path is inside `build()`.
- Audio thread: nothing added. `settleChannel`, `noteFor` and `noteLiveChannel` run in the command handler on the main
  thread; the new code is DOM lookup and attribute writes, no lock, no logging, no signal, no render-thread object.
- Platforms: `QDomElement`, `QStringLiteral`, `QLatin1String`, `std::max` only (Qt 5.15/MSVC safe); the tests use
  `QClipboard`/`QMimeData`/`QTemporaryDir`, which the existing paste tests already use.

## Commands and EXIT codes, this session (logs in `.../new-p21-96.r2/logs`)

- State as received: `cmake --build build --target ImportTrackIoTest zene -j4 > build-1.log` -> BUILD_EXIT=0;
  `cd build/tests && ./ImportTrackIoTest > test-1-current.log` -> EXIT=0 (13 passed, incl. the reviewer's case).
- New clipboard test: `cmake --build build --target ProjectToolsTest -j4 > build-3.log` -> BUILD_EXIT=0;
  `./ProjectToolsTest > test-3-projecttools.log` -> EXIT=0 (20 passed). Then with the `id` attribute added to both
  test documents: `cmake --build build --target ImportTrackIoTest ProjectToolsTest -j4 > build-4.log` -> BUILD_EXIT=0;
  `./ImportTrackIoTest > test-4-import.log` -> IMPORT_EXIT=0 (13 passed); `./ProjectToolsTest > test-5-copy.log` ->
  COPY_EXIT=0 (20 passed); the spurious `plugin "mixch" wasn't found` warning is gone from both logs.
- 4b RED (the unit's product change reverted; the change spans `1ecd51c066` and `a5b5377aa6`, so the patch is taken
  from the branch base): `git diff 34b5e30a24 -- src/core/ControlProjectTransplantChannels.cpp > fix.patch` ->
  DIFF_EXIT=0 (87 lines); `git apply -R fix.patch` -> REVERT_EXIT=0; `cmake --build build --target ImportTrackIoTest
  ProjectToolsTest -j4 > build-5-red.log` -> BUILD_EXIT=0; `./ImportTrackIoTest > test-6-red-import.log` ->
  IMPORT_EXIT=2: `anAutomatedSourceChannelWithANameIsTransplanted()` `Actual (created_channels ...): 0 / Expected: 1`
  at ImportTrackIoTest.cpp(588), `anAutomatedSourceChannelIsNotKeptByItsNumber()` `Actual "Alpha" / Expected "Master"`
  at (573), `Totals: 11 passed, 2 failed`; `./ProjectToolsTest > test-7-red-copy.log` -> COPY_EXIT=1:
  `aCopiedAutomatedChannelIsTransplantedOnPaste()` `Actual (source-mixch): 0 / Expected (bus): 1` at
  ProjectToolsTest.cpp(385), `Totals: 19 passed, 1 failed`.
- 4b GREEN: `git apply fix.patch` -> APPLY_EXIT=0; `cmake --build build --target ImportTrackIoTest ProjectToolsTest
  zene -j4 > build-6-green.log` -> BUILD_EXIT=0; `./ImportTrackIoTest > test-8-green-import.log` -> IMPORT_EXIT=0
  (13 passed); `./ProjectToolsTest > test-9-green-copy.log` -> COPY_EXIT=0 (20 passed);
  `ctest -R 'ImportTrackIo|ProjectTools' --output-on-failure > test-10-ctest.log` -> CTEST_EXIT=0 (2/2 passed).
- Family: `cmake --build build --target ArrangingSpacerReferenceTest -j4 > build-7-family.log` -> BUILD_EXIT=0;
  `ctest -R 'ImportTrackIo|ProjectTools|ArrangingSpacerReference' --output-on-failure > test-11-family.log` ->
  EXIT=0 (3/3 passed).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1` ->
  EXIT=0, every row PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity "no new item in your files", file-length "no new item in your files"). Result: PASS.

Registration: all changed files already exist and are listed (`src/core/ControlProjectTransplantChannels.cpp`,
`tests/src/core/ImportTrackIoTest.cpp`, `tests/src/core/ProjectToolsTest.cpp` in tests/fork-sources.txt and
tests/all-sources.txt); the fork-sources and all-sources-reproduce gates pass. `ImportTrackIoTest.cpp` sits at 498 of
the 500 code-line ratchet, `ProjectToolsTest.cpp` at 437 - that is why the clipboard case lives in the latter.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED `test-6-red-import.log`
  IMPORT_EXIT=2 and `test-7-red-copy.log` COPY_EXIT=1, both quoted above; GREEN `test-8-green-import.log`
  IMPORT_EXIT=0 and `test-9-green-copy.log` COPY_EXIT=0. The patch is `fix.patch`, applied and reverted with the EXIT
  codes listed.
- **The test is deterministic.** No wall clock, sleeps, threads or timers; synchronous control commands, fixed values
  ("Drums Bus" channel 1, "Alpha" channel 1, "Copied Bus", "Lead"), a `QTemporaryDir` project file written and read
  back, and a clipboard document built in the test.
- **The fix is at the cause and complete.** The cause is that a saved channel number can be an element while the
  transplant only knew the attribute. Both forms are now read (`channelNumberText`), discovered
  (`channelSettingsOf`), written (`setChannelNumber`) and cleared (`settleChannel`) at the single choke point every
  transplant path goes through: `buildAsOneStep` -> `build` -> `settleChannel` (reached from
  `ControlCommandsImportTracks.cpp:162,262,279,292`; the redo lambda calls the same `build`). Callers and siblings
  checked: the import plan (`noteFor('mixch')`), the clipboard copy (`noteLiveChannel`), the clipboard plan
  (`noteFor('source-mixch')`), `describeLiveChannel` (unchanged), `detach()` (unchanged; it stays the attribute-form
  guard and both places write 0), `dropUnservedChannels` (reads the live model, unaffected). Command siblings:
  `project.import_tracks`, `project.paste_tracks`, `reference.copy_tracks` - all share this code and none needed a
  change of its own.
- **No collateral damage.** Old projects load exactly as before: the loader (`Mixer::loadSettings`, `Track::create` ->
  `AutomatableModel::loadSettings`) is untouched, and a project whose channel number is an attribute or an element
  reads the same. The transplant writes a resolved index or 0 where it used to write nothing; nothing new is rejected
  because no limit or check was added. The full `ImportTrackIoTest` (13) and `ProjectToolsTest` (20) suites pass,
  including the pasted/imported channel, routing, id and folder cases.
- **Realtime, undo and commands.** No new command (the ControlCommandsSnapshot canary is untouched), no audio-thread
  code, and the transplant still records one undo step (`buildAsOneStep`); the tests exercise its undo/redo.
- **The report's own verdict item:** FIXED, so the ALREADY-FIXED / FALSE-POSITIVE evidence item does not apply; the
  REAL decision is backed by the file:line evidence above and by the RED runs.
- **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-96`
  -> see `submit-1.log` (EXIT=0, RESULT: PASS - submit). The proof manifest is `logs/proof.json`.

- **Working tree.** `git status --porcelain` is empty at the start of this round and after the commit: nothing
  untracked is left behind (the `Testing/` directory from the round-1 note is not present; ctest logs stay inside
  `build/tests`).

## Other findings

- `ArrangingCatchUpTest` fails in this sandbox for two environment reasons seen in the round-1 run on this branch
  (`.../new-p21-96.r1/logs/test-14-family.log`): its template cannot be written because `/home/kruzzzzy/.cache` is a
  read-only filesystem here, and `tripleoscillator` is absent because LMMS_PLUGIN_DIR is deliberately unset. Its
  source has no reference to the transplant (`import_tracks`, `paste_tracks`, `copy_tracks`, `transplant`: 0
  occurrences). Not re-run this round.
- A track whose channel is saved as an element is transplanted only when the source channel can be described (named
  and present in the source `<mixer>`); otherwise the documented fallback applies (master), as the tests pin down.
