FIXED

# Cluster new-p10-102: MIDI note channels are discarded during session conversion

## Verdict: REAL

- The model carries the channel: `src/core/DawProjectReadTracks.cpp:153` reads
  `channel` from `<Note>` (default 0), `src/core/DawProjectReadTracks.cpp:75-78`
  refuses a value outside the engine's 0..15 domain, and
  `src/core/DawProjectWrite.cpp:540` writes the model's own value back. So the
  model and the file both carry it.
- The SESSION cannot, and nothing said so. `addImportedNotes`
  (`src/core/DawProjectSession.cpp:245-249`) builds the engine `Note` from
  length, start, key and volume only; `include/Note.h:434-438` lists the note's
  members (key, volume, panning, length, pos) and there is no channel among
  them; a note's playback channel is its TRACK's
  (`src/core/NotePlayHandle.cpp:83`: `instrumentTrack->midiPort()->realOutputChannel()`).
  The export half writes `noteEntry.channel = 0` (`src/core/DawProjectSession.cpp:428`).
- The import reply reports `report.loss` (`src/core/ControlCommandsDawProject.cpp:568`,
  and `:464` for `dawproject.read`), and no counter covered the note channel, so
  a file whose notes are on channel 3 imported with a clean report - a silent
  drop in a module whose stated contract is that what it does not carry is
  counted (`src/core/DawProjectReadShared.h:30-34`, docs section 7).
- Preserving the value was rejected on evidence, not convenience: the engine has
  no per-note channel to preserve (`include/Note.h:434-438`,
  `src/core/NotePlayHandle.cpp:83`), and the finding allows "or report it as a
  loss if the engine cannot represent it". Moving the channel onto the track's
  MIDI output port would change how an imported track sounds and still cannot
  represent a clip whose notes use several channels - a design change needing
  context, not the smallest correct fix.
- The export half is NOT a defect: an engine note carries no channel, so
  `channel="0"` is the only value that can be written and no information is
  lost there. Only the import half dropped something.

## Fix (at the cause: the loss is now measured where the value is read)

- `include/DawProjectInterchange.h`: new `DawProjectLossReport::noteChannelsNotApplied`
  (JSON `note_channels_not_applied`), and loss item 12 in the module's LOSSY list.
- `src/core/DawProjectModel.cpp`: the counter is in `toJson()` and in the
  `clean()` list, so `dawproject.read` and `dawproject.import` both hand it to a
  client (both insert `report.loss.toJson()`); the convention's
  `stated_losses` text names it too.
- `src/core/DawProjectReadTracks.cpp`: `countUnappliedNoteChannel` increments it
  for an accepted note whose channel is not 0, called from `parseNoteElement`'s
  accepted branch (`:159-166`). A note outside 0..15 is still a whole-document
  refusal, so nothing is counted for a value that never reaches the session.
  `parseNoteElement`'s own complexity is unchanged: the branch lives in the new
  helper (CCN 2).
- `docs/DAWPROJECT-INTERCHANGE.md`: loss row 13 (the header's LOSSY list and the
  docs table are numbered independently; this is item 12 there and row 13 here).
- Unchanged: the model (the channel still round-trips through read/export), the
  apply path, the writer, the four command ids and their schemas (`loss` was
  already an object), undo, and the mixer path. No control command was added, so
  the ControlCommandsSnapshot canary does not move. Nothing on the audio thread:
  the counter is an int increment in the XML reader, on the control thread.

## Test

`DawProjectInterchangeRoundTripTest::noteChannelsAreReportedAsLoss` in
`tests/src/core/DawProjectInterchangeRoundTripTest.cpp` (deterministic; inline
XML and a container in the test's own `QTemporaryDir`; no clock, sleep, thread
or file outside it). It asserts, in one run:

- normal path: a document with notes on channels 3, 0 and 15 reads; the model
  still carries 3 and 15 (`:1799-1800`), so the model is not changed;
- the loss: `note_channels_not_applied` is 2, `clean()` is false, and the same
  number comes back from `dawproject.read` on a container holding that
  document - the key reaches a client;
