FALSE-POSITIVE

# gui-1201-session-neutral-row-actions-menu-assigns-005dcb217181 - Instrument assignment preserves the neutral row name

## Finding

GUI sweep `050/m0-train-57`, control "Neutral row Actions menu assigns an instrument and makes it neutral again":
after **Assign instrument** on a neutral row the observation is that "the row changed to an instrument icon but retained
QA Row rather than showing the chosen instrument name", and that after **Make neutral (keep instrument)** the menu offers
`Restore bitinvader`. The expectation text says the row should become "an instrument track with the chosen instrument
name". The finding itself records Luna's root cause - "the switch restores the neutral row's existing name. The source
documents this as the intended behavior".

## Verdict: FALSE-POSITIVE - keeping the row's name is the contract of record

A role switch replaces the row's `Track` object, never the row. The row's name is part of the row, so it is deliberately
re-applied after the plug-in is loaded, and that is what the user manual, the feature record and three shipped tests
say. Nothing is broken; the sweep's expectation line is the part that contradicts the documented product contract.

| Evidence (re-read this session) | What it says |
|---|---|
| `src/core/ControlCommandsTrackRole.cpp:328` | `//! neutral -> instrument. The row's own name is kept: loading a plug-in names the track after it.` |
| `src/core/ControlCommandsTrackRole.cpp:334` | `const QString rowName = neutral->name();` - the row's name is captured before the switch. |
| `src/core/ControlCommandsTrackRole.cpp:340-343` | `if (instrumentTrack != nullptr && kept.isEmpty()) { instrumentTrack->loadInstrument(...); instrumentTrack->setName(rowName); }` - the name is put back after the load. |
| `src/tracks/InstrumentTrack.cpp:1500` | `setName(m_instrument->displayName());` inside `loadInstrument` - the reason the restore exists: loading a plug-in renames a track. |
| `data/manual/index.html:273-275` | user-facing contract: "The row becomes an instrument track playing that instrument, and it stays the same row: the same `trk-<n>` id, the same place in the arrangement, **its name**, mute, solo, colour and folder - nothing else in the project changes." |
| `docs/050-features/Q050-283.2.md:17-18` | the feature record of this command: "the row keeps its own name (loading a plug-in would otherwise rename it)". |
| `src/gui/TrackRoleMenu.cpp:88-96` | the menu the sweep used: **Assign instrument** > one item per instrument, or `Restore %1` from `keptInstrumentPlugin()` - so `Restore bitinvader` is the specified label ("Restore <plug-in>"), not a defect. |
| `tests/src/gui/HybridTrackRoleGuiTest.cpp:188` | shipped menu-driven test: after triggering **Assign instrument > TripleOscillator** on a row named `Idea`, `QCOMPARE(rowOf(row)->getTrack()->name(), QStringLiteral("Idea"))` - the sweep's observation, asserted. |
| `tests/src/gui/HybridTrackRoleGuiTest.cpp:231` | the same assertion after **Restore** on a reloaded project. |
| `tests/src/core/HybridTrackInstrumentRoleTest.cpp:244` | command path: after `track.set_role` role=instrument, `QCOMPARE(trackOf(row)->name(), QStringLiteral("Idea"))`. |
| `tests/src/core/HybridTrackInstrumentRoleTest.cpp:307-309` | "Renamed while neutral: the row's name is the row's, and it carries into the instrument role" - a rename made while neutral also survives the restore. |
| `tests/control-hybrid-track-role-transcript.py:79,84,86` | the agent surface over the socket: after `track.set_role`, `track.list` must return `(row, "instrument", "Idea", index)`, and the same tuple on neutral after undo, instrument after redo. |

What the sweep saw, explained: the row was created with the name `QA Row` (`track.add` `type: neutral`, `name`), so
keeping the row's name keeps the literal text `QA Row`. The instrument is loaded and is what plays - the track's icon
changed, which the sweep also reports - and the plug-in name is kept for the `Restore <plug-in>` entry, which the
manual documents. The sweep's own observation confirms every other part of the contract: the row becomes an instrument
row, goes back to neutral, and offers `Restore bitinvader`.

Why this is not "repaired" here: making the row take the plug-in's display name would mean deleting
`setName(rowName)` (`:343`), flipping the three shipped assertions above plus the manual sentence, the feature record
and the transcript's section A/B/D assertions. That is a product-decision change that contradicts the documented
contract and would have to weaken tests that currently pin it - not a bug fix, and out of scope for this lane.

## Test matrix (behaviour surface checked before any decision)

No product file was changed, so there is no regression target to add; the existing tests that exercise every path were
built and run instead.

| Path | What could break | Evidence this session |
|---|---|---|
| normal: neutral -> instrument | row becomes `InstrumentTrack`, same `trk-<n>`, same index, plug-in loaded, name kept | `HybridTrackRoleGuiTest::assignInstrumentFromTheRowMenu` (`test-1.log`, EXIT 0), `HybridTrackInstrumentRoleTest` (`test-2.log`, EXIT 0), transcript section A (`test-3.log`, EXIT 0) |
| restore: instrument -> neutral -> instrument | kept role reported, clip kept, `Restore` gives it back at the same index | `HybridTrackRoleGuiTest::makeNeutralAndRestoreFromTheRowMenu`, `HybridTrackInstrumentRoleTest` cases 2/3, transcript C/D (`test-1.log`, `test-2.log`, `test-3.log`, EXIT 0) |
| undo / redo | one step per switch, row id and place kept | the same three runs, EXIT 0 |
| refusals (failure) | no instrument named, unknown plug-in, already neutral, other track types: typed refusal, no undo step | `HybridTrackInstrumentRoleTest::badRequestsAreRefusedWithoutAStep`, transcript section E (`test-2.log`, `test-3.log`, EXIT 0) |
| exhaustion | kept-role document bound `StructuralSnapshotLimit` / `MaxRoleSwitchChars` (`src/core/ControlCommandsTrackRole.cpp:71-75`) | unchanged and untouched by this verdict; the cap was read, not exercised - no product edge in this finding touches it |
| audio thread | the switch runs on the UI/control thread; the object swap goes through `control::removeTrack` + `Track::create`, which take the engine's model lock themselves; no per-period code is on this path | nothing added, so no new work on the audio thread (see Self-check 4) |
| platforms | Qt 5.15 / MSVC / macOS | no code change, no new API |

