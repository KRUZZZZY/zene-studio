FIXED

# cluster new-p21-96: a transplanted track kept the source project's mixer-channel number

new-p21-96: FIXED

## Decision: REAL (the symptom is real; its cause was one input form further in than the finding said)

The finding: `settleChannel` only overwrites `mixch` when the plan has a need for the track, so a track whose channel
is not transplanted keeps the source project's channel NUMBER and `Track::create` resolves it against the destination
mixer.

What holds and what does not, on this branch:

- The attribute form was already covered. `detach()` zeroes `mixch` on every copied element
  (`src/core/ControlCommandsImportTracks.cpp:93`) and runs on the copy before the plan is built - import at
  `:172-173`, paste at `:229-230`, and `chosen()` (`:151`) serves `reference.copy_tracks` too. So when
  `ChannelNeeds::noteFor` returns -1 the document already says `mixch="0"` (the master) and the finding's stated
  mechanism does not fire. Proved by mutation: with that one line removed, the attribute-form regression tests land on
  the destination channel with the source's number (`test-2-mutationA.log`, EXIT=8, Actual "Alpha"), and with the line
  present they pass (`test-1.log`, EXIT=0). The line has been there since the transplant feature was written
  (`git log -S 'mixch"), 0'` -> commit 65ef9cf4d8, before Q050-027).
- The symptom is real in the other form a saved model takes. `AutomatableModel::saveSettings`
  (`src/core/AutomatableModel.cpp:249-282`) writes an automated model as an ELEMENT (`<mixch value="N"/>`), not an
  attribute, and `AutomatableModel::loadSettings` (`:331`, the element branch at `:401`) reads that element BEFORE the attribute. `detach()`
  only rewrites the attribute, `channelSettingsOf` only looked for the attribute, so a copied track that carries its
  channel as an element kept the source NUMBER - exactly the reported symptom. Reproduced:
  `test-5-probe.log` -> `PROBE child-node mixch: ok=1 created=0 channel=Alpha` (destination channel 1, source number 1).

## Fix

All in `src/core/ControlProjectTransplantChannels.cpp` (no header change, no new command, no new allocation):

- `channelSettingsOf()` (`:229`) now also returns the settings element when it holds the channel as a `<mixch>`
  element, which is what "the element of a saved <track> that holds its 'mixch'" (include/ControlProjectTransplant.h:81)
  says it is.
- New `setChannelNumber()` (`:185`) writes a number in the form the settings element holds it - the `<mixch>` element
  when there is one (it wins in the loader), else the attribute.
- `settleChannel()` (`:195`) always decides the number now: the resolved channel index when the plan has a need, and 0
  (the master) when it has none - no need, a need index outside the plan, or a description that does not resolve. That
  is one choke point: `build()` calls it for every document of every transplant (`buildAsOneStep` and its redo), so
  `project.import_tracks`, `project.paste_tracks` and `reference.copy_tracks` are all covered.

`detach()` is unchanged: it stays the belt-and-braces for the attribute form, and the two agree (both write 0).

## Regression test

`tests/src/core/ImportTrackIoTest.cpp`:

- `anAutomatedSourceChannelIsNotKeptByItsNumber()` (`:555`) - the regression. Saves a project whose "Drums" track
  plays into channel 1 ("Drums Bus"), rewrites the file so that channel has no name and the track's channel is saved as
  `<mixch value="1"/>` (what an automated model is written as), asserts the file still names channel 1, gives this
  project a channel 1 called "Alpha", then runs `project.import_tracks` and requires the track on "Master" with no
  channel created.
- `anUndescribedSourceChannelLeavesItsTrackOnTheMaster()` (`:535`) - the attribute form of the same case, which
  `detach()` already handled: it fails under the mutation above, so the invariant is pinned from both sides.
