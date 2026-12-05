FALSE-POSITIVE

# gui-1129-session-neutral-row-actions-menu-assigns-34b5e30a245f - Instrument assignment preserves the neutral row name

## Finding

`src/core/ControlCommandsTrackRole.cpp:117` (historical line). GUI sweep `050/m0-train-56`, control "Neutral row
Actions menu assigns an instrument and makes it neutral again": the expectation says the row should change to an
instrument track *with the chosen instrument name*; the observation is that after Assign instrument >
TripleOscillator the row kept the name `Neutral track`. Luna's own note says the assignment, the switch back to
neutral and the `Restore tripleoscillator` item all worked, and that the name expectation conflicts with the
implementation and the GUI assertion.

## Verdict: FALSE-POSITIVE - the reported behaviour is the contract of record

A row's name belongs to the row, and a role switch - which replaces the `Track` object, never the row - keeps it.
That is stated in the product code, in the feature record, in the user manual, and is locked by two shipped tests
that drive the real GUI path.

| Evidence | What it says |
|---|---|
| `src/core/ControlCommandsTrackRole.cpp:328` | `//! neutral -> instrument. The row's own name is kept: loading a plug-in names the track after it.` |
| `src/core/ControlCommandsTrackRole.cpp:334` | `const QString rowName = neutral->name();` - the row's name is captured before the switch. |
| `src/core/ControlCommandsTrackRole.cpp:343` | `instrumentTrack->setName(rowName);` - re-applied after the plug-in load, because `InstrumentTrack::loadInstrument` renames the track to the plug-in's display name (`src/tracks/InstrumentTrack.cpp:1500`, `setName(m_instrument->displayName());`). |
| `docs/050-features/Q050-283.2.md:18` | "The row keeps its own name (loading a plug-in would otherwise rename it)." |
| `data/manual/index.html:275` | user-facing contract: "it stays the same row: the same `trk-<n>` id, the same place in the arrangement, its name, mute, solo, colour and folder - nothing else in the project changes." |
| `tests/src/gui/HybridTrackRoleGuiTest.cpp:188` | the menu-driven test asserts `name() == "Idea"` after triggering Assign instrument > TripleOscillator - exactly the assertion Luna cited. |
| `tests/src/gui/HybridTrackRoleGuiTest.cpp:231` | the same assertion after Restore on a reloaded project. |
| `tests/src/core/HybridTrackInstrumentRoleTest.cpp:244` | the command-level test asserts `trackOf(row)->name() == "Idea"` after `track.set_role`. |

