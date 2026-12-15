FALSE-POSITIVE

# cluster gui-1129-session-piano-roll-draw-tool-shows-a-tra-34b5e30a245f - "D selects Delete; Draw is selected with P"

Finding: in the GUI sweep of 050/m0-train-55 the tester pressed D in the piano roll expecting the Draw
tool and got the eraser. The preview, crosshair and drag-to-pitch behaviour were fine once Draw was picked by hand.

## Verdict: false positive. The key map is an owner decision; the expected text in the use is stale

Evidence (read this session):

1. `src/gui/noteeditor/NoteEditorToolbar.cpp:63` - the comment on the tool table says "FL Studio's
   piano-roll tools, in its toolbar's order, each with its letter (owner decision 2026-10-03)".
2. `src/gui/noteeditor/NoteEditorToolbar.cpp:73-74` - `{NoteTool::Draw, ... Qt::Key_P}` and
   `{NoteTool::Erase, "erase", "Delete", Qt::Key_D}`. Draw is P, Delete is D, as in FL Studio.
3. `src/gui/noteeditor/NoteEditorToolbar.cpp:96-107` - `toolForKey` resolves a plain key through that
   table, plus 1..7 as aliases. No other key maps to Draw.
4. `docs/NOTE-EDITOR.md:63-71` - the user-facing contract repeats the decision: "Draw (the default) | P",
   "Delete | D".
5. Commit `b9a463ad42` (2026-10-04, "the owner's design decisions - FL piano roll") introduced the map.

The observed behaviour (D picks Delete, P picks Draw, Draw previews and drags correctly) is exactly the
documented contract. The sweep's expected text ("Press D to select the Draw tool") predates or
contradicts the owner decision. Changing D to Draw would break the FL-letter contract and leave Delete
without its letter, so no product change was made. No regression test was added because nothing was fixed.

Not verified: audio while dragging (the tester could not hear it) and the spec file
`research/reviews/bughunt-2026-10-03/ux-research/FL-PIANO-ROLL-SPEC.md`, which is not in this worktree.
I did not run a build or tests; there is no code change to test.

## Other findings

- The use catalogue entry "Piano roll Draw tool shows a translucent note preview..." (view session) still says
  "Press D to select the Draw tool". It should say P. That text lives outside this repository.

## Self-check

- Regression test: none, because nothing was fixed (FALSE-POSITIVE); there is no red/green run.
- Deterministic: not applicable, no test added.
- Fix at the cause and complete: no fix. The only code path from key to tool is `toolForKey` (NoteEditorToolbar.cpp:96-107), which reads the table at :72-77.
- Collateral damage: none, no product file changed.
- Verdict evidence: NoteEditorToolbar.cpp:63,73,74 and docs/NOTE-EDITOR.md:63-71 (owner decision 2026-10-03).
- `submit_check.py` exited 0 (EXIT=0, log submit-1.log); `feature_check.py` passed inside it.

Delegation: none. The job was reading three code locations and writing a report, with no build or test run, so
writing a request would have cost more than doing it.
