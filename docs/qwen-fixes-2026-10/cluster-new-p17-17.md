FIXED

# new-p17-17 - Pitch-split tracks may remain linked to the source clip

Finding: `src/core/ControlCommandsNoteMoves.cpp:99` (historical), `keyTrack()` - "the clone retains the source link ID, so the new single-pitch clip can diverge from its linked members; a later mirrored edit could overwrite the source or other copies". The line numbers moved; `keyTrack()` is at `src/core/ControlCommandsNoteMoves.cpp:96` in this tree.

## Verdict: REAL

The clone does inherit the link id, and the consequence is worse than the finding's
"may diverge": filtering the twin's notes mirrors the shrinking list back onto the
source and every peer, so the split itself destroys the shared content.

Evidence seen in this tree:

- `src/core/Clip.cpp:125` - `Clip`'s copy constructor carries `m_linkId`, and
  `Track::clone()` (`src/core/Track.cpp:642-652`) rebuilds the track through
  `saveState()`/`create()`, so the twin clip of `keyTrack()` starts as a member of
  the source's group. `Clip::saveClipEdits`/`loadClipEdits` persist and restore the
  `link` attribute (`src/core/Clip.cpp:487-489`, `:752-755`).
- `src/tracks/MidiClip.cpp:183-187` - `notesChanged()` calls
  `ClipLinks::mirrorContent(this)` whenever `linkId() > 0`; `addNote()` and both
  `removeNote()` overloads end in `notesChanged()` (`:207`, `:225`, `:245`, `:286`).
- `src/core/ClipLinks.cpp:204-267` - `mirrorContent()` writes the source member's
  note list onto every other member of the group.
- Measured by the new test before the fix (`logs/test-1-red.log`, `logs/test-3-red-without-fix.log`):
  after `note.split_by_pitch` on a linked clip,
  `FAIL!  : LinkedClipEditsTest::aPitchSplitDetachesItsCopiesAndLeavesTheGroupIntact()`
  `Actual (source->notes().size()): 0`, `Expected (std::size_t{3}): 3` at
  `tests/src/core/LinkedClipEditsTest.cpp(292)`.

`docs/LINKED-CLIPS.md` section 3 says a copy of a member is a member, with
`clip.link_make_unique` as the explicit detach; that is right for duplicates and
pastes, which keep the whole shared content. A pitch split is different: each new
track is a derived copy holding a SUBSET of one clip's notes, so it cannot stay in
the group - all members would be forced back to one list on the next mirror.

## Fix

`src/core/ControlCommandsNoteMoves.cpp:106-110`: `keyTrack()` detaches the kept twin with
`midi->setLinkId(0)` before it removes the notes of the other keys. The source group
is not modified (the twin was a transient extra member), the generated track is
unlinked, and the existing single undo step over the made track ids is unchanged.
No control command was added, and nothing new runs on the audio thread.

## Regression test

`tests/src/core/LinkedClipEditsTest.cpp:267-325`
(`aPitchSplitDetachesItsCopiesAndLeavesTheGroupIntact`): links two MIDI clips, gives
the source three notes across two keys (which the group shares), runs
`note.split_by_pitch`, and asserts the source and peer keep all three notes, the
group still has two members, every generated clip is unlinked and holds one key
only, all three notes are distributed once, and one `control.undo` restores the
track count and both members' notes.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-17.r1/logs`.
Builds were run in the worktree; `ctest` from `build/tests`.

| log | command | exit |
|---|---|---|
| build-1.log | `cmake --build build --target LinkedClipEditsTest -j4` (test added, no fix) | EXIT=0 |
| test-1-red.log | `ctest -R '^LinkedClipEditsTest$' --output-on-failure` | EXIT=8 (FAIL at LinkedClipEditsTest.cpp(292)) |
| build-2.log | `cmake --build build --target LinkedClipEditsTest -j4` (with fix) | EXIT=0 |
| test-2-green.log | `ctest -R '^LinkedClipEditsTest$' --output-on-failure` | EXIT=0 |
| fix.patch | `git diff -- src/core/ControlCommandsNoteMoves.cpp > .../logs/fix.patch` | DIFF_EXIT=0 |
| - | `git apply -R .../logs/fix.patch` | REVERT_EXIT=0 |
| build-3-reverted.log | `cmake --build build --target LinkedClipEditsTest -j4` | BUILD_EXIT=0 |
| test-3-red-without-fix.log | `ctest -R '^LinkedClipEditsTest$' --output-on-failure` | TEST_EXIT=8 |
| - | `git apply .../logs/fix.patch` | APPLY_EXIT=0 |
| build-4-reapplied.log | `cmake --build build --target LinkedClipEditsTest -j4` | BUILD_EXIT=0 |
| test-4-green-again.log | `ctest -R '^LinkedClipEditsTest$' --output-on-failure` | TEST_EXIT=0 |
| build-5-family.log | `cmake --build build -j4 --target ClipLinkTest ClipLinkPersistenceTest LinkedClipGroupEditsTest MidiClipLinkedEditTest NoteToolsTest` | EXIT=0 |
| test-5-family.log | `ctest -R '^(ClipLinkTest\|ClipLinkPersistenceTest\|LinkedClipEditsTest\|LinkedClipGroupEditsTest\|MidiClipLinkedEditTest\|NoteToolsTest)$' --output-on-failure` | EXIT=0 (6/6 passed) |