What the sweep saw, explained: the row was added with the default name - either the class default
(`src/tracks/NeutralTrack.cpp:38`, `setName(tr("Neutral track"));`) or the Song Editor's Add neutral track button
(`src/gui/editors/SongEditor.cpp:1019`, which passes `name: tr("Neutral track")`). Keeping the row's name therefore
keeps the literal text `Neutral track`; nothing renamed the row, and - per the sweep's own report - nothing was lost
either: the id, the position, the instrument and the kept role all behaved as specified, including
`Restore tripleoscillator`, whose label is built from the kept plug-in id (`src/gui/TrackRoleMenu.cpp:94`, matching
the feature record's "Restore <plug-in>").

Why this is not repaired here: making the row take the instrument's name would mean dropping the name restore in
`switchToInstrument` and flipping three shipped assertions (`HybridTrackRoleGuiTest.cpp:188`, `:231`,
`HybridTrackInstrumentRoleTest.cpp:244`) plus the manual sentence and the feature record. That is a product-decision
change, not a bug fix, and it would weaken tests that currently pin the documented behaviour - which this lane must
not do. The behaviour outside the disputed expectation is correct and is left untouched.

## Commands run in this session (logs in the run's log folder)

| Log | Command | EXIT |
|---|---|---|
| `build-1.log` | `cmake --build <worktree>/build --target HybridTrackRoleGuiTest -- -j4` | 0 |
| `test-1.log` | `cd <worktree>/build/tests && ctest -R 'HybridTrackRoleGuiTest' --output-on-failure` -> `1/1 Test #537: HybridTrackRoleGuiTest ... Passed` | 0 |
| `build-2.log` | `cmake --build <worktree>/build --target HybridTrackInstrumentRoleTest -- -j4` | 0 |
| `test-2.log` | `cd <worktree>/build/tests && ctest -R 'HybridTrackInstrumentRoleTest' --output-on-failure` -> `1/1 Test #336: HybridTrackInstrumentRoleTest ... Passed` | 0 |
| `feature-check-1.log` | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> all eight rows PASS, `RESULT: PASS` | 0 |
| `feature-check-2.log` | the same gate command after this report was committed (`1 changed files`), all eight rows PASS, `RESULT: PASS` | 0 |
| `submit-check-1.log` | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-neutral-row-actions-menu-assigns-34b5e30a245f` -> five rows PASS, five ASK items (answered below), `RESULT: PASS - submit` | 0 |

Both shipped tests pass on this branch as it stands, which is the behavioural half of the verdict: the product does
what the manual, the feature record and the tests say it does.

## Self-check

Answers to the pre-submit ASK items, for a FALSE-POSITIVE verdict with no product change.

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
   Not applicable: there is no product change (`git diff` against the base is the report file only), so there is
   nothing to revert and `logs/fix.patch` does not exist. Instead the two shipped tests that pin the disputed
   behaviour were rebuilt and run in this session and pass: `test-1.log` (HybridTrackRoleGuiTest, EXIT=0) and
   `test-2.log` (HybridTrackInstrumentRoleTest, EXIT=0).
2. **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
   The tests I ran use no timing: `HybridTrackRoleGuiTest` builds the row's Actions menu by emitting `aboutToShow`
   and triggers the `QAction` by `objectName`, then pumps the event loop twice for the queued command; the model is
   synchronised through the command's own return value and `undo_depth`. `HybridTrackInstrumentRoleTest` calls
   `track.set_role` directly. No sleeps, no `QTest::qWait`, no threads.
3. **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
   consistent.** No file was changed, so there is no caller or sibling to reconcile. For completeness the two paths
   into the disputed behaviour were read: the menu path (`src/gui/TrackRoleMenu.cpp:87-113`, which only invokes
   `track.set_role`) and the command path (`src/core/ControlCommandsTrackRole.cpp:328-347`), and both keep the row's
   name deliberately.
4. **No collateral damage: old projects and saved data still load as before, and any limit or check you added does
   not hit other callers that legitimately exceed it.** Nothing changed, so no format, save path, limit or command
   table is touched; `feature_check.py` reports no new complexity or file-length item (`feature-check-1.log`).
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
   it.** Given in the table above: `src/core/ControlCommandsTrackRole.cpp:328`/`:334`/`:343`,
   `docs/050-features/Q050-283.2.md:18`, `data/manual/index.html:275`, and the shipped assertions at
   `tests/src/gui/HybridTrackRoleGuiTest.cpp:188`/`:231` and `tests/src/core/HybridTrackInstrumentRoleTest.cpp:244`.

## Other findings

- The sweep's expectation text for this control ("The row changes to an instrument track with the chosen instrument
  name") contradicts the shipped contract; the expectation, not the product, is what needs correcting. Everything else
  the control asserts - the row becomes an instrument row, keeps its id and place, goes back to neutral keeping the
  instrument, and offers `Restore <instrument>` - held in the sweep's own observation.
- The `Restore` item's label uses the kept plug-in id (`tripleoscillator`) rather than the plug-in's display name
  (`TripleOscillator`): `src/gui/TrackRoleMenu.cpp:94` with `NeutralTrack::keptInstrumentPlugin()`. The feature record
  says "Restore <plug-in>" and the manual says "Restore", so this is within the contract; noted only because the
  sweep quoted the lower-case spelling.
