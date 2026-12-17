FALSE-POSITIVE

# cluster new-p17-53 — Instrument cards always report themselves enabled

The finding claimed an instrument card reports `enabled: true` unconditionally
(`src/gui/shell/DevicePanel.cpp`, historical line 499, now 510) even when the
instrument is bypassed from its card or with `plugin.bypass`. No such bypass
state exists: instruments have no enabled/bypass model anywhere in the code,
no card power button, no menu bypass entry, and `plugin.bypass` explicitly
refuses `"inst"`. The null-effect fallback `true` in `describe()` therefore
reports the only state a loaded instrument can have (on — its card exists only
because an instrument is loaded); effects, which can be bypassed, are read live
on the same line. Implementing a real instrument bypass would be a feature
(persisted/journallable model, inverse transaction, card button, save/load),
not a one-line `describe()` fix, and substituting track mute would diverge from
`Effect::isEnabled()` semantics (`include/Effect.h:195-198` reads only the
effect's own `m_enabledModel`, ignoring track mute).

## Evidence (every claim verified by reading the code this session)

- `src/gui/shell/DevicePanel.cpp:510` — `describe()` literally: `"enabled", card->spec().effect == nullptr || card->spec().effect->isEnabled()` (effects live, instruments unconditional). `:511` likewise reports `processing` only for effects.
- `src/gui/shell/DevicePanel.cpp:322-327` — `addInstrumentCard()` sets `spec.plugin = "inst"` and `spec.instrumentTrack = track`, never `spec.effect`/`spec.enabled`; contrast `:369` in `addChain()`, `spec.enabled = effect->isEnabled()` for effects.
- `include/DevicePanel.h:79-81` — `Spec` defaults `bool enabled = true; Effect* effect = nullptr; InstrumentTrack* instrumentTrack = nullptr;`.
- `include/DeviceCardState.h:51` — documented design: `bool effect = false; //!< an effect (an instrument has no bypass, A/B or latency of its own here)`.
- `src/gui/shell/DeviceCardState.cpp:114-120` — `ofInstrument()` sets only hosting/preset, leaving `bypassed=false`; `:97-101` `ofEffect()` sets `bypassed = !effect->isEnabled()` (the consistent sibling).
- `src/gui/shell/DeviceCard.cpp:234` — the power button (dispatching `plugin.bypass` at `:240-243`) is built only `if (m_spec.effect != nullptr)`; an instrument card has no bypass control to change its state.
- `src/core/ControlCommandsPlugin.cpp:472-476` — `plugin.bypass` resolves only an `Effect` (`resolveControlEffect(...)` then `effect->setEnabled(!bypass)`).
- `src/core/ControlDeviceSupport.cpp:271-276` — `resolveControlEffect` refuses `"inst"` up front: `"'inst' is an instrument, not an effect: it has no unload or bypass. Read it with dsp.get_state, ..."`. The finding's "bypass with `plugin.bypass`" premise fails here before any state changes.
- `include/Effect.h:195-207` — `isEnabled()`/`setEnabled()` live on `Effect` only, backed by its journalled `m_enabledModel`; `include/Instrument.h:57` declares `class Instrument : public Plugin` with no enabled model. A session-wide search for `m_enabledModel` found it only on `Effect`/`EffectChain`/`Microtuner`, never on an instrument.
- `src/gui/shell/DeviceActionMenu.cpp:125-140` — `addInstrumentActions()` offers editor/preset/replace only, unlike `addEffectActions()`'s bypass entry at `:103-110`.
- `src/core/ControlCommandsDsp.cpp:67-78` — `dsp.get_state`'s instrument entry carries id/plugin/display_name/parameters and no `enabled` field at all, consistent with having no bypass state.

## Regression pin added (no product change)

`tests/src/gui/DevicePanelTest.cpp` — new slot `anInstrumentCardReportsEnabledAndHasNoBypass()`
(reusing the tripleoscillator setup of `aKnobCaptionKeepsItsDistanceFromTheNext()`):
builds the panel for an instrument track, asserts the first card has plugin
`"inst"` with `effect == nullptr`, `enabled == true` and `state.bypassed == false`,
asserts no `Switch <title> on or off` power button exists (pattern at
`DevicePanelTest.cpp:1226` for effects), and asserts
`run(plugin.bypass, {target: trk, plugin: "inst", bypass: true})` is refused and
the card still reports enabled afterwards. On the original product code this
passes — the reported scenario is unreachable, which is the FALSE-POSITIVE proof.

Teeth proof (procedure 4b analogue; there is no product fix to revert): the
`plugin.bypass` handler in `src/core/ControlCommandsPlugin.cpp` was temporarily
sabotaged to fake-accept `"inst"` (`ControlResult::success`), saved as
`sabotage.patch` in the log folder. The pin then FAILED at exactly the
`!run(...plugin.bypass...).ok` assertion with EXIT=1. The sabotage was reversed
with `git apply -R` (product diff empty afterwards) and the pin passes again.
No product file is changed in this commit: `git diff --stat` shows only
`tests/src/gui/DevicePanelTest.cpp` (+33 lines) plus this report.

## Commands and EXIT codes (all observed this session)

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-53.r1/logs`.

| Step | Command | EXIT |
|---|---|---|
| Build pin (original code) | `cmake --build build --target DevicePanelTest > logs/build-1.log 2>&1` | 0 |
| Family run (original code) | `ctest -R DevicePanelTest --output-on-failure > logs/test-1.log 2>&1` (from `build/tests`) | 0 (1/1 passed) |
| Direct run (original code) | `QT_QPA_PLATFORM=offscreen ./DevicePanelTest > logs/test-2-direct.log 2>&1` | 0 (`PASS: DevicePanelTest::anInstrumentCardReportsEnabledAndHasNoBypass()`, Totals 39 passed, 0 failed) |
| Sabotage patch saved | `git diff -- src/core/ControlCommandsPlugin.cpp > logs/sabotage.patch` | 0 |
| Sabotage build | `cmake --build build --target DevicePanelTest > logs/build-2-sabotage.log 2>&1` | 0 |
| Sabotage run | `QT_QPA_PLATFORM=offscreen ./DevicePanelTest anInstrumentCardReportsEnabledAndHasNoBypass > logs/test-3-sabotage.log 2>&1` | 1 (`FAIL! ... '!run(...plugin.bypass...).ok' returned FALSE`) |
| Sabotage reverted | `git apply -R logs/sabotage.patch` then `git diff --stat -- src/core/ControlCommandsPlugin.cpp` (empty) | 0 |
| Rebuild after revert | `cmake --build build --target DevicePanelTest > logs/build-3-reverted.log 2>&1` | 0 |
| Family run after revert | `ctest -R DevicePanelTest --output-on-failure > logs/test-4-reverted.log 2>&1` (from `build/tests`) | 0 (1/1 passed) |
| Gates | `python3 .../feature_check.py <worktree> > logs/gate-1.log 2>&1` | 0 (`RESULT: PASS`, all 8 checks PASS) |

## Files in this commit

- `tests/src/gui/DevicePanelTest.cpp` — pinning slot (already registered; no new file, no skip added).
- `docs/qwen-fixes-2026-10/cluster-new-p17-53.md` — this report.

No product file changed, no control command added, no saved-data format touched.

## Self-check

1. **Regression test FAILS with product change reverted / PASSES with it (exit codes).** Not applicable as a fix — verdict is FALSE-POSITIVE and no product change exists. The pin passes on original code (ctest EXIT=0, direct EXIT=0 with the slot named PASS); with the temporarily sabotaged `plugin.bypass` handler it fails at the bypass-refusal assertion (EXIT=1, `logs/test-3-sabotage.log`); after `git apply -R` it passes again (EXIT=0, `logs/test-4-reverted.log`). That is the strongest RED/GREEN a false-positive pin can have without inventing an instrument-bypass feature.
2. **Deterministic: no wall-clock timing, sleeps or races.** The slot is synchronous: it loads tripleoscillator, shows the panel, calls `rebuild()` + `processEvents()` (the existing pattern in this file), reads `describe()`, and invokes the registry command `plugin.bypass` via the file's `run()` helper. No sleeps, timers, timestamps or audio-thread interaction.
3. **Fix at the cause, complete, siblings consistent.** No code changed because there is no defect at the cause. Every sibling was checked and agrees: `ofEffect` vs `ofInstrument` (`DeviceCardState.cpp:97-120`), effect-only power button (`DeviceCard.cpp:234`), effect bypass menu vs instrument menu (`DeviceActionMenu.cpp:97-140`), `plugin.bypass` effect-only resolution (`ControlCommandsPlugin.cpp:472-476`, `ControlDeviceSupport.cpp:271-276`), `dsp.get_state` omitting instrument `enabled` (`ControlCommandsDsp.cpp:67-78`), and `addChain`'s live `spec.enabled` (`DevicePanel.cpp:369`).
4. **No collateral damage.** Zero product, format or command changes: old projects load exactly as before (nothing to load differently), no limit/check added, behaviour outside the (unreachable) reported scenario is byte-identical. `git diff --stat` before commit: only the test file, +33 lines.
5. **FALSE-POSITIVE code/contract evidence.** `include/DeviceCardState.h:51` ("an instrument has no bypass ... of its own here"), `src/core/ControlDeviceSupport.cpp:271-276` ("'inst' ... has no unload or bypass"), `include/Effect.h:195-207` vs `include/Instrument.h:57` (enabled model on Effect only), `src/gui/shell/DeviceCard.cpp:234` (power button effect-only), `src/gui/shell/DevicePanel.cpp:510` (the reported line; effects read live).

## Other findings

None. (A real instrument bypass would be a separate feature needing a
persisted/journalled model, a `plugin.bypass` inverse transaction, save/load
compatibility, a card power button with a `syncHeader()` null-effect guard, and
matching `state.bypassed` — explicitly out of scope for this finding.)
