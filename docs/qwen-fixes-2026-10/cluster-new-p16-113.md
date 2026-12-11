FIXED

# new-p16-113 — Transposing multiple selected linked clips applies the change repeatedly

## Verdict evidence

REAL. `MidiClipView::transposeClips` collected every selected clip with no per-link-group
dedup, then transposed each in turn; `MidiClip::notesChanged()` mirrors onto peers, so a
second selected peer was transposed a second time.

- `src/gui/clips/MidiClipView.cpp:244` (pre-fix) — `clips.append(clip);` for every selected clip.
- `src/gui/clips/MidiClipView.cpp:248-251` (pre-fix) — only tracks were deduped, not clips.
- `src/gui/clips/MidiClipView.cpp:262-268` (pre-fix) — apply loop `note->setKey(note->key() + semitones); clip->notesChanged();`
- `src/tracks/MidiClip.cpp:197` — `if (linkId() > 0) { ClipLinks::mirrorContent(this); }`
- `src/core/ClipLinks.cpp:189-200` — `writeContent` copies the source's already-transposed notes verbatim.
- `src/gui/clips/ClipView.cpp:1286` — `getClickedClips()` returns all selected views, feeding both peers via `transposeSelection` (`MidiClipView.cpp:200`).

Pre-fix reproduction (RED, this session): selecting both linked peers (note 60) and transposing
by 1 gave key `62` on the first track, expected `61`
(`tests/src/gui/MidiClipLinkedTransposeTest.cpp(334)` in round 2).

## Fix

`src/gui/clips/MidiClipView.cpp` — in `transposeClips`, keep one representative per
`linkId > 0` group before the apply loop (`std::set<int> seenLinkGroups`, after the
empty-notes skip so an empty view cannot shadow a non-empty peer). Unlinked clips
(`linkId <= 0`) are always distinct. The mirror then carries the single transpose to all
peers (including unselected ones, via the existing group-track checkpoint and
`mergeCheckpointsFrom` — unchanged). Siblings audited: `transposeSelection`
(site of the bounds scan, min/max — unaffected), `bulkClearNotesOutOfBounds`
(`MidiClipView.cpp:549` — trim-to-window is idempotent, audit only), single-clip
`note.*` commands (`ControlCommandsNoteEdit.cpp:462` — mirror once per clip, unchanged).

## Regression test (round 2: the real arranger workflow)

`tests/src/gui/MidiClipLinkedTransposeTest.cpp` —
`transposingBothSelectedLinkedPeersTransposesOncePerGroup` now drives the person's own path
instead of calling `transposeClips` directly (round 1 was sent back for that):

1. Links two clips (`ClipLinks::allocateGroupId()`/`setLinkId`), adds note 60.
2. Selects **both** views in the song editor (`selectAllClips(false)` then `setSelected(true)`
   on each; asserts `getClickedClips().size() == 2` — the exact list `transposeSelection`
   reads at `MidiClipView.cpp:200`).
