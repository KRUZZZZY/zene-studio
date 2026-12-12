FIXED

Cluster 5138: controller lane edits do not mirror to linked clips.

## Verdict evidence

REAL, and fixed. Before the fix:

- `src/tracks/MidiClip.cpp:498-504` (pre-fix): `MidiClip::setControllerPoints()`
  locked the instrument track, replaced one lane, unlocked, and emitted
  `dataChanged()` — with no mirror. The note entry points on the same class do
  mirror: `MidiClip::notesChanged()` (`src/tracks/MidiClip.cpp:194-198`) emits
  and then calls `ClipLinks::mirrorContent(this)` when `linkId() > 0`.
- Calling `mirrorContent()` alone would not have been enough:
  `ClipLinks::writeContent()` (`src/core/ClipLinks.cpp`, pre-fix lines 189-200)
  copied only the note list (`clearNotes()` + `addNote()` per note), never the
  controller lanes. Yet the lanes are already part of the content channel the
  group compares: `exportToXML` (`src/tracks/MidiClip.cpp:494-495`) writes the
  lanes as a `<controllers>` child of the clip element, and
  `ClipLinks::contentFingerprint()` serialises every child element of that
  export — so a lane-only divergence was reported by `clip.link_get_state` as
  `divergent` while no write path could ever repair it (`clip.link_sync` goes
  through the same `mirrorContent`).

## Fix (smallest at the cause, siblings kept consistent)

- `src/tracks/MidiClip.cpp` `setControllerPoints()`: after unlocking and
  emitting `dataChanged()`, call `ClipLinks::mirrorContent(this)` when linked —
  exactly the `notesChanged()` pattern. This is the single entry point behind
  `clip.controllers_set` (`src/core/ControlCommandsClipControllers.cpp:118`,
  the door the GUI lane editor drives), `clip.time_scale`'s
  `scaleControllers()` (`src/core/ControlCommandsClipArrange.cpp:158`), the
  arranger merge/trim/split builders in `src/gui/clips/MidiClipView.cpp`, and
  direct engine callers. Those builders either act on unlinked clips or hold a
  `ClipLinks::MirroringSuspension`, which `mirrorContent()` already honours, so
  their behaviour is unchanged; the load pass (`MidiClip::loadSettings`) swaps
  lanes directly under its suspension and is untouched.
- `include/MidiClip.h` + `src/tracks/MidiClip.cpp`: new
  `MidiClip::replaceControllerLanes(const MidiClipControllers&)`, which swaps
  the whole lane set under the instrument-track lock and emits `dataChanged()`
  without mirroring itself.
- `src/core/ClipLinks.cpp` `writeContent()`: after copying the notes, it now
  calls `member->replaceControllerLanes(source->controllers())`, so the mirror
  (and therefore `clip.link_create` adoption and `clip.link_sync` repair)
  writes the whole lane set in source lane order. Wholesale under one lock
  means the audio thread (which reads lanes under `tryLock` in
  `playClipControllers`) never sees a half-removed lane set.
- `src/core/LinkedClipEdits.cpp` `adoptTrimmedContent()`: the trim path's own
  manual peer copy had the same notes-only hole; it now also writes the
  trimmed (already cropped/rebased) lanes onto each peer, wholesale.
- Contract docs updated to match: `include/ClipLinks.h` (shared fields now
  list the controller lanes) and `docs/LINKED-CLIPS.md` §2 (a propagates row
  for controller-lane edits) and §6.2.
- No control command was added or changed; unlinked clips take the
  `linkId() > 0` guard and behave exactly as before.

## Regression test

`tests/src/core/ClipLinkTest.cpp`, three new slots (existing APIs only, so the
test builds against the pre-fix product for step 4b):

- `controllerLaneEditsAreSeenByTheOtherMember` — lane written on A seen by B,
  reverse direction seen by A without dropping the first lane, lane removal
  propagates, group reports no divergent member throughout.
