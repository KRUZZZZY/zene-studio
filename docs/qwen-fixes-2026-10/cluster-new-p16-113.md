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
(`tests/src/gui/MidiClipLinkedTransposeTest.cpp(229)`).

## Fix

`src/gui/clips/MidiClipView.cpp` — in `transposeClips`, keep one representative per
`linkId > 0` group before the apply loop (`std::set<int> seenLinkGroups`, after the
empty-notes skip so an empty view cannot shadow a non-empty peer). Unlinked clips
(`linkId <= 0`) are always distinct. The mirror then carries the single transpose to all
peers (including unselected ones, via the existing group-track checkpoint at line 260 and
`mergeCheckpointsFrom` at line 273 — unchanged). Siblings audited: `transposeSelection`
(site of the bounds scan, min/max — unaffected), `bulkClearNotesOutOfBounds`
(`MidiClipView.cpp:549` — trim-to-window is idempotent, audit only), single-clip
`note.*` commands (`ControlCommandsNoteEdit.cpp:462` — mirror once per clip, unchanged).

## Regression test

`tests/src/gui/MidiClipLinkedTransposeTest.cpp` —
`transposingBothSelectedLinkedPeersTransposesOncePerGroup`: links two clips
(`ClipLinks::allocateGroupId()`/`setLinkId`), adds note 60, selects **both** views, calls
`MidiClipView::transposeClips({viewA, viewB}, 1)`, asserts both tracks read `61`, reveals the
note editor on the first peer (the clip view's own open-in-note-editor entry point:
`revealPanel("detail")` + `NoteEditor::setClip`, cf. `MidiClipView::openInPianoRoll`) and
captures it with the product's `window.screenshot` command through
`ControlRegistry::invoke` (the `SessionGridEnterHoldTest` seam), then one undo returns both
to `60` with `undoDepth` back to the pre-gesture value. Fully synchronous, no sleeps.

Screenshot: `logs/shots/cluster-new-p16-113-both-selected-linked-transposed.png`
(sha256 `7f64aeea4dd84949e754775010a06c6afa294f4733661e0abebfc6f4299baad1`) — opened and
checked this session: the note sits on the **C♯5** row (key 61), not D5 (62); both linked
clips show in the arranger above.

### Commands and EXIT codes (procedure step 4b — fix.patch reverted/reapplied)

- `cmake --build build --target MidiClipLinkedTransposeTest -j4 > logs/build-1.log 2>&1` → EXIT=0
- `ctest -R MidiClipLinkedTransposeTest --output-on-failure` (from `build/tests`) > `logs/test-1-red.log` → EXIT=8 (RED: actual `62`, expected `61`)
- `cmake --build build --target MidiClipLinkedTransposeTest -j4 > logs/build-2-green.log 2>&1` → EXIT=0; `ctest -R MidiClipLinkedTransposeTest` > `logs/test-2-green.log` → EXIT=0
- `cmake --build build --target zene -j4 > logs/build-3-zene.log 2>&1` → EXIT=0
- `git diff -- src/gui/clips/MidiClipView.cpp > logs/fix.patch` → EXIT=0; `git apply -R logs/fix.patch` → EXIT=0
- rebuild (EXIT=0, `logs/build-4-revert.log`); `ctest -R MidiClipLinkedTransposeTest` > `logs/test-4b-red-again.log` → EXIT=8 (fails without the fix)
- `git apply logs/fix.patch` → EXIT=0; rebuild EXIT=0 (`logs/build-5-reapply.log`); `ctest -R MidiClipLinkedTransposeTest` > `logs/test-5b-green.log` → EXIT=0
- `ctest -R MidiClipLinked` > `logs/test-7-family.log` → EXIT=0 (MidiClipLinkedEditTest + MidiClipLinkedTransposeTest, after building the sibling target)
- GUI harness run with `ZENE_CLUSTER_SHOT_DIR=logs/shots`: `ctest -R MidiClipLinkedTransposeTest` > `logs/test-10-shot3.log` → EXIT=0
- Gates: `python3 feature_check.py <worktree> > logs/gates-2.log 2>&1` → EXIT=0, all 8 gates PASS (incl. complexity/file-length "no new item in your files" and fork-sources).

Full log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-113.r1/logs`.

## Self-check

- **REAL/ALREADY-FIXED/FALSE-POSITIVE?** REAL — pre-fix RED proves it: two selected linked
  peers transposed by 1 landed on key 62 (`test-1-red.log`, `test-4b-red-again.log`, EXIT=8).
- **Regression test fails without / passes with?** Yes — both directions proven by reverting
  `fix.patch` (EXIT=8) and reapplying it (EXIT=0); see commands above.
- **Fix at the cause, siblings consistent?** Dedup is in the collection loop of
  `transposeClips` (before the apply loop, preserving the one-undo-step checkpoint/merge);
  `transposeSelection`, `bulkClearNotesOutOfBounds`, and single-clip `note.*` commands were
  read and are unaffected (see Fix).
- **Collateral damage?** No saved-data/format change; unlinked clips and partial-group
  selection behave exactly as before (existing tests `transposingALinkedClipUndoesTheWholeGroupInOneStep`,
  `transposingTwoSelectedClipsIsOneStep`, `transposingAnUnlinkedClipIsOneStep` all pass).
- **Realtime/undo/commands?** GUI-thread only; no audio-thread code touched; undo stays one
  step (asserted in the new test); no new control commands.
- **Registration/gates?** `feature_check.py` EXIT=0 (gates-2.log); `MidiClipView.cpp` already
  registered in `tests/upstream-modifications.txt` (cluster new-p14-174 line) and the test
  file in `tests/fork-sources.txt`/`all-sources.txt` — no new files, no new registrations needed.
- **GUI screenshot?** Captured via the product's `window.screenshot` after driving the real
  note-editor entry point; image opened and verified (note on C♯5 row); sha256 in the proof manifest.
- **Platform/sleeps?** No sleeps, no wall-clock, no races; offscreen-safe (same pattern as
  `SessionGridEnterHoldTest`).

## Other findings

- None.