3. Sends a real `QContextMenuEvent` to the first clip view (the `ClipMuteRepaintTest`
   seam: a 0-delayed timer fires inside `QMenu::exec`'s own event loop). The timer finds the
   visible top-level `QMenu`, triggers its **Transpose** action (`MidiClipView.cpp:326`),
   and a second 0-delayed timer answers the `QInputDialog` it opens: sets the spin box to
   `1` (one semitone) and accepts. Asserts the menu opened, the item was found, and the
   dialog was answered.
4. Asserts both tracks read `61`, reveals the note editor on the first peer and captures
   the product's `window.screenshot` (the note must sit on C♯5, not D5), then one undo
   returns both to `60` with `undoDepth` back to the pre-gesture value.

Deterministic: 0-delay `QTimer::singleShot` timers queued before the modal loops and fired
inside them (no sleeps, no wall-clock, no races).

Screenshot: `logs/shots/cluster-new-p16-113-both-selected-linked-transposed.png`
(r2, sha256 `90c2e9e0cab7e389d078ca266409f1e8471c69fb48c7b7863c6791544ee0d87f`) — opened and
checked this session: the note sits on the **C♯5** row (key 61), not D5 (62); both linked
clips show in the arranger above.

### Commands and EXIT codes (round 2, log folder `.../new-p16-113.r2/logs`)

- `cmake --build build --target MidiClipLinkedTransposeTest -j4 > logs/build-1.log 2>&1` → EXIT=0; `ZENE_CLUSTER_SHOT_DIR=logs/shots ctest -R MidiClipLinkedTransposeTest` (from `build/tests`) > `logs/test-1.log` → EXIT=0
- Step 4b: the round-1 product fix is committed, so `fix.patch` is that commit's diff
  (`git show 090d391cee -- src/gui/clips/MidiClipView.cpp > logs/fix.patch`, EXIT=0);
  `git apply -R logs/fix.patch` → EXIT=0; rebuild EXIT=0 (`logs/build-2-revert.log`);
  `ctest -R MidiClipLinkedTransposeTest` > `logs/test-2-red.log` → **EXIT=8** (actual `"62"`, expected `"61"`, line 334 — the real menu/dialog path catches the bug)
- `git apply logs/fix.patch` → EXIT=0; rebuild EXIT=0 (`logs/build-3-reapply.log`);
  `ctest -R MidiClipLinkedTransposeTest` > `logs/test-3-green.log` → EXIT=0
- `cmake --build build --target zene -j4 > logs/build-4-zene.log 2>&1` → EXIT=0
- `ctest -R MidiClipLinked` > `logs/test-4-family.log` → EXIT=0 (MidiClipLinkedEditTest + MidiClipLinkedTransposeTest)
- Gates: `python3 feature_check.py <worktree> > logs/gates-1.log 2>&1` → EXIT=0, all 8 gates PASS (incl. complexity/file-length "no new item in your files" and fork-sources).

Round-1 evidence (direct `transposeClips` call, kept for the record) is in
`.../new-p16-113.r1/logs` (`test-1-red.log` EXIT=8, `test-5b-green.log` EXIT=0); the round-2
test supersedes its driver but the product fix is unchanged.

## Self-check

- **REAL/ALREADY-FIXED/FALSE-POSITIVE?** REAL — pre-fix RED proves it through the real
  context-menu path: two selected linked peers transposed by 1 landed on key 62
  (`test-2-red.log`, EXIT=8).
- **Regression test fails without / passes with?** Yes — round 2 re-proved both directions by
  reverting the committed product fix (EXIT=8) and reapplying it (EXIT=0); see commands above.
- **Fix at the cause, siblings consistent?** Dedup is in the collection loop of
  `transposeClips` (before the apply loop, preserving the one-undo-step checkpoint/merge);
  `transposeSelection`, `bulkClearNotesOutOfBounds`, and single-clip `note.*` commands were
  read and are unaffected (see Fix).
- **Collateral damage?** No saved-data/format change; unlinked clips and partial-group
  selection behave exactly as before (existing tests `transposingALinkedClipUndoesTheWholeGroupInOneStep`,
  `transposingTwoSelectedClipsIsOneStep`, `transposingAnUnlinkedClipIsOneStep` all pass).
- **Realtime/undo/commands?** GUI-thread only; no audio-thread code touched; undo stays one
  step (asserted in the new test); no new control commands.
- **Registration/gates?** `feature_check.py` EXIT=0 (gates-1.log, r2); `MidiClipView.cpp`
  already registered in `tests/upstream-modifications.txt` (cluster new-p14-174 line) and
  the test file in `tests/fork-sources.txt`/`all-sources.txt` — no new files, no new
  registrations needed.
- **GUI screenshot?** Captured via the product's `window.screenshot` after driving the real
  selection + context-menu Transpose item + dialog entry; image opened and verified (note
  on C♯5 row); sha256 above and in the proof manifest.
- **Platform/sleeps?** No sleeps, no wall-clock, no races; deterministic 0-delay timers
  inside the modal loops (the `ClipMuteRepaintTest` seam), offscreen-safe.

## Other findings

- None. (Two untracked `Testing/Temporary` files pre-existed and were left untouched.)
