FALSE-POSITIVE

# Cluster new-p23-13: clip.quantize "moves clips but emits no dataChanged"

Finding (Luna patrol, confidence *low*): `src/core/ControlCommandsNoteHarmony.cpp:143` (historical) —
"clip start positions are changed without emitting `clip->dataChanged()` for affected clips … views can stay
stale", fix suggested as "emit dataChanged on each moved clip (and mirror linked clips)".

The finding names the wrong signal. A clip move is announced with `Clip::positionChanged()`, which
`Clip::movePosition()` emits, and every view of a clip's start position consumes exactly that. No code in the
tree — including the GUI drag, which is the reference behaviour — emits `dataChanged` for a position change.
The second half of the suggested fix, mirroring linked clips' start positions, contradicts the recorded
linked-clip contract.

## Evidence

1. **The only write in the handler is `Clip::movePosition`.**
   `src/core/ControlCommandsNoteHarmony.cpp:153`:
   `if (snapped(ref) != ref.clip->startPosition().getTicks()) { ref.clip->movePosition(TimePos(static_cast<tick_t>(snapped(ref)))); ++moved; }`
   That is the whole move loop (`:151-154`); the handler never writes `m_startPosition` itself, so the
   notification is whatever `movePosition` does.

2. **`movePosition` emits `positionChanged()` — unconditionally when the position changes.**
   `src/core/Clip.cpp:284-295`: on `m_startPosition != newPos` it does
   `requestChangeInModel()` → assign → `doneChangeInModel()` → `Song::updateLength()` →
   `emit positionChanged();` (`src/core/Clip.cpp:293`). There is no path through the function that changes the
   position without emitting, so the stale-view premise has no mechanism.

3. **`ClipView` — the arranger view of a clip — consumes that signal and re-reads the model.**
   `src/gui/clips/ClipView.cpp:179-180` connects `SIGNAL(positionChanged())` to `SLOT(updatePosition())`;
   `ClipView::updatePosition()` (`src/gui/clips/ClipView.cpp:339-345`) calls
   `m_trackView->getTrackContentWidget()->changePosition()` and repaints the track container.
   `TrackContentWidget::changePosition()` (`src/gui/tracks/TrackContentWidget.cpp:235-…`) repositions every
   `ClipView` from `clipView->getClip()->startPosition()`, so the view cannot keep a stale position.
   The position signal has two further consumers, and both re-read the model on it: the engine's own
   `src/core/SampleClip.cpp:85` (and the copy constructor at `:139`) connects `positionChanged()` to
   `updateTrackClips()` under the comment `//care about Clip position`, and
   `src/gui/CrossfadeEditorDialog.cpp:176` reloads on it.

4. **The GUI drag uses the identical call and emits nothing else.**
   `src/gui/clips/ClipView.cpp:897` (`m_clip->movePosition(newPos);`), `:937` (multi-selection move) and
   `:1022` (left-edge trim) are the manual-move reference path. None of them follows the move with a
   `dataChanged` emit, because `positionChanged` is the contract. `clip.quantize` therefore notifies exactly as
   a mouse drag does; it is not silent in any way a drag is not.

5. **`Clip` declares no `dataChanged` of its own, and its only `dataChanged` listeners are content views.**
   `include/Clip.h:367-372` declares the signals `lengthChanged`, `positionChanged`, `destroyedClip`,
   `colorChanged`, `clipEditsChanged`. `Clip` inherits `Model` (`include/Clip.h:65`), so `Model::dataChanged`
   is reachable and `MidiClip` re-exports it (`include/MidiClip.h:136 using Model::dataChanged;`), but it is
   the *model content* signal. Every connect to it is a note/automation-content view, and a start-position move
   changes none of their inputs:
   - `src/gui/noteeditor/NoteEditor.cpp:217` (note editor refresh on note edits);
   - `src/gui/noteeditor/StepGridPanel.cpp:316` (step grid);
   - `src/gui/noteeditor/ItemListNoteSources.cpp:74` (note list);
   - `src/gui/editors/ItemListAutomationSource.cpp:151` (automation point list).
   The producer of that signal for clip content is `MidiClip::notesChanged()` (`src/tracks/MidiClip.cpp:183-187`:
   `emit dataChanged(); if (linkId() > 0) { ClipLinks::mirrorContent(this); }`) — the same pairing the finding
   wants copied onto the position path, except positions are not shared content (see 6).

6. **"Mirror linked clips" is explicitly not the contract for start positions.**
   `include/ClipLinks.h:65-68`: "WHAT THE GROUP SHARES is its note list, name and colour. Each member keeps its
   own start, length, loop window, fades, gain, mute and take lane. Trims, resizes and splits edit only the
   selected instance". A link group's write-through mirror is `ClipLinks::mirrorContent` (notes) and
   `ClipLinks::mirrorPresentation` (name/colour); there is no position mirror by design, so adding one would be
   a feature change to the linked-clip model, not a bug fix.

7. **This is not new behaviour introduced on this branch.** `git log -S 'emit positionChanged();' -- src/core/Clip.cpp`
   returns only the upstream rename `55d361fb65 Rename TCO and related to Clip (#6226)`, and the pre-rename body
   (`git show 55d361fb65^:src/core/TrackContentObject.cpp`) already emits `positionChanged()` in
   `TrackContentObject::movePosition`. The notify-on-move predates the branch, so the verdict is
   FALSE-POSITIVE, not ALREADY-FIXED: nothing was ever missing.