- `aControllerLaneCommandUndoesTheWholeGroupInOneStep` — through
  `clip.controllers_set` (the GUI lane editor's door) on a linked clip; one
  `control.undo` restores both members to the previous lane, a second removes
  it on both.
- `trimmedControllerLanesAreSeenByTheOtherMember` — the
  `adoptTrimmedContent()` sibling: under a `MirroringSuspension`, the peer
  takes the trimmed lanes wholesale and loses a peer-only lane.

Helpers `laneOf()` / `laneEquals()` were added beside `midiClipOf()`.

## Commands and EXIT codes (copied from the run logs)

RED (test written first, no product change):

- `cmake --build build --target ClipLinkTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ClipLinkTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=8
  All three new slots failed with the expected messages, e.g.
  `ClipLinkTest::controllerLaneEditsAreSeenByTheOtherMember() 'laneEquals(peer, ...)' returned FALSE. (setControllerPoints wrote the source clip only: ...)`.

GREEN:

- `cmake --build build --target ClipLinkTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ClipLinkTest --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- Related family built: `cmake --build build --target ClipLinkPersistenceTest LinkedClipEditsTest LinkedClipGroupEditsTest MidiClipControllersLoadTest NoteEditingCommandsTest MidiClipLinkedEditTest MidiClipLinkedTransposeTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'ClipLink|LinkedClip|MidiClipLinked|NoteEditingCommands|MidiClipControllers' --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?` -> EXIT=0 (8/8 passed; the first run of this regex, test-3.log, EXIT=8 was only "Not Run" for the then-unbuilt binaries)
- `cmake --build build --target zene -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?` -> EXIT=0 (header changed: `include/MidiClip.h`)
- Unlinked controller-lane users: `cmake --build build --target InstrumentRoutingTest NotePlaybackTest -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?` -> EXIT=0; `ctest -R 'InstrumentRoutingTest|NotePlaybackTest' --output-on-failure > .../logs/test-5.log 2>&1; echo EXIT=$?` -> EXIT=0

Step 4b (proves the test catches the bug):

- `git diff -- include/MidiClip.h src/tracks/MidiClip.cpp src/core/ClipLinks.cpp src/core/LinkedClipEdits.cpp include/ClipLinks.h docs/LINKED-CLIPS.md > /home/kruzzzzy/.config/kads/zene/state/runs/5138.r1/logs/fix.patch && git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/5138.r1/logs/fix.patch; echo EXIT=$?` -> EXIT=0
- Rebuild `ClipLinkTest` (build-6-red.log) -> EXIT=0; `ctest -R ClipLinkTest --output-on-failure > .../logs/test-6-red.log 2>&1; echo EXIT=$?` -> EXIT=8 (fails without the fix)
- `git apply /home/kruzzzzy/.config/kads/zene/state/runs/5138.r1/logs/fix.patch; echo EXIT=$?` -> EXIT=0
- Rebuild `ClipLinkTest zene` (build-7-green.log) -> EXIT=0; `ctest -R ClipLinkTest --output-on-failure > .../logs/test-7-green.log 2>&1; echo EXIT=$?` -> EXIT=0 (passes with the fix)

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5138 > .../logs/gates-1.log 2>&1; echo EXIT=$?` -> EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS)

## Test matrix

- Normal path: direct `setControllerPoints` on a linked clip mirrors both
  directions; whole lane set survives (second lane does not drop the first).
- Failure path: without the mirror the peer keeps its old lane and the group
  fingerprint reports the peer divergent (RED log, test-1.log).
- Exhaustion/reconfiguration: empty points remove the lane on every member;
  the wholesale replace drops peer-only lanes (`trimmedControllerLanes...`
  asserts a peer-only CC1 lane is gone after adoption).
- Undo: one `control.undo` per `clip.controllers_set` takes the whole group
  back (source checkpoint in the handler + peer checkpoints from
  `mirrorContent`, merged by the registry as for note edits).
- Audio thread: no audio-thread code is touched. The new writes run on the
  UI/control thread under the instrument-track lock (`replaceControllerLanes`
  swaps the lane vector in one lock; the lane copy constructs lanes with
  `lastSent`/`lastTick` reset, per `MidiClipControllers.h`'s copy contract).
  No allocation, lock, wait or log was added to any per-period path; local
  TSan does not run on this box, so thread safety rests on the existing lock
  discipline (`InstrumentTrack::play` reads lanes under `tryLock`).
- Saved data: no serialisation change — lanes were already saved per clip;
  linked members now simply carry the same lanes their notes already
  shared. Old projects load exactly as before (`loadSettings` untouched,
  still suspended).

## Registration

`include/MidiClip.h` and `src/tracks/MidiClip.cpp` are inherited files: two
lines appended to `tests/upstream-modifications.txt` (same commit, file ends
with a newline). `src/core/ClipLinks.cpp`, `src/core/LinkedClipEdits.cpp`,
`include/ClipLinks.h` and the test file are fork-owned already. The
registration gate passes (feature_check above).

## Self-check

Answers to the completion check's ASK items
(`submit_check.py ... 5138`, logs/submit-1.log, EXIT=0, RESULT: PASS):

- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes).** Yes, proven in step 4b above: with `fix.patch`
  reverse-applied the rebuilt `ClipLinkTest` fails (ctest EXIT=8,
  logs/test-6-red.log); with it re-applied the same test passes (EXIT=0,
  logs/test-7-green.log). The first RED run before any product change was
  also EXIT=8 (logs/test-1.log).
- **The test is deterministic: no wall-clock timing, sleeps or races.**
  Yes. The slots drive `setControllerPoints` / `clip.controllers_set` /
  `adoptTrimmedContent` synchronously on the control thread and assert the
  peer's lane points immediately; there are no timers, sleeps, threads or
  playback, and the lane values are fixed literals. `note.randomize`-style
  seeds are not involved.
- **The fix is at the cause and complete: every caller and sibling checked.**
  `setControllerPoints` is the single lane write entry (callers checked:
  `clip.controllers_set`, `clip.time_scale`'s `scaleControllers`, the GUI
  merge/trim/split builders in `MidiClipView.cpp`, tests). The mirror it now
  calls was itself incomplete (notes-only `writeContent`), so
  `ClipLinks::writeContent` now writes the lane set too — which also repairs
  `clip.link_create` adoption and `clip.link_sync`. The one other manual
  peer-copy, `adoptTrimmedContent`, got the same wholesale lane write and has
  its own slot. Paths that must not mirror (load pass, trim/split clone
  building under `MirroringSuspension`, the unlinked destructive split) were
  checked and are unchanged because `mirrorContent` honours the suspension
  and the `linkId() > 0` guard; their suites pass (logs/test-4.log EXIT=0).
- **No collateral damage: old projects load as before; no new limit.**
  No serialisation byte changed — lanes were already written per clip
  (`MidiClip.cpp` export/load untouched) and members now simply carry the
  same lanes. No limit or check was added. Unlinked clips take the guard
  branch and are byte-for-byte the old behaviour; the unlinked
  controller-user suites pass (logs/test-5.log EXIT=0).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict
  is FIXED, with the pre-fix evidence at `src/tracks/MidiClip.cpp:498-504`
  and `src/core/ClipLinks.cpp` `writeContent` cited above.

First completion-check run: `python3 .../submit_check.py <worktree> 5138 >
logs/submit-1.log 2>&1; echo EXIT=$?` -> EXIT=0, all PASS with the five ASK
items above.

## Other findings

- `ClipLinks::contentFingerprint()` includes the `<controllers>` element
  because it serialises every child of the exported clip element; lane order
  is therefore significant to the fingerprint. The wholesale replace writes
  lanes in source order, so mirrored members compare equal, but a
  hand-edited or reordered lane set in a project file will read as divergent
  until `clip.link_sync` — the same stance the notes already take. Noted, not
  changed here.
