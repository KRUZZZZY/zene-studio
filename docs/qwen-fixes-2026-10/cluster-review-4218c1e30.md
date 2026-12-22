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

## Gates (BLOCKED by the lane guard, not by this change)

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/07-feature-check.log 2>&1`
gave EXIT=1 before it printed any table. The script's own baseline step was refused:
```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '23cd...
```
The run rules say a refused command stops that step and is not worked around, so no gate table exists
for this job. This job changes no product, test or registration file (only this report), so no gate
input differs from the branch base `23cd3568d9`.

Delegation: Haiku ran the green, red and green build/test cycle and reported the exit codes and FAIL
lines. I checked them myself in the logs (`guard-removal.patch`, the ctest tails, the FAIL! lines).
No Sonnet or DeepSeek work was needed: there was no product change and no new test to write.

## Self-check

`submit_check.py <worktree> review-4218c1e30 > logs/08-submit-check.log` gave EXIT=1. Its only FAIL is
`gates (feature_check.py)`, which the guard refusal above blocks. Answers to its questions:

- **Fails with the fix reverted, passes with it:** the fix is commit `64e8de296d`, already on the branch.
  Removing its trim guard (`logs/guard-removal.patch`, which removes only `MidiClipView.cpp:485`) gives
  ctest EXIT=8 (`04-test-red.log`, 3 FAIL!, notes 0 vs 2). As the code stands, and again after
  `git apply -R` (EXIT=0), ctest gives EXIT=0 (`02-test-green.log`, `06-test-green2.log`, 1/1 passed).
- **Deterministic:** the trim tests call `MidiClipView::bulkClearNotesOutOfBounds` synchronously, then
  `QCoreApplication::processEvents()`. The knife test uses synthetic `QTest::mousePress/mouseRelease`
  at fixed widget coordinates. Note positions and lengths are fixed tick values. There are no sleeps
  or `qWait`. The only timers (`MidiClipLinkedEditTest.cpp:114`, `:139`) belong to the context-menu
  helper `openContextMenuAndTrigger`, which the linked trim/split tests above do not use. The 1500 ms
  one is a safety close for a popup, not a timing assertion.
- **At the cause and complete:** the cause is a clone's `clearNotes()` → `notesChanged()` →
  `mirrorContent()` (`MidiClip.cpp:183-187`, `:274-287`). Both clone-then-clear callers are covered:
  trim at `MidiClipView.cpp:485`, and the destructive split at `:1030`, whose linked case returns
  early at `:1022` into `ClipView::splitClip` (`ClipView.cpp:1599-1625`, no clear). The other
  `clearNotes()` callers are `ClipLinks.cpp:193` (`writeContent`, inside `g_mirrorDepth`),
  `LinkedClipEdits.cpp:62` (`adoptTrimmedContent`, the intended peer write) and
  `ControlChordSupport.cpp:456`. None of them clears a temporary linked clone.
- **No collateral damage:** this job changes no product code. The existing fix only scopes a
  suspension around temporary clones. Load and save paths and explicit-clear mirroring are untouched.
- **ALREADY-FIXED evidence:** `src/gui/clips/MidiClipView.cpp:485`, `:1022`, `:1030`;
  `src/core/ClipLinks.cpp:213-219`; commit `64e8de296d` (an ancestor of HEAD).

## Other findings

None.