- Helpers `projectAt`, `saveProjectAt`, `savedMixchOf` (`:221`), `moveMixchToElement` (`:243`); `savedMixchOf` reads
  the saved file itself (not the product's `channelSettingsOf`), so the test cannot pass by sharing the bug.

Determinism: no timers, sleeps, threads or wall clock. The test drives synchronous control commands
(`mixer.add_channel`, `mixer.rename_channel`, `project.import_tracks`, `mixer.get_state`) with fixed values, saves to a
`QTemporaryDir` and reads back the XML it wrote. The only seam is the saved project file.

## Test matrix

- Normal path: a named source channel is resolved by name or created (existing `anImportKeepsItsChannels...`,
  `anImportIntoAnEmptyProjectCreatesBothChannels`, `aPasteKeepsItsChannels...`, `sameNamedSourceChannelsStayApart`).
- Failure path: the source channel is unnamed (`:535`) or saved as an element (`:555`): no channel, track on the master.
- Exhaustion: a description that does not parse (`anUnparsableChannelDescriptionLeavesItsTrackOnTheMaster`): the need
  resolves to -1 and `settleChannel` now writes 0 instead of leaving whatever the copy carried.
- Reconfiguration: the undo/redo of one build (`anImportKeepsItsChannels...`, `sameNamedSourceChannelsStayApart`) -
  the redo re-runs `build()`, which clears and re-decides every number the same way.
- Audio thread: nothing added there. `settleChannel` runs in the command handler on the main thread; the new code is a
  `QDomElement` lookup and an attribute write, no allocation beyond Qt's own node work that the function already did,
  no lock, no logging, no signal.
- Platforms: `QDomElement`, `QStringLiteral`, `std::max` only (Qt 5.15/MSVC safe); the test uses no Qt-6-only API.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-96.r1/logs)

