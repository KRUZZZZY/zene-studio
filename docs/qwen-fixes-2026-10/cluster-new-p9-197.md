FIXED

# new-p9-197 - per-track modulation menus list global state

## Verdict
REAL. Both per-track lists opened with the whole song's modulation layer: `voiceModulators(track)` and
`modulationAssignments(track)` in `src/gui/InstrumentCommandMenus.cpp` called `modulator.get_state` with
default (empty) `listArgs`, while sibling specs (`outputBuses`:67, `midiParts`:83, `layerZones`:99) passed
`where{{"target", track}}`. `modulator.get_state` (`src/core/ControlCommandsModulator.cpp:180`) declares an
empty args schema and returns `modulationLayerJson(songModulationLayer().layer())` - the whole layer - and
`listRows` (`src/gui/CommandListDialog.cpp`) flattened every modulator/route with no row filtering, so a
dialog titled for one track showed and acted on other tracks' modulators and routes.

## Fix (GUI-side scoping; no command-surface or saved-project change)
- `include/CommandListDialog.h:95` - `ListSpec` gains `rowScopeField`, `rowScopeValue`, `parentScopeKeys`:
  rows survive only while the child (or the parent's scope-keyed object) names the value.
- `src/gui/CommandListDialog.cpp:435` - `listRows` applies the scope; unscoped specs (every other list)
  pass through unchanged. `modulationLayerJson` is untouched, so `__transaction` before-snapshots stay whole.
- `src/gui/InstrumentCommandMenus.cpp:121,142` - `voiceModulators(track)` scopes by the child row's
  `trigger` (the modulator's source; `parentScopeKeys={"source"}`); `modulationAssignments(track)` scopes
  strictly by the route's `track`. An absent key names no track (a mixer-channel route has no `track`; a
  source without `trigger` follows none), so unbound and other-track modulators never show in this menu.
- `include/CommandLists.h:128,129` and `docs/KNOWN-LIMITATIONS.md:2928` - comments updated to the scoped
  contract (previously documented as a known limitation, "lists every track's assignments").

Scope definition (documented in the two specs above): a modulator is the track's iff its source's
`trigger` names the track (MX-120's own binding); an assignment is the track's iff the route's `track`
names it. The song-global Modulators panel (`src/gui/ModulatorPanel.cpp:97`) is intentionally unscoped
and unchanged. Creation path: "Make a Modulator Per-Voice..." (menu, `InstrumentCommandMenus.cpp:196`)
binds a fresh modulator to the track so it then appears in "Modulators..."; the list's own
"New Modulator..." extra creates an unbound one that appears in the Modulators panel, not this list.

## Regression test (`tests/src/gui/InstrumentSetupUiTest.cpp`)
- New `modulationListsAreScopedToTheirTrack()`: tracks P/A/B (tripleoscillator), one unbound modulator,
  one per-voice-with-route on A, one on B, one mixer-channel route (racktest fixture effect on chain 1).
  Asserts A's `voiceModulators` has exactly A's modulator (not B's, not the mixer route's, not the
  unbound one), A's `modulationAssignments` has only rows with `track==A`, and P's both lists are empty.
- Reworked `perVoiceModulationIsAssignedEditedAndRemoved()`: binds the fresh modulator per-voice on the
  track (the menu's own command) before opening the list, then the existing list-driven flow runs.

## Commands and EXIT codes (round 2 logs in .../new-p9-197.r2/logs/)
Round 1 was sent back by the external check: it flagged the QSKIP added to the new test and truncated
sha256 values in proof.json. Round 2 removes that skip (hard `QVERIFY2` - the module is built here) and
re-proves RED/GREEN with full hashes. All commands below are round 2.
- Build: `cmake --build build --target InstrumentSetupUiTest zene -j4` EXIT=0 (`build-1.log`), final rebuild EXIT=0 (`build-4b-green.log`).
- 4b reversal proof: `git diff be86a89e2f HEAD -- include/CommandListDialog.h include/CommandLists.h src/gui/CommandListDialog.cpp src/gui/InstrumentCommandMenus.cpp > fix-base.patch` EXIT=0; `git apply -R fix-base.patch` EXIT=0, rebuild EXIT=0, `QT_QPA_PLATFORM=offscreen ./InstrumentSetupUiTest modulationListsAreScopedToTheirTrack` EXIT=1, FAIL at line 884 (`test-4b-red.log`); `git apply fix-base.patch` EXIT=0, rebuild EXIT=0, same test EXIT=0 (`test-4b-green.log`).
- Family: `ctest -R InstrumentSetupUiTest --output-on-failure` from `build/tests` EXIT=0 (`test-family.log`).
- Screenshot: `ZENE_UI_SHOT_DIR=.../logs/shots ./InstrumentSetupUiTest modulationListsAreScopedToTheirTrack` EXIT=0 (`test-shot.log`); opened the PNG - A's list shows 1 row ("on A", trigger trk-3). sha256 a066aed5ce6e8a0dc11d235f269ebf2f73c94ab2066151cfa30c3ede5a809ec3.
- Gates: `python3 feature_check.py <worktree>` EXIT=0, RESULT: PASS (`feature-check.log`).
- Commit: fix in `ac6d905c7b24c8a579948b8b17ea581b29dd4b87`; round-2 report/test fix committed after this update (hash in proof.json).

## Self-check
- ? Regression test FAILS reverted / PASSES with fix: 4b above - reverted EXIT=1 (`test-4b-red.log`), applied EXIT=0 (`test-4b-green.log`), both rebuilds EXIT=0. The new test contains no QSKIP/QEXPECT_FAIL/skip of any kind (hard `QVERIFY2` on the module); the pre-existing skips at lines 346-438 and 763 are base code, untouched.
- ? Deterministic, no timing/sleeps/races: dialogs are constructed synchronously and read synchronously; the layer is built by direct command invokes. No sleeps, no clock, no thread. The only seam is the synchronous `CommandListDialog` construction the existing tests already use.
- ? Fix at the cause, every caller/sibling checked: the two specs are the only funnel (`ShellCommandMenus.cpp:269`, `DeviceActionMenu.cpp:139` -> `InstrumentCommandMenus::populate`), so both surfaces are fixed with no caller changes. Siblings `outputBuses`/`midiParts`/`layerZones` already scoped via `listArgs` and are untouched. The song-global `ModulatorPanel.cpp:97` and `DevicePanel.cpp:380,479` `get_state` reads are untouched. `modulationLayerJson` untouched, so undo/journal snapshots stay complete.
- ? No collateral damage: no command gained/lost arguments (no snapshot move), no project data changed; filtering is GUI-visibility only - an unscoped spec's rows are byte-identical to before. The one behavioural change is the documented one: an unbound modulator no longer appears in a track's list until bound to that track (via the menu's existing "Make a Modulator Per-Voice..." entry).
- ? ALREADY-FIXED / FALSE-POSITIVE: not applicable - verdict is FIXED with the RED/GREEN evidence above.

## Other findings
- The summary line of a scoped list still reads the unfiltered totals (`modulator_count: 4`, `driving: 3`
  in the screenshot) because `summaryKeys` come from the whole-layer result; the row count ("1 item(s)")
  is the scoped figure. Out of scope for this fix.
