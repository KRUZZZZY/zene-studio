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

## Fix (rounds 1-3: GUI scoping, then producer + summary)
Rounds 1-2 scoped the rows but left two defects a reviewer found: "New Modulator..." created an unbound
modulator the scoped dialog then hid (create-then-act broken), and the summary line read whole-layer
totals. Round 3 fixes the producer and the summary, keeping the row scopes unchanged:
- `include/CommandListDialog.h:95` - `ListSpec` gains `rowScopeField`, `rowScopeValue`, `parentScopeKeys`:
  rows survive only while the child (or the parent's scope-keyed object) names the value.
- `src/gui/CommandListDialog.cpp:465` - `listRows` applies the scope; unscoped specs (every other list)
  pass through unchanged. `modulationLayerJson` is untouched, so `__transaction` before-snapshots stay whole.
- `src/gui/InstrumentCommandMenus.cpp:121,147` - `voiceModulators(track)` scopes by the child row's
  `trigger` (the modulator's source; `parentScopeKeys={"source"}`); `modulationAssignments(track)` scopes
  strictly by the route's `track`. An absent key names no track (a mixer-channel route has no `track`; a
  source without `trigger` follows none), so unbound and other-track modulators never show in this menu.
- `src/gui/InstrumentCommandMenus.cpp:143` - the "New Modulator..." extra passes fixed
  `{trigger: track, per_voice: true}`, so a dialog-created modulator is born in-scope, survives the
  post-create refresh, and is actionable in the same dialog in one undo step.
- `src/core/ControlCommandsModulator.cpp:128` (`layerSchema`) + `:202` (`createVoice`, extracted for the
  complexity gate) - `modulator.create` gains optional `trigger` (trk-<n>) and `per_voice`, resolved via
  `resolveInstrumentTarget` and refused exactly as `voiceSource` refuses a triggerless per-voice
  modulator (`ControlCommandsModulatorVoices.cpp:90`). Omitting both keeps today's unbound creation
  (ModulatorPanel, scripts). Born per-voice persists via the same source fields; `createVoice` runs
  before anything is added, so a refused create records nothing.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json` - the `modulator.create` entry regenerated
  (schema + description) from a live instance via the bridge's own tooling; only that entry differs
  (10 insertions, 1 deletion). The `ControlCommandsSnapshot` ctest passes.
- Summary: both scoped specs declare caps-only `summaryKeys` (`max_modulators` /
  `max_targets_per_modulator`); `modulator_count`/`driving` are gone, so the line can never read global
  totals (`include/CommandListDialog.h:95` documents the rule for future scoped specs).
- `include/CommandLists.h:128,129` and `docs/KNOWN-LIMITATIONS.md:2928` - comments updated to the scoped
  contract (previously documented as a known limitation, "lists every track's assignments").

Scope definition (documented in the two specs above): a modulator is the track's iff its source's
`trigger` names the track (MX-120's own binding); an assignment is the track's iff the route's `track`
names it. The song-global Modulators panel (`src/gui/ModulatorPanel.cpp:97`) is intentionally unscoped
and unchanged, and still creates unbound modulators.

## Regression test (`tests/src/gui/InstrumentSetupUiTest.cpp`, `tests/src/core/ControlModulatorCommandsTest.cpp`)
- New `modulationListsAreScopedToTheirTrack()`: tracks P/A/B (tripleoscillator), one unbound modulator,
  one per-voice-with-route on A, one on B, one mixer-channel route (racktest fixture effect on chain 1).
  Asserts A's `voiceModulators` has exactly A's modulator (not B's, not the mixer route's, not the
  unbound one), A's `modulationAssignments` has only rows with `track==A`, P's both lists are empty, and
  the summary carries no global totals.
- Reworked `perVoiceModulationIsAssignedEditedAndRemoved()`: drives the dialog's own "New Modulator..."
  extra (`runExtra(0)` + filled form), asserts the created modulator is born per-voice on the track,
  survives the refresh, and is acted on in the same dialog (assign/depth/remove) to the end.
- New `createCanBeBornPerVoiceOnATrack()` (core): triggerless `per_voice:true` refused InvalidArgs with
  nothing created; born-per-voice create succeeds and one undo removes it.

## Commands and EXIT codes (round 3 logs in .../new-p9-197.r3/logs/)
Rounds 1-2 (QSKIP removed, full hashes) are superseded; all commands below are round 3.
- RED (tests written, product untouched): build EXIT=0; `perVoiceModulationIsAssignedEditedAndRemoved` FAIL at :789 (created modulator not in-scope), `modulationListsAreScopedToTheirTrack` FAIL at :894 (summary still global) - EXIT=2 (`test-red2.log`).
- GREEN: build EXIT=0; both GUI tests PASS (`test-green2.log`); core `createCanBeBornPerVoiceOnATrack` PASS.
- 4b reversal proof: `git diff HEAD -- src/core/ControlCommandsModulator.cpp src/gui/InstrumentCommandMenus.cpp include/CommandListDialog.h > fix-r3-all.patch` EXIT=0; `git apply -R fix-r3-all.patch` EXIT=0, rebuild EXIT=0, GUI tests EXIT=2 (`test-4b-red2.log`), core test EXIT=1 with "args: unexpected property 'per_voice'" (`test-4b-red2-core.log`); `git apply fix-r3-all.patch` EXIT=0, rebuild EXIT=0, family GREEN.
- Family: `ctest -R "InstrumentSetupUiTest|ControlModulatorCommandsTest|ControlCommandsSnapshot" --output-on-failure` from `build/tests` EXIT=0, 3/3 passed (`test-family2.log`).
- Snapshot regen: `python3 tools/mcp-zene-control/snapshot_commands.py --from-file <dump from live built binary>` EXIT=0 (`regen-snapshot.log`); applied only the `modulator.create` entry (the full regen also carried 21 unrelated stale entries from the base snapshot - discarded).
- Screenshot: `ZENE_UI_SHOT_DIR=.../logs/shots ./InstrumentSetupUiTest modulationListsAreScopedToTheirTrack` EXIT=0 (`test-shot2.log`); opened the PNG - A's list shows 1 row ("on A", trigger trk-3) and the summary reads only "1 item(s) Max modulators: 16". sha256 42c2628f82af079615c83c5af67305aeb5c13fe79475ec24e53a068dce10a7c6.
- Gates: `python3 feature_check.py <worktree>` EXIT=0, RESULT: PASS (`feature-check2.log`). (First run FAILED complexity: registerCreate CCN 11 - fixed by extracting `createVoice`.)
- Commits: round-1 fix `ac6d905c7`, round-3 fix+report committed after this update (hash in proof.json).

## Self-check
- ? Regression test FAILS reverted / PASSES with fix: round-3 4b above - reverted: GUI EXIT=2, core EXIT=1 (`test-4b-red2*.log`); applied: family EXIT=0 (`test-family2.log`), rebuilds EXIT=0. No new test contains a skip of any kind (hard `QVERIFY2`); pre-existing skips are base code, untouched.
- ? Deterministic, no timing/sleeps/races: dialogs and the create form are driven synchronously (`runExtra` + `fillAndRun`); the layer is built by direct command invokes. No sleeps, no clock, no thread.
- ? Fix at the cause, every caller/sibling checked: the two specs are the only funnel (`ShellCommandMenus.cpp:269`, `DeviceActionMenu.cpp:139` -> `InstrumentCommandMenus::populate`), so both surfaces are fixed with no caller changes. `modulator.create`'s other callers (ModulatorPanel.cpp:426, scripts, tests) omit the new optional args and keep today's unbound creation - `ControlModulatorCommandsTest` (12 cases) passes unchanged. The song-global Modulators panel and DevicePanel reads are untouched. `modulationLayerJson` untouched, so undo/journal snapshots stay complete; the born-per-voice create is one undo step (proven in the core test).
- ? No collateral damage: the only command-surface change is two OPTIONAL arguments on an existing command (no id added/removed; `ControlCommandsSnapshot` passes with the regenerated entry). Old projects load identically - persisted trigger/per_voice fields already existed. Summary keys on the two scoped specs now show caps only; every other list's summary is unchanged.
- ? ALREADY-FIXED / FALSE-POSITIVE: not applicable - verdict is FIXED with the RED/GREEN evidence above.
- ? Sibling commands in the changed file (`ControlCommandsModulator.cpp` + its two sibling files), each checked: `modulator.create` - changed (optional trigger/per_voice, born-in-scope, one undo step). `modulator.voice_set` (`ControlCommandsModulatorVoices.cpp:142`) - UNCHANGED and the precedent `createVoice` mirrors; its "Not Per-Voice" list action still hides a modulator from the scoped list by design (it leaves the track's scope). `modulator.trigger_set` (`ControlCommandsModulatorTools.cpp`) - sets triggerTrack alone (MX-121, not perVoice); a trigger_set on a track's modulator brings it into that track's scoped list the same way - consistent, untouched. `modulator.remove` - untouched; its list action works on scoped rows. `modulator.rate_set` - untouched (shape/rate edits; the Modulators panel's path). `modulator.depth_set`/`per_sample_set`/`target_remove`/`target_set` (`ControlCommandsModulatorRoutes.cpp`) - untouched; they operate by modulator id + route index, unaffected by list visibility. `modulator.instrument_target_set` - untouched; creates the route.track the assignments list scopes by. `modulator.formula_set` (`ControlCommandsModulatorTools.cpp`) - untouched (source formula, orthogonal to scope). `modulator.get_state` - untouched (returns the whole layer; scoping stays GUI-side so `__transaction` snapshots remain complete).

## Other findings
- The base `commands_snapshot.json` was stale in 21 unrelated entries (vca.*, comp.select_group, app.tasks, ... - this branch's binary already differed at the base commit). The regeneration carried them; only `modulator.create` was taken from it. Refreshing the rest is a separate lane's job.