- Reproduction before any product change: `cmake --build build --target ImportTrackIoTest -j4 > logs/build-1.log 2>&1`
  -> EXIT=0; `cd build/tests && ctest -R ImportTrackIo --output-on-failure > logs/test-1.log 2>&1` -> EXIT=0 (the
  attribute-form cases already passed: this is why the finding's stated mechanism was checked by mutation).
- Mutation (temporary, reverted): `detach()`'s `mixch` zeroing commented out -> `logs/build-2-mutationA.log`
  BUILD_EXIT=0; `ctest -R ImportTrackIo ... > logs/test-2-mutationA.log` -> EXIT=8, both cases
  `Actual (channelOf("Drums")): "Alpha"` / `Expected: "Master"`. Product file restored (`git status` shows no diff).
- Element-form probe: `./ImportTrackIoTest probeChildNodeMixchForm > logs/test-5-probe.log` -> EXIT=0 with
  `PROBE child-node mixch: ok=1 created=0 channel=Alpha` (the defect, before the fix).
- GREEN with the fix: `cmake --build build --target ImportTrackIoTest zene -j4 > logs/build-6.log 2>&1` -> BUILD_EXIT=0;
  `./ImportTrackIoTest > logs/test-8-functions.log` -> EXIT=0, `Totals: 12 passed, 0 failed`.
- 4b, RED: `git diff -- src/core/ControlProjectTransplantChannels.cpp > logs/fix.patch` -> DIFF_EXIT=0;
  `git apply -R logs/fix.patch` -> REVERT_EXIT=0; `cmake --build build --target ImportTrackIoTest -j4 >
  logs/build-8-red.log` -> BUILD_EXIT=0; `./ImportTrackIoTest > logs/test-10-red.log` -> EXIT=1:
  `FAIL! anAutomatedSourceChannelIsNotKeptByItsNumber() Actual (channelOf("Drums")): "Alpha" Expected: "Master"
  Loc: [ImportTrackIoTest.cpp(571)]`, `Totals: 11 passed, 1 failed`.
- 4b, GREEN again: `git apply logs/fix.patch` -> APPLY_EXIT=0; `cmake --build build --target ImportTrackIoTest zene -j4
  > logs/build-9-green.log` -> BUILD_EXIT=0; `./ImportTrackIoTest > logs/test-11-green.log` -> EXIT=0 (12 passed);
  `ctest -R ImportTrackIo --output-on-failure > logs/test-12-ctest.log` -> CTEST_EXIT=0 (1/1 passed).
- Family: `cmake --build build --target ProjectToolsTest ArrangingCatchUpTest ArrangingSpacerReferenceTest -j4 >
  logs/build-10-family.log` -> BUILD_EXIT=0; `ctest -R 'ImportTrackIo|ProjectTools|Arranging' --output-on-failure >
  logs/test-14-family.log` -> EXIT=8: ProjectToolsTest, ImportTrackIoTest and ArrangingSpacerReferenceTest PASS;
  ArrangingCatchUpTest fails for two environment reasons, see Other findings. Its source has no reference to the
  transplant (`import_tracks`, `paste_tracks`, `copy_tracks`, `transplant`: 0 occurrences).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1`
  -> EXIT=0, every row PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files").
  Result: PASS.

Registration: both changed files already exist and are listed - `src/core/ControlProjectTransplantChannels.cpp` in
tests/fork-sources.txt and tests/all-sources.txt, `tests/src/core/ImportTrackIoTest.cpp` likewise - and the
fork-sources and all-sources-reproduce gates pass. `tests/src/core/ImportTrackIoTest.cpp` stays under the file-length
ratchet (feature_check: "no new item in your files").

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED
  `logs/test-10-red.log` EXIT=1 (Actual "Alpha", Expected "Master", ImportTrackIoTest.cpp(571)); GREEN
  `logs/test-11-green.log` EXIT=0 (12 passed). The patch is `logs/fix.patch`, applied and reverted with the EXIT codes
  above.
- **The test is deterministic.** No wall clock, sleeps, threads or timers: synchronous control commands, fixed values
  ("Drums Bus" channel 1, "Alpha" channel 1, "Drums" track), a `QTemporaryDir` project file written and read back.
- **The fix is at the cause and complete.** The cause is that the transplant only knew the attribute form of a saved
  channel while the loader prefers the element form. Both forms are now read/discovered (`channelSettingsOf`), written
  (`setChannelNumber`) and cleared (`settleChannel`) at the single choke point every transplant path goes through:
  `buildAsOneStep` -> `build` -> `settleChannel` (`ControlCommandsImportTracks.cpp:162,262,279,292` reach
  `buildAsOneStep`; the redo lambda calls the same `build`). The siblings checked: the paste path's `noteLiveChannel`
  and `noteFor` (its `source-mixch` is an attribute this code writes itself, and an element-form track now falls back
  to the master instead of keeping a number), `describeLiveChannel` (unchanged), `detach()` (unchanged; it stays the
  attribute-form guard and both places write 0), and `dropUnservedChannels` (reads the live model, unaffected).
  Command siblings: `project.import_tracks`, `project.paste_tracks`, `reference.copy_tracks` - all three were already
  consistent and share this code; none was changed and none needed to be.
- **No collateral damage.** Old projects load exactly as before: the project loader (`Mixer::loadSettings`,
  `Track::create` -> `AutomatableModel::loadSettings`) is untouched. The transplant only writes a number it would have
  written before for the attribute form; for the element form it now writes the resolved index or 0 instead of leaving
  the source's number. No limit or check was added, so no caller can be rejected. The existing eight functions of
  `ImportTrackIoTest` that cover named, missing, unparsable, undo/redo and pasted channels all still pass. Document
  shape only changes where a number was wrong before (an element-form copy gets `value="0"`).
- **Limit of the fix (stated, not fixed).** A track whose channel is saved as an element is not *transplanted* by name:
  `noteFor` still reads the attribute only, so such a track falls back to the master even when its source channel is
  named. That is the documented fallback for a channel the copy does not describe
  (`ControlCommandsImportTracks.cpp:28-29`); teaching the need side to read the element form would be new capability,
  not this bug.

- **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
  new-p21-96 > logs/submit-1.log 2>&1` -> EXIT=0, `RESULT: PASS - submit` (commits on the branch, working tree clean,
  report, tests added, gates: all PASS). The proof manifest is `logs/proof.json`, naming commit 1ecd51c06.
- **The ALREADY-FIXED / FALSE-POSITIVE item does not apply:** the verdict is FIXED. The evidence for the REAL decision
  is in the Decision section (file:line), with the mutation run (`logs/test-2-mutationA.log`) and the pre-fix probe
  (`logs/test-5-probe.log`) behind it.

## Other findings

- `ArrangingCatchUpTest` fails in this sandbox, unrelated to this change:
  `newDocumentsCarryTheirTypesTemplate()` - "the mastering template could not be written to
  /home/kruzzzzy/.cache/ArrangingCatchUpTest/document-templates/mastering.mpt" (`/home/kruzzzzy/.cache` is a read-only
  filesystem here: `touch` -> "Read-only file system"); `queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie()` -
  `tripleoscillator` "wasn't found" because LMMS_PLUGIN_DIR is deliberately unset in this session. Its source does not
  mention the transplant code at all.
- A memo comment for the next reader: `ChannelNeeds::noteFor`'s element-form blind spot (above) is the one remaining
  asymmetry in this file; it only costs a lost route, never a wrong channel, since `settleChannel` now always writes.