## Gate table

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -
unpiped exit code EXIT=0 (`logs/gate-1.log`):

```
feature-check kads-new-p17-17 (base 8e48d6bd3, 2 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace        exit 0
  PASS  no-tautology           exit 0
  PASS  doc-figures            exit 0
  PASS  complexity             no new item in your files
  PASS  file-length            no new item in your files
RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** FAIL: `TEST_EXIT=8` in `logs/test-3-red-without-fix.log` (and
  `EXIT=8` in the initial `logs/test-1-red.log`), with
  `Actual (source->notes().size()): 0 / Expected (std::size_t{3}): 3` at
  `tests/src/core/LinkedClipEditsTest.cpp(292)`. PASS: `TEST_EXIT=0` in
  `logs/test-4-green-again.log` (and `EXIT=0` in `logs/test-2-green.log`). The
  revert/re-apply of `logs/fix.patch` exited 0 both ways (`REVERT_EXIT=0`,
  `APPLY_EXIT=0`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It drives
  the synchronous control surface (`ControlRegistry::invoke`) on fixed note keys
  and tick positions (36/38 at ticks 0/24/48) and reads the engine back through
  clip ids; it waits on nothing and reads no clock. The link group is built by
  `clip.link_create`, not by timing-dependent edits.
- **The fix is at the cause and complete.** `keyTrack()` is the only place in the
  tree that clones a track and then filters the clone's notes; both its callers
  (the first run and the redo closure in `splitByPitch`, `ControlCommandsNoteMoves.cpp:138-149`)
  go through it. The detach uses the same primitive as `clip.link_remove`
  (`ControlCommandsClipLink.cpp:282-283`, `Clip::setLinkId(0)`). Siblings such as
  `note.move_to_track` edit the clip the caller named, so their mirroring is the
  intended write-through of `docs/LINKED-CLIPS.md` section 2 and is left alone.
- **No collateral damage.** Only the transient cloned twin is detached: the test
  asserts the source and peer keep all three notes and the group keeps two
  members. No save format changed (`link` is still written only for members,
  `src/core/Clip.cpp:487-489`), no limit or check was added, and old projects
  load exactly as before. The split is still one undo step (existing
  `addUndoStep` over the made track ids), and nothing new runs on the audio thread.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is
  FIXED, and the red runs above show the defect was present before the change.
- **Sibling commands in the changed command file.** I changed only `keyTrack()`
  (`ControlCommandsNoteMoves.cpp:96-115`), which `note.split_by_pitch` alone
  calls. `scale.detect` (`detectScale`, same file) is read-only over a clip's
  notes, and `transport.panic` (`panic`, same file) touches no clips at all;
  neither clones a track or filters a clone. The other listed commands -
  `scale.custom`, `scale.define`, `scale.from_detected_key`, `scale.get_state`,
  `scale.list`, `scale.root_set`, `scale.set`, `scale.snap_notes`,
  `transport.audition_start`, `transport.audition_stop`, `transport.get_state`,
  `transport.groove`, `transport.low_latency`, `transport.metronome_options` -
  are registered elsewhere and operate on the global scale, a live clip's notes,
  or transport state. Where they edit a live member's notes, mirroring is the
  intended write-through (`docs/LINKED-CLIPS.md` section 2); none has the
  derived-clone pattern this fix addresses, and none changed.



## Other findings

None fixed here. The sibling note tools edit the clip the caller named, so their
mirroring is the intended write-through of `docs/LINKED-CLIPS.md` section 2; only
`keyTrack()` edits a derived clone, which is why the detach is local to it.
