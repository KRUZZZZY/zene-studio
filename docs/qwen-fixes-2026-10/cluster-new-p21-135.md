FALSE-POSITIVE

# new-p21-135: DeviceCard Spec raw Effect*/InstrumentTrack* vs undo recreating a device

## Verdict and evidence

The finding read `DeviceCard`/`Spec` in isolation. The owner, `DevicePanel`,
already invalidates cards synchronously on every chain-mutation and
instrument/track-deletion path, always before the device is deleted. No product
code was changed; a deterministic regression pinning that invariant was added.

- `include/DevicePanel.h:80-81` - `Spec` does keep the raw pointers cited:
  `Effect* effect = nullptr;` / `InstrumentTrack* instrumentTrack = nullptr;`,
  copied into the card at `src/gui/shell/DeviceCard.cpp:199-201`.
- `src/gui/shell/DevicePanel.cpp:274-275` - the panel connects
  `EffectChain::dataChanged` and `EffectChain::aboutToClear` synchronously to
  `dropLeavingCards()` + `scheduleRebuild()`.
- `src/gui/shell/DevicePanel.cpp:226-239` (`dropLeavingCards`) retires every
  card whose effect's `effectChain()` is null/clearing/no longer in
  `chain->effects()`; `retire()` at `:206-213` calls `closeEditor()`, removes
  the widget from the layout, hides it and `deleteLater()`s it - the card
  leaves the row before its device is deleted. `collectReusable()` (`:413-424`)
  only iterates layout widgets, so a retired card is never a reuse candidate.
- Effect paths signal before deletion: `EffectChain::removeEffect()`
  (`src/core/EffectChain.cpp:329-345`) erases, `setEffectChain(nullptr)`, then
  `emit dataChanged()`; `clear()` (`:554`) emits `aboutToClear()` before the
  delete loop (`:567-571`); `loadSettings()` (`:203`, `:252-254`, `:273`)
  clears first, pushes newly instantiated effects, then emits `dataChanged()`.
  `EffectChain::~EffectChain()` (`:150-153`) is `clear()`. Callers delete after
  the signal: `src/core/ControlCommandsPlugin.cpp:384-387`
  (`detachEffect` then `deleteLater`) and `src/core/ScriptDawEdit.cpp:269-270`.
- Instrument path: `DevicePanel.cpp:294-297` drops instrument cards on
  `InstrumentTrack::instrumentChanged` and on the current instrument's
  `QObject::destroyed`. Non-reuse loads destroy then emit
  (`src/tracks/InstrumentTrack.cpp:1496` vs `:1504`, `:1343/:1348`);
  `destroyInstrument()` (`:252-258`) deletes after `aboutToBeDestroyed`.
  The `reuseInstrument` path (`:1337-1339`) restores in place and emits
  nothing - correctly keeping the card. Whole-track deletion is covered by
  `track QObject::destroyed -> dropCards()` at `DevicePanel.cpp:290`.
- Rebuild reuse is keyed by the live device pointer: `cardKey`
  (`DevicePanel.cpp:108-112`) formats `reinterpret_cast<quintptr>(device)`,
  so a recreated device never reuses the old card; leftovers are retired at
  `:447-449`. `poll()` (`:493-498`) refreshes only `m_cards` row widgets, with
  the comment that a dropped card's device "may be gone already"; `describe()`
  (`:501-513`) dereferences `spec().effect` for row cards only.
- History: `bcac7c05ce` (introduced `dropLeavingCards`) is an ancestor of the
  reported revision `ddb134a507` and of this branch's HEAD
  (`git merge-base --is-ancestor` EXIT 0 in both cases) - the invalidation
  existed when the finding was filed.

Unguarded dereferences cited in the brief (`DeviceCard.cpp:450` `syncHeader`,
`:412` `openEffectDialog`, `DeviceCardState.cpp:186` `stateOf`) all rely on
this invariant; their existing null checks test the spec field, not liveness,
so they cannot catch a dangling pointer if a future deletion path bypasses
the signals above. That is a maintenance invariant, not a present defect:
every current deletion path was checked (above) and signals first. A
`QPointer` hardening was considered and not made: it would change `Spec`
semantics for all callers (panel, tests at `tests/src/gui/PinConnectorTest.cpp:239`,
`WidePinRoutingGuiTest.cpp:162`, `DevicePanelTest.cpp:1579/1613`) and risks the
in-place reuse/restore behaviour for no live bug. Keeping deletions on the
GUI thread under the model-change guard is unchanged.

