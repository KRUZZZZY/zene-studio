FIXED

# gui-1201-session-neutral-row-actions-menu-assigns-005dcb217181 - a fresh instrument assignment names the row after the instrument

## Round 2: the owner's expectation is the criterion

Round 1 closed this finding FALSE-POSITIVE on the contract documented in the manual and pinned by the shipped tests.
That verdict was sent back: the owner's expected use for the control is that the row shows the chosen instrument's
name after **Assign instrument**, and that expectation is the acceptance criterion. This round implements it: the row's
own name no longer survives a *fresh* assignment, the *restore* path still carries the row's current name, and every
expectation that pinned the old behaviour is reconciled instead of weakened.

## The fix, at the cause

`src/core/ControlCommandsTrackRole.cpp:328-343` - `switchToInstrument` no longer re-applies the neutral row's name
after loading the plug-in. `InstrumentTrack::loadInstrument` already names the track after the plug-in it loads
(`src/tracks/InstrumentTrack.cpp:1500`, `setName(m_instrument->displayName())`), so a fresh assignment now ends with
that name ("BitInvader", "TripleOscillator"). The `const QString rowName` capture and `setName(rowName)` are gone; the
load is otherwise unchanged.

What deliberately does **not** change:

| Path | Behaviour (unchanged unless named above) |
|---|---|
| restore a kept role (`keptInstrumentRow`, `:337`) | the kept instrument comes back with the row's **current** name carried over it (`carryRow`, `:103`), so a rename made while neutral still wins - the `HybridTrackInstrumentRoleTest` "Renamed while neutral" case keeps asserting `Hook`. |
| instrument -> neutral (`switchToNeutral`, `:347-357`) | the neutral row keeps the whole instrument track, so it keeps the name the instrument gave the row. |
| the row's other fields | id, position, mute/solo, colour, height and folder still cross the switch in the row's own XML (`isRowAttribute`, `:87`; `carryRow`, `:103`). |
| one undo step | the before-document holds the old name, the after-document the instrument's, so undo gives the neutral row back as "QA Row" and redo the instrument row. |

The command's own words were reconciled with the behaviour: the description (`:458-466`), the transaction payload
text (`mechanismText`, `:362-369`), the file header (`:32-34`), the user manual (`data/manual/index.html:274,278`) and
the feature record (`docs/050-features/Q050-283.2.md:18,46-48`).

`tools/mcp-zene-control/zene_control/commands_snapshot.json` was regenerated from this worktree's rebuilt `zene` with
the bridge's own generator (`snapshot-1.log`): 940 ids before and after, none added or removed, so the
ControlCommandsSnapshot surface is unchanged; only `track.set_role`'s description, `captured_at` and the recorded
instance provenance are refreshed (see "Other findings" for five descriptions that were already stale at the base).

## Test matrix

| Path | What could break | Test (ran this session) | Result |
|---|---|---|---|
| normal: neutral -> instrument, fresh | the row takes the plug-in's display name; id, index, mute, folder kept; every other row unchanged | `HybridTrackRoleGuiTest::assignInstrumentNamesTheRowAfterTheInstrument` (menu), `HybridTrackInstrumentRoleTest::assigningAnInstrumentKeepsIdPositionAndProject` (command), transcript section A (socket) | PASS (`test-3`, `test-4`, `test-6`) |
| restore: instrument -> neutral -> instrument | the kept role keeps the row's current name, clips and plug-in; a rename while neutral wins | `HybridTrackRoleGuiTest::makeNeutralAndRestoreFromTheRowMenu`, `HybridTrackInstrumentRoleTest::switchingBackToNeutralKeepsTheInstrumentRole`, transcript C/D | PASS (`test-3`, `test-4`, `test-6`) |
| undo / redo | one step per switch; undo of the assignment gives "QA Row" back, redo the instrument's name | new GUI case (three undos + redo), `HybridTrackInstrumentRoleTest::aSwitchIsOneUndoStepThatKeepsTheRow` (`:268` "Idea" after undo, `:276` the instrument name after redo) | PASS |
| failure / refusals | no instrument named, unknown plug-in, already neutral, a sample track, a different plug-in than the kept one: typed refusals, nothing changes, no step | `HybridTrackInstrumentRoleTest::badRequestsAreRefusedWithoutAStep`, transcript section E | PASS |
| reconfiguration (save/load) | the assignment persists as a plain instrument track; the kept role round-trips and restores under the row's current name | `HybridTrackInstrumentRoleTest::theKeptRoleRoundTripsThroughSaveAndLoad`, GUI save/load case, transcript D | PASS |
| exhaustion | the kept-role and switch bounds (`MaxKeptRoleChars`, `MaxRoleSwitchChars`, `:71-75`) are untouched; no new limit | — unchanged, not exercised (no product edge in this finding reaches it) | n/a |
| audio thread | nothing new: the switch is UI/control-thread work through `control::removeTrack` + `Track::create`, and the change only drops a rename after `loadInstrument` | static reading of the function; no per-period code touched | n/a |
| platforms | no new API, no Qt-6-only call, no filesystem use | built and run on this box; no change to build files | PASS |