## Commands run in this session (logs in the run's log folder)

| Log | Command | EXIT |
|---|---|---|
| `build-1.log` | `cmake --build <worktree>/build --target HybridTrackRoleGuiTest -- -j4` | 0 |
| `test-1.log` | `cd <worktree>/build/tests && ctest -R HybridTrackRoleGuiTest --output-on-failure` -> `1/1 Test #541: HybridTrackRoleGuiTest ... Passed` | 0 |
| `build-2.log` | `cmake --build <worktree>/build --target HybridTrackInstrumentRoleTest -- -j4` | 0 |
| `test-2.log` | `cd <worktree>/build/tests && ctest -R HybridTrackInstrumentRoleTest --output-on-failure` -> `1/1 Test #338: HybridTrackInstrumentRoleTest ... Passed` | 0 |
| `test-3.log` | `cd <worktree>/build/tests && ctest -R '^ControlHybridTrackRoleTranscript$' --output-on-failure` -> `1/1 Test #1023: ControlHybridTrackRoleTranscript ... Passed` | 0 |
| `feature-check-1.log` | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> eight rows PASS, `RESULT: PASS` (0 changed files at that point) | 0 |
| `feature-check-2.log` | the same gate command after this report was committed (`1 changed files`) -> eight rows PASS, `RESULT: PASS` | 0 |
| `submit-check-1.log` | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-neutral-row-actions-menu-assigns-005dcb217181` -> five rows PASS, five ASK items (answered below), `RESULT: PASS - submit` | 0 |
| `submit-check-2.log` | the same completion check after this report was committed -> five rows PASS, five ASK items, `RESULT: PASS - submit` | 0 |

## Self-check

Answers to the pre-submit ASK items for a FALSE-POSITIVE verdict with no product change.

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
   Not applicable: there is no product change (`git diff <base>..HEAD` holds this report only), so there is nothing to
   revert and `logs/fix.patch` does not exist. The three shipped tests that pin the disputed behaviour were rebuilt and
   run in this session instead: `test-1.log` (HybridTrackRoleGuiTest, EXIT 0), `test-2.log`
   (HybridTrackInstrumentRoleTest, EXIT 0), `test-3.log` (ControlHybridTrackRoleTranscript, EXIT 0).
2. **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
   None of the runs uses timing. `HybridTrackRoleGuiTest` builds the row's Actions menu by emitting `aboutToShow`,
   triggers the `QAction` by `objectName` and pumps the event loop for the queued command; the model is synchronised
   through the command's own return value and `undo_depth`. `HybridTrackInstrumentRoleTest` calls `track.set_role`
   directly. The transcript drives the real binary over the control socket and waits for each reply. No sleeps, no
   `QTest::qWait`, no threads.
3. **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
   consistent.** No file was changed, so there is no caller or sibling to reconcile. For completeness both paths into
   the disputed behaviour were read: the menu path (`src/gui/TrackRoleMenu.cpp:88-113`, which only invokes
   `track.set_role` through the registry) and the command path (`src/core/ControlCommandsTrackRole.cpp:328-346`), and
   both keep the row's name deliberately.
4. **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not
   hit other callers that legitimately exceed it.** Nothing changed, so no format, save path, limit or command table is
   touched; `feature_check-1.log` reports no new complexity or file-length item. The kept-role save format
   (`<neutraltrack><keptrole ...>`) and the switch bounds are untouched.
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
   Given in the table above: `src/core/ControlCommandsTrackRole.cpp:328`, `:334`, `:340-343`,
   `src/tracks/InstrumentTrack.cpp:1500`, `data/manual/index.html:273-275`, `docs/050-features/Q050-283.2.md:17-18`,
   and the shipped assertions at `tests/src/gui/HybridTrackRoleGuiTest.cpp:188`/`:231`,
   `tests/src/core/HybridTrackInstrumentRoleTest.cpp:244`/`:307-309`,
   `tests/control-hybrid-track-role-transcript.py:79`/`:84`/`:86`.

## Other findings

- This is the same patrol observation as cluster `gui-1129-session-neutral-row-actions-menu-assigns-34b5e30a245f`
  (control `050/m0-train-56`, same title and text). That cluster closed FALSE-POSITIVE with the same contract; the
  verdict here is re-derived from code and tests run in this session, not copied.
- The sweep's expectation text for this control ("an instrument track with the chosen instrument name") contradicts
  the manual and the feature record; the expectation, not the product, is what needs correcting.
- The `Restore` item's label uses the kept plug-in id (`bitinvader`, `tripleoscillator`) rather than the plug-in's
  display name (`BitInvader`): `src/gui/TrackRoleMenu.cpp:94` with `NeutralTrack::keptInstrumentPlugin()`. The feature
  record says "Restore <plug-in>" and the manual says "Restore", so this is within the contract; noted only because the
  sweep quoted the lower-case spelling as part of its observation.