First test run failed at the fx-id compare (fx ids renumber after removal, by
design - `plugin.unload` computes the index by `find`, `ControlCommandsPlugin.cpp:366-368`);
the test now compares live-device identity (QPointer liveness + chain
membership), never a freed address.

## Regression test

In `tests/src/gui/DevicePanelTest.cpp` (existing registered target):

- `undoRecreatingADeviceGetsAFreshCardNotTheOldOne` (`:1254`) - captures
  `QPointer<DeviceCard>` old card and `QPointer<Effect>` before
  `plugin.unload`; asserts the row is empty synchronously, old card and old
  device null after `DeferredDelete`; after `control.undo` asserts the fresh
  card draws the chain's re-instantiated device and the old card stays null.
- `theDevicePanelDrawsTheChainAndTheModulatorBesideIt` (`:1237`-ish) - gained
  `QPointer` liveness checks on the removed device/card around unload+undo.

RED proof: temporarily disabling the synchronous retirement in
`dropLeavingCards` (patch saved as `red-panel.patch`, applied with
`git apply`, reverted with `git apply -R` EXIT 0) makes both tests fail at
the immediate row-size check (actual 2/expected 1; actual 1/expected 0).
With the shipped code both pass. No sleeps, timers or threads.

## Commands and EXIT codes

All output in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-135.r1/logs/`.

| Command | EXIT | Log |
|---|---|---|
| `cmake --build build --target DevicePanelTest -j4` (first build) | 0 | `build-1.log` |
| `ctest -R '^DevicePanelTest$' --output-on-failure` (from `build/tests`, first new test; fx-id compare) | 8 | `test-1.log` |
| `cmake --build build --target DevicePanelTest -j4` | 0 | `build-3.log` |
| `ctest -R '^DevicePanelTest$' --output-on-failure` (corrected test, shipped code) | 0 | `test-3.log` |
| `git diff -- src/gui/shell/DevicePanel.cpp > red-panel.patch` | 0 | `red-panel.patch` |
| `cmake --build build --target DevicePanelTest -j4` (retirement disabled) | 0 | `build-4-red.log` |
| `ctest -R '^DevicePanelTest$' --output-on-failure` (retirement disabled) | 8 | `test-4-red.log` |
| `git apply -R red-panel.patch` | 0 | (stdout only) |
| `python3 feature_check.py <worktree>` | 0 (8/8 PASS) | `gate-1-feature-check.log` |
| `cmake --build build --target DevicePanelTest -j4` (final) | 0 | `build-5-final.log` |
| `ctest -R '^DevicePanelTest$' --output-on-failure` (final) | 0 | `test-5-final.log` |

One combined build+test command timed out at the harness limit while queued
behind the shared build guard (`build-2.log` empty); rerun separately as above.

## Scope checks

- No product file changed (net diff: test + registration only). No saved data,
  load path, control command, or audio-thread behaviour changed.
- Registration: `tests/upstream-modifications.txt` gained one line for
  `tests/src/gui/DevicePanelTest.cpp` (inherited file), same commit; file
  ends with a newline. Gates pass (above).

## Self-check

- Verdict FALSE-POSITIVE backed by file:line evidence in this session (panel
  invalidation, signal-before-delete in removeEffect/clear/loadSettings,
  instrument/track destruction handlers, pointer-keyed reuse, commit ancestry).
- Regression fails without the invalidation (test-4-red, EXIT 8) and passes
  with it (test-3/test-5-final, EXIT 0). Deterministic: socket commands +
  `processEvents`/`DeferredDelete`, no timing.
- Fix at the cause: there is no live defect to fix; the test pins the existing
  contract. No collateral change (no product diff).
- `feature_check.py`: 8/8 PASS, EXIT 0 (`gate-1-feature-check.log`).
- GUI harness: `DevicePanelTest` is the existing GUI test target driving the
  real widget over the control socket; no product GUI entry point changed, so
  no screenshot is applicable (test-only change under `tests/`).

## Other findings

- The invariant is not type-enforced: any future path deleting an
  `Effect`/`Instrument` without going through `EffectChain::removeEffect`/
  `clear`/`loadSettings` or `InstrumentTrack` destroy+`instrumentChanged`/
  track-destroyed would revive a use-after-free at `DeviceCard.cpp:450/412`
  and `DeviceCardState.cpp:186`. Noted for a future hardening pass; not
  changed here.