## RED -> GREEN, with the product change reversed (step 4b)

| Step | Log | Command | EXIT |
|---|---|---|---|
| write the patch | `fix.patch` | `git diff -- src/core/ControlCommandsTrackRole.cpp > <logs>/fix.patch` | 0 |
| reverse it | `fix.patch` | `git apply -R <logs>/fix.patch` | 0 |
| rebuild | `build-5-reversed.log` | `cmake --build <worktree>/build --target HybridTrackRoleGuiTest -- -j4` (`BUILD_EXIT=0`) | 0 |
| run | `test-7-reversed-red.log` | `cd <worktree>/build/tests && ctest -R '^HybridTrackRoleGuiTest$' --output-on-failure` (`CTEST_EXIT=8`) - `assignInstrumentNamesTheRowAfterTheInstrument` FAILs: actual `"QA Row"`, expected `"TripleOscillator"`; the two reconciled cases FAIL the same way | 8 |
| re-apply | `fix.patch` | `git apply <logs>/fix.patch` | 0 |
| rebuild | `build-6-restored.log` | `cmake --build <worktree>/build --target HybridTrackRoleGuiTest zene -- -j4` (`BUILD_EXIT=0`) | 0 |
| run | `test-8-restored-green.log` | `cd <worktree>/build/tests && ctest -R '^HybridTrackRoleGuiTest$' --output-on-failure` (`CTEST_EXIT=0`) | 0 |

Before the fix, the same two test files were RED at their source (`test-1-red.log`, `test-2-red.log`): the menu case
failed with `"QA Row"` vs `"TripleOscillator"`, the command case with `"Idea"` vs `SynthName` - the reported defect.

## Expectations reconciled (no assertion removed or weakened)

| File:line | Before | Now | Why |
|---|---|---|---|
| `tests/src/gui/HybridTrackRoleGuiTest.cpp:189` | name `Idea` after Assign instrument > TripleOscillator | `TripleOscillator` | the owner's criterion; the same row, id and index are still asserted |
| `tests/src/gui/HybridTrackRoleGuiTest.cpp:232` | name `Idea` after Restore on a reloaded project | `TripleOscillator` | the neutral row kept the name the instrument gave it; Restore carries the row's current name |
| `tests/src/gui/HybridTrackRoleGuiTest.cpp:236-283` | - | new menu-driven case: Assign instrument -> Make neutral -> Restore -> three undos -> redo, each with its name | the requested assignment/make-neutral sequence through the real Actions menu |
| `tests/src/core/HybridTrackInstrumentRoleTest.cpp:246` | name `Idea` after `track.set_role` | `SynthName` (`TripleOscillator`, `:64`) | command path follows the same contract |
| `tests/src/core/HybridTrackInstrumentRoleTest.cpp:276` | name `Idea` after redo | `SynthName` | redo replays the after-document, which carries the instrument's name |
| `tests/src/core/HybridTrackInstrumentRoleTest.cpp:268` | `Idea` after undo | unchanged | undo restores the before-document, the row's own name - now pinned as such |
| `tests/control-hybrid-track-role-transcript.py:79,86,107` | `Idea` after the switch / redo / restore | `TripleOscillator` | the agent surface; the docstring says so too (`:8-10`) |
| `tests/control-hybrid-track-role-transcript.py:84` | `Idea` after undo | unchanged | undo keeps the row's own name |

## Commands run this session (logs in `<logs>`, this run's log folder)

