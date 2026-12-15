FIXED

cluster new-p14-26: FIXED - a rate-set inverse re-asserted the previous shape
(`formula` for a formula modulator) even when the command never changed the
shape, so replaying the transaction inverse of a rate-only edit needed the
formula shape in rate_set's arguments at all. The inverse now omits `shape`
when the edit did not change it (the finding's prescribed fix), and still
carries it when the edit did change the shape away.

## Decision and evidence

The finding (BUG 8) names `rateSetInverse` at the historical
`src/core/ControlCommandsModulator.cpp:298-310` (now `:308-326` after this
fix). Before the fix it unconditionally emitted
`{shape: modulationShapeName(previous.shape), rate, phase, unipolar, active,
attack, steps?}` as the transaction inverse of `modulator.rate_set`
(`registerRateSet`, `:329-395`; inverse built at the old `:383`). For a
formula-shaped modulator whose rate alone was set, the recorded inverse
therefore named `formula` even though the edit never touched the shape.

One facet of the finding is stale on this branch, and the fix does not rely
on it: `modulationShapeNames()` already lists `formula`
(`src/core/ModulationLayer.cpp:316-322`, pinned by
`tests/src/core/ModulationLayerValueTest.cpp:207`), `modulator.rate_set`'s
args schema is `enumProperty(modulationShapeNames())`
(`src/core/ControlCommandsModulator.cpp:343`), and the committed
`commands_snapshot.json` enum for `modulator.rate_set` likewise includes
`formula`. Empirically, the shape-change sibling test below
(`shapeChangeInverseRestoresFormulaShape`) already passed before the fix:
an in-session replay that re-asserts `formula` is accepted and restores the
dormant compiled program. The residual defect is the unnecessary
re-assertion itself - `modulationSourceFromArgs`
(`src/core/ControlModulationSupport.cpp:314-344`) keeps the current shape
when `shape` is omitted (the command's documented contract,
`ControlCommandsModulator.cpp:337-338`), so a rate-only inverse never needs
to name a shape, formula or otherwise. Omitting it removes the rejection
risk the finding describes at its root for the reported case ("set the rate
of a formula-shaped modulator, then replay its transaction inverse"), while
a shape-changing edit still records the previous shape.

## The fix

`src/core/ControlCommandsModulator.cpp`:

- `:308-314` - `rateSetInverse(index, previous, shapeChanged)`: `shape` is
  inserted only when `shapeChanged` is true (`:322`), mirroring the
  pre-existing conditional `steps` emission (`:324`). Every other field is
  emitted exactly as before.
- `:388` - the sole call site passes
  `previous.shape != wanted.shape`, i.e. "the command changed the shape",
  computed from the sources the handler already compares at `:375`.

Siblings checked, unchanged: the recorded undo step (`recordSource`,
`:112-126`) still captures and restores the whole previous `ModulatorSource`,
so in-app undo is byte-for-byte the same one-step behaviour; `modulator.create`'s
inverse is a remove (no shape); `modulator.remove`'s inverse and its
hand-replay note are untouched; `modulator.formula_set`'s undo captures the
whole `Modulator` (`src/core/ControlCommandsModulatorTools.cpp:125`) and
already restores formula text and program. No new command, no schema or
description change (so `ControlCommandsSnapshot` does not move - see test-7
below), nothing on the audio thread (the change is inverse-payload
construction on the control thread).

## Regression tests

Added to `tests/src/core/ModulatorToolsTest.cpp` (deterministic, no timing):

- `rateOnlyInverseOmitsUnchangedFormulaShape` (`:349-371`): create, set
  `saw(t)` via `modulator.formula_set`, `modulator.rate_set {rate: 2}`, then
  assert the recorded transaction inverse has **no** `shape` key, and that
  replaying it restores rate 1 Hz, keeps shape `formula`, and the LFO still
  outputs `saw(0.75) = 0.5` at 0.75 s.
- `shapeChangeInverseRestoresFormulaShape` (`:376-395`): same setup, then
  `modulator.rate_set {shape: sine, rate: 3}`; assert the inverse carries
  `shape: "formula"` and replaying it restores shape `formula`, rate 1 Hz,
  formula text `saw(t)` and the 0.5 output.

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-26.r1/logs/`.
Commands were run unpiped; `EXIT=` is the echoed exit code of the command
itself.

- RED (test added, product untouched):
  `cmake --build build --target ModulatorToolsTest -j4 > .../logs/build-1.log 2>&1` -> EXIT=0
  `ctest -R ModulatorToolsTest --output-on-failure > .../logs/test-1.log 2>&1` (from `build/tests`) -> EXIT=8
  Failure line (test-1.log:17): `FAIL! : ModulatorToolsTest::rateOnlyInverseOmitsUnchangedFormulaShape() '!inverseArgs.contains(QStringLiteral("shape"))' returned FALSE. (a rate-only inverse re-asserts the unchanged formula shape)`; the sibling shape-change case passed, as analysed above.
- GREEN (after the fix):
  `cmake --build build --target ModulatorToolsTest -j4 > .../logs/build-2.log 2>&1` -> EXIT=0
  `ctest -R ModulatorToolsTest --output-on-failure > .../logs/test-2.log 2>&1` -> EXIT=0
- 4b proof (test catches the bug):
  `git diff -- src/core/ControlCommandsModulator.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` -> EXIT=0
  `cmake --build build --target ModulatorToolsTest -j4 > .../logs/build-3.log 2>&1` -> EXIT=0
  `ctest -R ModulatorToolsTest --output-on-failure > .../logs/test-3.log 2>&1` -> EXIT=8 (RED without the fix)
  `git apply .../logs/fix.patch` -> EXIT=0
  `cmake --build build --target ModulatorToolsTest -j4 > .../logs/build-4.log 2>&1` -> EXIT=0
  `ctest -R ModulatorToolsTest --output-on-failure > .../logs/test-4.log 2>&1` -> EXIT=0 (GREEN with the fix)
- Family (no collateral damage):
  `cmake --build build --target ControlModulatorCommandsTest ModulationLayerTest ModulationLayerValueTest -j4 > .../logs/build-5.log 2>&1` -> EXIT=0
  `ctest -R 'Modulator|ModulationLayer' --output-on-failure > .../logs/test-5.log 2>&1` -> EXIT=8 (4 built tests passed; `ModulationLayerProjectRoundTripTest` and `ModulatorPanelTest` were Not Run - binaries not yet built)
  `cmake --build build --target ModulationLayerProjectRoundTripTest ModulatorPanelTest -j4 > .../logs/build-6.log 2>&1` -> EXIT=0
  `ctest -R 'Modulator|ModulationLayer' --output-on-failure > .../logs/test-6.log 2>&1` -> EXIT=0 (6/6 passed)
  `cmake --build build --target zene -j4 > .../logs/build-7.log 2>&1` -> EXIT=0
  `ctest -R ControlCommandsSnapshot --output-on-failure > .../logs/test-7.log 2>&1` -> EXIT=0
- Gates:
  `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-26 > .../logs/gates-1.log 2>&1` -> EXIT=0
  Table: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity "no new item in your files" PASS, file-length "no new item in your files" PASS; RESULT: PASS.

## Self-check

- Real defect, fixed at the cause: yes - the inverse factory
  (`rateSetInverse`) is the single place that builds this inverse; its only
  caller (`:388`) now tells it whether the shape changed. The RED omission
  assertion fails on the old code (test-1.log:17, test-3.log) and passes
  with the fix (test-2.log, test-4.log).
- Test proves the bug, not a tautology: without the fix the recorded inverse
  contains `shape: "formula"` for a rate-only edit (the RED run). With the
  fix it contains no `shape`, and replaying the recorded inverse through
  `ControlRegistry::invoke` (real schema validation) restores the rate and
  the formula output. No sleeps, wall clock or races: all values are
  synchronous command results and `ModulationLayer::outputAt` at fixed times.
- Siblings and callers: `rateSetInverse` has exactly one caller (checked by
  searching `rateSetInverse`/`modulationShapeName` across the tree - the
  only other shape emitters are schema declarations and the JSON state
  reporters, which correctly keep reporting `formula`). `modulator.create` /
  `modulator.remove` / `modulator.formula_set` inverses inspected above and
  left unchanged because they do not re-assert a shape through `rate_set`.
- Audio thread / undo / commands: no audio-thread code touched; no new
  command or schema field (snapshot canary green, test-7); undo remains the
  single `recordSource` step restoring the captured previous source.
- Old projects: no persistence change - project files load and save exactly
  as before (`ModulationLayerProjectRoundTripTest` green in test-6). No new
  files were created, so no `tests/fork-sources.txt` /
  `tests/upstream-modifications.txt` registration is needed (both changed
  files were already registered; the fork-sources gate passes).
- GUI: no `src/gui` change, so no screenshot/harness artifact applies.
  State-sequence artifact: no file matching `Song*`, `*Record*`, `*Undo*`,
  `*Transport*`, `Take*` or `AudioEngine*` was changed
  (`src/core/ControlCommandsModulator.cpp` only), so none applies.
- Complexity/file-length: gates pass with no new item (gates-1.log).

## Other findings

- The `modulator.rate_set` description (`ControlCommandsModulator.cpp:335-340`)
  and its invalid-shape error (`:367-368`) list eight shapes and omit
  `formula`, while the schema (`:343`) accepts it. Cosmetic contract drift,
  not changed here because the description feeds the
  `ControlCommandsSnapshot` canary; a follow-up should regenerate
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` with it.
- `ModulationLayer::saveSettings` persists the formula text only while the
  shape is `formula` (`src/core/ModulationLayer.cpp:580-583`), so the
  shape-change inverse branch (which re-asserts `formula`) restores the
  compiled program only in-session, where `setSource` keeps it dormant.
  Cross-session hand-replay of a stale inverse is outside the recorded
  transaction contract (inverses are in-session descriptions; undo is the
  in-session mechanism), so this was left alone.