- the session path: `applyDawProjectModel` still imports both clips and their
  notes on the track's channel - counting the loss does not turn the import into
  a refusal;
- the clean case: a document whose notes carry no channel reports 0 and a clean
  report;
- failure path: `channel="16"` is still refused with the channel named.

## Commands and results (logs in .../kads-new-p10-102.r1/logs/)

RED (the test first, no product change):
- `cmake --build build --target DawProjectInterchangeRoundTripTest -j4 > build-1-red.log 2>&1` -> `EXIT=0`.
- `cd build/tests && ctest -R DawProjectInterchangeRoundTripTest --output-on-failure > test-1-red.log 2>&1` -> `EXIT=8`:
  70 passed, 1 failed; `Actual (report.loss.toJson().value("note_channels_not_applied").toInt()): 0`,
  `Expected (2): 2`, at test line 1802.

GREEN:
- `cmake --build build --target zene DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest ProjectContainerTest -j4 > build-2-green.log 2>&1` -> `EXIT=0`.
- `cd build/tests && ctest -R DawProject --output-on-failure > test-2-green.log 2>&1` -> `EXIT=0`, 3 of 3 passed.
- `ctest -R ProjectContainerTest --output-on-failure > test-3-projectcontainer.log 2>&1` -> `EXIT=0`, 1 of 1 passed.

After the two later assertions were added to the same test (the `dawproject.read`
reply and the out-of-range refusal), the whole cycle was run again on the final
test file:
- `cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4 > build-8-green-final2.log 2>&1` -> `BUILD_EXIT=0`.
- `./DawProjectInterchangeRoundTripTest noteChannelsAreReportedAsLoss > test-12-green-final2.log 2>&1` -> `TEST_EXIT=0`, 3 passed.

4b, prove the test catches the bug (`fix.patch` = the three product files, not
the test and not the docs):
- `git diff -- include/DawProjectInterchange.h src/core/DawProjectModel.cpp src/core/DawProjectReadTracks.cpp > fix.patch` -> `DIFF_EXIT=0`.
- `git apply -R fix.patch` -> `REVERSE_EXIT=0` (`test-13-4b-sequence.log`).
- `cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4 > build-9-4b-reverted.log 2>&1` -> `BUILD_EXIT=0`
  (the test compiles in the reverted state, so the failure is behavioural).
- `./DawProjectInterchangeRoundTripTest noteChannelsAreReportedAsLoss > test-13-4b-reverted.log 2>&1` -> `TEST_EXIT=1`:
  `Actual ...: 0`, `Expected (2): 2`.
- `git apply fix.patch` -> `APPLY_EXIT=0` (`test-14-4b-restore.log`).
- `cmake --build build --target zene DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest ProjectContainerTest -j4 > build-10-4b-restored.log 2>&1` -> `BUILD_EXIT=0`.
- `./DawProjectInterchangeRoundTripTest noteChannelsAreReportedAsLoss > test-14-4b-restored.log 2>&1` -> `TEST_EXIT=0`, 3 passed.
- `ctest -R DawProject --output-on-failure > test-15-family-green.log 2>&1` -> `CTEST_EXIT=0`, 3 of 3 passed.
- `ctest -R ProjectContainerTest --output-on-failure > test-16-projectcontainer.log 2>&1` -> `CTEST_EXIT=0`, 1 of 1 passed.

Gates:
- `FEATURE_CHECK_LOG_DIR=.../logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1` -> `GATES_EXIT=0`.
- Re-run on the final diff: `gates-2.log` -> `GATES_EXIT=0`. Both tables: fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and file-length
  "no new item in your files". Full gate output is under `logs/feature-check/`.

## Test matrix (step 3)

- Normal path: notes on channels 3/0/15 read, counted 2, and import into the session with their keys.
- Failure path: `channel="16"` remains a refusal naming the channel (unchanged code,
  `src/core/DawProjectReadTracks.cpp:75-78`), and no count is made for a refused note.