| Log | Command | EXIT |
|---|---|---|
| `build-1.log` | `cmake --build <worktree>/build --target HybridTrackRoleGuiTest -- -j4` | 0 |
| `build-2.log` | `cmake --build <worktree>/build --target HybridTrackInstrumentRoleTest -- -j4` | 0 |
| `test-1-red.log` | `cd <worktree>/build/tests && ctest -R HybridTrackRoleGuiTest --output-on-failure` -> 2 passed, 3 failed (name mismatches) | 8 |
| `test-2-red.log` | `cd <worktree>/build/tests && ctest -R HybridTrackInstrumentRoleTest --output-on-failure` -> 2 name failures | 8 |
| `build-3-green.log` | `cmake --build <worktree>/build --target HybridTrackRoleGuiTest HybridTrackInstrumentRoleTest zene -- -j4` | 0 |
| `test-3-green.log` | `ctest -R HybridTrackRoleGuiTest` -> `1/1 Passed` | 0 |
| `test-4-green.log` | `ctest -R HybridTrackInstrumentRoleTest` -> `1/1 Passed` | 0 |
| `test-5-green.log` | `ctest -R '^ControlHybridTrackRoleTranscript$'` -> `1/1 Passed` (real binary, control socket) | 0 |
| `build-4-family.log` | `cmake --build <worktree>/build --target HybridTrackGuiTest HybridTrackRoundTripTest ReversibilityContractTest StableTrackIdsTest -- -j4` | 0 |
| `test-6-family.log` | `ctest -R '^(HybridTrackRoleGuiTest|HybridTrackInstrumentRoleTest|HybridTrackRoundTripTest|HybridTrackGuiTest|ReversibilityContractTest|StableTrackIdsTest|ControlCommandsSnapshot|ControlHybridTrackRoleTranscript)$'` -> `8/8 Passed` | 0 |
| `snapshot-1.log` | `python3 <logs>/capture_snapshot.py` (starts `build/zene` through `tests/control_socket_harness.py`, then `python3 tools/mcp-zene-control/snapshot_commands.py --socket <sock> --lane <worktree>`) (`SNAPSHOT_EXIT=0`) | 0 |
| `snapshot-diff.log` | `python3 <logs>/diff_snapshot.py` -> 940 ids, 0 added, 0 removed, 6 descriptions changed (one is this fix) | 0 |
| `feature-check-1.log` | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> eight rows PASS, `RESULT: PASS` (8 changed files, before the commit) | 0 |
| `feature-check-2.log` | the same gate after the fix and report were committed -> eight rows PASS, `RESULT: PASS` | 0 |
| `submit-check-1.log` | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-neutral-row-actions-menu-assigns-005dcb217181` -> five rows PASS, five ASK items (answered in Self-check), `RESULT: PASS - submit` | 0 |
| `submit-check-2.log` | the same completion check on the committed tree -> `RESULT: PASS - submit` | 0 |

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Proven above:
   `git apply -R <logs>/fix.patch` (EXIT 0), rebuild (`build-5-reversed.log` BUILD_EXIT=0), ctest
   (`test-7-reversed-red.log` CTEST_EXIT=8: `assignInstrumentNamesTheRowAfterTheInstrument` actual `"QA Row"`,
   expected `"TripleOscillator"`), `git apply <logs>/fix.patch` (EXIT 0), rebuild (`build-6-restored.log`
   BUILD_EXIT=0), ctest (`test-8-restored-green.log` CTEST_EXIT=0).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** The new case drives the real widget: the
   Actions menu is built by emitting `aboutToShow`, the `QAction` is found by objectName and `trigger()`ed (the same
   helper the shipped cases use), and the queued command is drained with two `QCoreApplication::processEvents()`
   calls - the model is then read synchronously. No `QTest::qWait`, no sleeps, no threads, no timestamps. The core
   case and the transcript are equally event-free: direct command calls / bounded socket replies.
3. **The fix is at the cause and complete: every caller and sibling checked.** `switchToInstrument` has one caller
   (`setRole`, `src/core/ControlCommandsTrackRole.cpp:400`); the GUI (`src/gui/TrackRoleMenu.cpp:88-124`) only invokes
   `track.set_role`, so the menu needed no product change. The sibling path `switchToNeutral` and the kept-role
   restore (`keptInstrumentRow`, `carryRow`) are untouched and still carry the row's current name - pinned by
   `HybridTrackInstrumentRoleTest:307-312` (`Hook`). Undo/redo keep their single step (`recordSwitch` unchanged) and
   both directions are pinned by the new GUI case's three undos plus redo. Other `track.*` commands
   (`track.rename`, `track.add`, `track.get_state`, ...) are not on this path and their tests (`StableTrackIdsTest`,
   `HybridTrackRoundTripTest`, `ControlCommandsSnapshot`) pass.
4. **No collateral damage: old projects and saved data load as before; no limit or check added.** The save format is
   untouched (the fresh path writes an ordinary instrument track; the kept-role element and `<keptlinks>` are
   unchanged), `HybridTrackRoundTripTest`, `HybridTrackGuiTest`, `HybridTrackInstrumentRoleTest` and the transcript's
   save/reopen section pass; `badRequestsAreRefusedWithoutAStep` still passes; the switch bounds are unchanged.
5. **Realtime, undo and commands.** No audio-path code is touched (this is the UI/control-thread role switch), no
   command was added, and the undo step count stays one per switch (asserted by
   `HybridTrackInstrumentRoleTest::aSwitchIsOneUndoStepThatKeepsTheRow` and the new GUI case's undo walk).
6. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
   it.** Not applicable this round - the verdict is FIXED. The shipped behaviour is
   `src/core/ControlCommandsTrackRole.cpp:341` (`loadInstrument` runs, no rename after it) with the kept-role branch
   at `:337`; round 1's contract evidence stays in its superseded commit for the record.

## Other findings

- Regenerating the snapshot with the bridge's own generator also refreshed five command descriptions that were
  **already stale at the branch base** - `mastering.list_candidates`, `mastering.run`, `revisions.compare`,
  `revisions.list`, `revisions.restore` (drift from other lanes, not from this fix). The generator rewrites the whole
  surface, which is why they appear in the diff; ids and the surface hash are unchanged (940/940, 0 added, 0 removed,
  `snapshot-diff.log`).
- Round 1's report (same file, previous commit) recorded a FALSE-POSITIVE verdict with the then-current documented
  behaviour; it is superseded by this round, which follows the owner's expectation.
- The `Restore` menu label still uses the kept plug-in id (`Restore bitinvader`, `src/gui/TrackRoleMenu.cpp:94`)
  rather than the display name; the feature record and manual say "Restore <plug-in>", and the finding's own expected
  text quotes that spelling, so it is left as it is.
