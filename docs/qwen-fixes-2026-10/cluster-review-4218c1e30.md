ALREADY-FIXED

# cluster review-4218c1e30: clearing a linked transformation clone erases the original's notes

review-4218c1e30: ALREADY-FIXED

## The finding

`MidiClipView::clearNotesOutOfBounds` (the arranger's trim) and `MidiClipView::destructiveSplitClip`
clone a linked clip, then clear the clone before they read the original's notes. The clone keeps the
`linkId` (`src/core/Clip.cpp:117`, `m_linkId(other.m_linkId)`) and joins the track. Its
`clearNotes()` therefore mirrored an empty note list onto the original and the original's peers.

## Why it is already fixed on this branch

The mechanism is real: `MidiClip::clearNotes()` calls `notesChanged()` (`src/tracks/MidiClip.cpp:274-287`),
and `notesChanged()` calls `ClipLinks::mirrorContent(this)` for a linked clip (`src/tracks/MidiClip.cpp:183-187`).
`mirrorContent` does nothing while `g_suspendDepth > 0` (`src/core/ClipLinks.cpp:64`, `:213-219`).

Both transformation paths now build their clones with mirroring suspended:

- Trim: `src/gui/clips/MidiClipView.cpp:485` declares `ClipLinks::MirroringSuspension noMirroring;`
  before `m_clip->clone()` / `newClip->clearNotes()` (`:486-487`). The intended group-wide trim then
  happens explicitly through `ClipLinks::adoptTrimmedContent(newClip)` (`:517`,
  `src/core/LinkedClipEdits.cpp:55-72`), which writes each peer directly. The suspension does not
  block that write.
- Split: `src/gui/clips/MidiClipView.cpp:1022` sends a linked clip to `ClipView::splitClip(pos)`
  (`src/gui/clips/ClipView.cpp:1599-1625`). That split clones and changes only length, position and
  offset; it never clears notes. The unlinked destructive path is also wrapped in
  `MirroringSuspension` (`src/gui/clips/MidiClipView.cpp:1030`).
- Explicit clears outside these transformations still mirror. `notesChanged()` is unchanged, and the
  suspension is scoped (RAII, `include/ClipLinks.h:150-157`), so the intended bulk-clear mirroring is kept.

Commits on this branch (each checked with `git merge-base --is-ancestor <c> HEAD`):
- `64e8de296d` fix(rework 4218c1e30): the arranger's trim of a linked MIDI clip emptied its group
- `2e2ab6953a` fix(decision): a trim or split of a linked MIDI clip applies to every member of its group
- `012ab32853` test(new-p23-138): guard that a trimmed linked clip keeps its own notes

## Regression coverage (exists; proven this session)

`tests/src/gui/MidiClipLinkedEditTest.cpp` drives the real song editor UI with linked peers:
- `aTrimOfALinkedClipKeepsItsNotesAndItsPeersNotes` (line 183, through `MidiClipView::bulkClearNotesOutOfBounds`)
- `aTrimOfLinkedContentIsTheGroupsContent` (line 218)
- `aHeadTrimmedLinkedClipLeavesThePeerWindowAlone` (line 317)
- `theKnifeCutsOnlyTheSelectedInstanceAndKeepsBothPiecesLinked` (line 356, a knife split of a linked
  clip through mouse events, checking that both pieces keep both notes)

Proof that the test catches the bug: the guard line was temporarily removed
(`guard-removal.patch`, which removes only `MidiClipView.cpp:485`), then restored.

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/review-4218c1e30.r1/logs`

| Step | Command | EXIT |
|---|---|---|
| green build | `cmake --build build --target zene MidiClipLinkedEditTest -j4 > logs/01-build-green.log 2>&1` | 0 |
| green test | `cd build/tests && ctest -R MidiClipLinkedEditTest --output-on-failure > logs/02-test-green.log 2>&1` | 0 (1/1 passed) |
| remove guard | delete `MidiClipView.cpp:485`; `git diff -- src/gui/clips/MidiClipView.cpp > logs/guard-removal.patch` | n/a |
| red build | `cmake --build build --target zene MidiClipLinkedEditTest -j4 > logs/03-build-red.log 2>&1` | 0 |
| red test | `ctest -R MidiClipLinkedEditTest --output-on-failure > logs/04-test-red.log 2>&1` | 8 |
| restore | `git apply -R logs/guard-removal.patch` | 0 |
| green build | `cmake --build build --target zene MidiClipLinkedEditTest -j4 > logs/05-build-green2.log 2>&1` | 0 |
| green test | `ctest -R MidiClipLinkedEditTest --output-on-failure > logs/06-test-green2.log 2>&1` | 0 (1/1 passed) |

Red output (`04-test-red.log`), `Totals: 11 passed, 3 failed`:
```
FAIL!  : MidiClipLinkedEditTest::aTrimOfALinkedClipKeepsItsNotesAndItsPeersNotes() Compared values are not the same
   Actual   (noteCountOf(member)): 0
   Expected (2)                  : 2
FAIL!  : MidiClipLinkedEditTest::aTrimOfLinkedContentIsTheGroupsContent() Compared values are not the same
   Actual   (static_cast<int>(notes.size())): 0
FAIL!  : MidiClipLinkedEditTest::aHeadTrimmedLinkedClipLeavesThePeerWindowAlone() Compared values are not the same
   Actual   (static_cast<int>(midi->notes().size())): 0
```

No product code was changed in this job. `git status --porcelain` was empty after the restore.

## Gates

See `## Self-check` below for the feature_check exit code and table.

Delegation: Haiku ran the green, red and green build/test cycle and reported the exit codes and FAIL
lines. I checked them myself in the logs (`guard-removal.patch`, the ctest tails, the FAIL! lines).
No Sonnet or DeepSeek work was needed: there was no product change and no new test to write.

## Other findings

None.