- Exhaustion / reconfiguration: the counter is per note and per document; the test spans two clips,
  so a second `<Clips>` block is counted too. No new bound, allocation or buffer is introduced, so
  nothing can be exhausted; a 0-channel document stays clean.
- Audio thread: no change. The increment runs in `parseNoteElement`, reached from the control thread's
  `dawproject.read` / `dawproject.import`; it allocates nothing, locks nothing, logs nothing, and no
  render or play path calls the reader.
- Platforms: `int` field, `QJsonObject` key, one `if`; no Qt-6-only API, no POSIX call, no
  platform-specific path in the test (the container lives in the test's `QTemporaryDir`). The Qt 5.15
  and MSVC builds are REASONED, not run here: the change is a plain `int` field plus a `QJsonObject`
  insert, both Qt 5-era API, and this box ran only the GCC / Qt 6 build.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `BUILD_EXIT=0`, `TEST_EXIT=1` (`test-13-4b-reverted.log`, Actual 0 / Expected 2).
  Restored: `BUILD_EXIT=0`, `TEST_EXIT=0` (`test-14-4b-restored.log`), and the family
  `CTEST_EXIT=0` (`test-15-family-green.log`). The parent test also failed first without any
  product change: `EXIT=8` (`test-1-red.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses).** It parses fixed inline XML through `dawProjectModelFromXml`, writes one
  container into the test's `QTemporaryDir` and reads it through `dawproject.read`, then applies the
  parsed model with `applyDawProjectModel`. No clock, sleep, thread, wait or ordering assumption;
  every value asserted is a literal from the fixture.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent.** `parseNoteElement` is the only place a `DawProjectNote` enters the model
  from XML (only caller `parseNotes`, only caller `parseClips`); it counts in the accepted branch
  only. The three other places a channel could be lost were checked: `dawProjectModelFromXml`
  (keeps it, `:153`), `dawProjectXmlFromModel` (writes it, `DawProjectWrite.cpp:540`),
  `applyDawProjectModel` (cannot keep it - the engine has no field - which is what the count now
  records); the sibling loss `audioChannelsNotApplied` is shaped the same way in `toJson()` and
  `clean()`. No command, schema, undo step or GUI entry point changed; `loss` is already an object in
  all three result schemas, so the reply grows one key and nothing else.
- **No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it.** No limit or check was added;
  the only behavioural change is one counter. A document whose notes are all on channel 0 (every
  session this program writes) reports 0 and `clean()` stays true; a `channel="16"` document is
  refused exactly as before. Every case in `DawProjectInterchangeRoundTripTest`,
  `DawProjectDeflateImportTest`, `ControlDawProjectExportLoss` and `ProjectContainerTest` passes on
  the restored build, so the session round trip, the container and the export notice are unchanged.
  No `.mmp`/`.mmpz` loading code was touched.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** Not applicable - the verdict is FIXED; the evidence for REAL is above.
- Sibling commands: no `ControlCommands*` or `ControlReversibilityTable*` file was changed, so there
  is no sibling-command set to reconcile.
- Undo: `dawproject.import` records one structural step as before; the reply's `__transaction`
  payload now also carries the new loss key, which changes no depth, no class and no inverse.
- Realtime: the diff adds no code to a render, play or per-period path (see the matrix).
- Everything else here is copied from this session's logs. The one reasoned (not run) statement is
  the Qt 5.15 / MSVC portability line in the matrix; no other platform build was attempted.
  `feature_check.py` ran here twice with exit 0 (unlike the earlier new-p8-115 note, the gate
  baseline checkout was allowed this time).

## Other findings

- `dawproject.convention`'s `stated_losses` text (`src/core/DawProjectModel.cpp:495-509`) never
  named loss 12 from `docs/DAWPROJECT-INTERCHANGE.md` (`audioChannelsNotApplied`, added by cluster
  new-p8-115). I left that gap alone: it belongs to that cluster's text, and this fix only adds the
  note-channel sentence. A one-line follow-up there would close it.