## Commands run (this session)

Log folder `LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-13.r1/logs`.

| Step | Command | Exit | Log |
|---|---|---|---|
| Gates, before the report | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-1-feature-check.log` |
| Gates, with the report | same command | **0** | `gate-2-feature-check-with-report.log` |
| Gates, final (after the last report edit) | same command | **0** | `gate-3-feature-check-final.log`, `gate-4-feature-check-final.log` |
| Completion check, after commit 1 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-13` | **0** | `check-1-submit.log` |
| Completion check, final (after commit 2) | same command | **0** | `check-2-submit-final.log` |

Commits on `bugs/qwen-new-p23-13` are documentation only: this report plus corrections to it (the
`positionChanged` consumer list now includes the engine consumer at `src/core/SampleClip.cpp:85,139`, and the
table above). No product or test file is touched by any of them. The proof manifest
(`LOGS/proof.json`) names the final commit.

`gate-1-feature-check.log` (unpiped exit code 0):

```
feature-check kads-new-p23-13 (base 34b5e30a2, 0 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

No build and no ctest run applies to this verdict: the verdict adds no product code and no test, so there is no
RED/GREEN pair to produce (procedure steps 3-4b apply to a real fix). What I ran instead is the gate table above
and the static proof in Evidence 1-7. I did **not** execute a runtime probe of the signal emission; the argument
is by inspection of `Clip::movePosition` (a 12-line function whose only changed-position branch ends in the emit)
and of every connect to the relevant signals in the tree. That is stated as unverified-by-execution.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Not applicable: there is no product change. The verdict is FALSE-POSITIVE, and `submit_check.py` accepts a
  claim-only closure for that verdict ("tests added or changed → claim-only closure: independent QA must verify
  its cited code/contract"). No test was added, because a test would have to assert behaviour that already holds,
  and it would pass with and without a "fix" that does not exist. Nothing was weakened: no test, gate or ratchet
  was touched (0 changed product/test files; `git status` clean apart from this report).
- **The test is deterministic: no wall-clock timing, sleeps or races.** No test, so no timing. The evidence is
  static: one signal emitted from one 12-line function on a single-threaded control path.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked.**
  I changed nothing. For completeness I checked both directions of the claimed defect:
  producer side — `Clip::movePosition` (`src/core/Clip.cpp:284-295`) is the single mutation point for a clip
  start; `grep 'movePosition'` over `src/` and `tests/` shows every mover (drag `ClipView.cpp:897/937/1022`,
  split `:1618`, paste `:510`, `Clip::copyStateTo` `Clip.cpp:341`, the command `ControlCommandsNoteHarmony.cpp:153`)
  goes through it, so all of them share the one notification. Consumer side — `Clip::positionChanged` has three
  consumers (`ClipView.cpp:179`, `SampleClip.cpp:85/139`, `CrossfadeEditorDialog.cpp:176`), every one of which
  re-reads the model; `dataChanged` has exactly four (`NoteEditor.cpp:217`, `StepGridPanel.cpp:316`,
  `ItemListNoteSources.cpp:74`, `ItemListAutomationSource.cpp:151`), all note/automation content, none of which
  depends on a clip's start.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers.** No code, no limit, no check and no serialisation was added or changed, so load,
  save and the command schema are byte-identical to HEAD. The control-command snapshot is untouched (no new
  command, no schema edit), so the `ControlCommandsSnapshot` canary does not move.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** FALSE-POSITIVE, on both grounds the finding raises:
  - the claimed missing notification — `src/core/Clip.cpp:293` emits `positionChanged()` inside
    `Clip::movePosition`, which is the call the handler makes at `src/core/ControlCommandsNoteHarmony.cpp:153`;
    the arranger view consumes it at `src/gui/clips/ClipView.cpp:179-180` and re-reads the model at `:339-345`
    through `src/gui/tracks/TrackContentWidget.cpp:235`. The manual drag does the same and emits nothing more
    (`src/gui/clips/ClipView.cpp:897`). `Clip` does not even declare `dataChanged` (`include/Clip.h:367-372`);
    the only `dataChanged` listeners are note-content views (Evidence 5).
  - the suggested "mirror linked clips" — the intended contract says placements are per-instance:
    `include/ClipLinks.h:65-68`.
- **Sibling commands in the command files you changed.** None: no command file changed. `clip.quantize` itself
  is unchanged and so are its siblings `note.follow_chords`, `scale.define`/`scale.custom` in the same unit.

## Other findings

- Not a defect, checked while reading (same file): `quantizeClips` calls `Engine::getSong()->setModified()` at
  `:155` before `moved` is final, which looks like it could dirty the project on a no-op. It cannot: the early
  return at `:148` fires when no clip would move, and `snapped()` is a pure function of start and grid, so any
  clip captured at `:146` is also moved at `:153`. Recorded so the next reader does not re-derive it.
- `src/core/ControlReversibilityTableDevices.cpp:165` describes `clip.quantize` as `RC::TrueInverse` reversed by
  "journal checkpoints of the clips' tracks". That matches the handler (`addUndoStep(tracks)` at `:149`), so the
  reversibility row is honest; it is not what the finding complains about.
