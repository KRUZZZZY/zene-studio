FIXED

# gui-1129-session-device-controls-d-val3-34b5e30a245f — TripleOscillator parameter labels elided despite room

One finding, one verdict, one fix, one regression test.

## The finding

`shortLabel()` cut every parameter caption to the fixed cell width (`CellWidth = 76`, so 72 px of text)
before the caption reached its control, so a TripleOscillator card read `Osc 1 coars...`,
`Osc 1 fine d...`, `Osc 2 phas...` while the panel had hundreds of pixels free to the right of the card.

## Verdict: REAL

Evidence in the tree before the change (line numbers as they were at the start of this session):

- `src/gui/shell/DeviceCard.cpp:83-86` — `shortLabel(name)` returned
  `QFontMetrics(tokens::font(tokens::TextRole::Small)).elidedText(name, Qt::ElideRight, kCellWidth - 4)`.
  Nothing ever re-measured a caption: the cut string is the widget's text.
- Its four callers, one per caption path of a card: a knob's label (`:132`), a switch's text (`:125`),
  a readout's caption (`:140`) and a menu cell's caption label (`:106`). One function, every control.
- `include/DevicePanel.h:86` — `static constexpr int CellWidth = 76`: the constant is a *minimum* cell
  width, but it was used as a hard text limit.
- `src/gui/shell/DeviceCard.cpp:226` (before) — `setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding)`:
  the card is as wide as its content, so a cell could have grown and did not.
- `src/gui/shell/DevicePanel.cpp:145` (before) — `m_cards->addStretch(1)`: the space the finding saw to the
  right of the cards belongs to the panel's row. With every caption pre-cut, a card never needed it.
- The sibling caption surface already draws whole names: `src/gui/shell/ModulatorCard.cpp:82,99` takes its
  captions from the modulator's JSON untouched.

Reproduced on this branch before the fix, from the real binary: a control-socket session added an
instrument track, loaded the build's triple oscillator (`plugin.load` -> `"display_name": "TripleOscillator"`,
`"id": "inst"`, `"target": "trk-9"`), showed the Devices panel, selected the track and captured
`window.screenshot`. `window.select` reported the card as `{"parameters": 27, "shown": 16}`, and the shot
(`before/device-card-before.png`, crop `before/device-card-before-crop.png`) shows **twelve** truncated
captions — `Osc 1 coars…`, `Osc 1 fine d…`, `Osc 1 stere…`, `Osc 1 panni…`, `Osc 1 fine d…`, `Osc 1 phas…`,
`Osc 2 panni…`, `Osc 2 fine …`, `Osc 2 phas…`, `Osc 2 coars…`, `Osc 2 fine …`, `Osc 2 stere…` — plus
`OSC 1 WAVE …` and `MODULATION …`, with ~340 px of empty panel to the right of the card.

## The fix

`src/gui/shell/DeviceCard.cpp` — `shortLabel()` is gone. `parameterWidget()` and `comboCell()` hand the
control the parameter's whole name (`:101`, `:122`, `:129`, `:137`), and the three control kinds size
themselves to the caption they are given:

- `Knob` sets a fixed size from its label (`src/gui/widgets/Knob.cpp:177`, `updateFixedSize`);
- `LedCheckBox` sets a fixed size from its text (`src/gui/widgets/LedCheckBox.cpp:106`, `onTextUpdated`);
- `ReadoutField::sizeHint()` measures its (upper-cased) caption (`src/gui/shell/TransportReadouts.cpp:119`);
- a menu cell's caption is a `QLabel`, whose minimum width is its text.

The grid column minimum (`grid->setColumnMinimumWidth(..., kCellWidth)`, `src/gui/shell/DeviceCard.cpp:350`)
is unchanged, so short names keep exactly the rhythm they had; a caption only widens its own column, and
therefore the card, when it needs to. The doc comment on `parameterWidget()` (`:113-116`) now states the
contract, so the elision is not re-introduced.

Tree-consistency checked: the four callers were the only users of `shortLabel` (deleted, no wrapper left);
the other caption surfaces of this panel (`ModulatorCard`, `DevicePanel::addSection`'s fixed-width heading)
never elided a parameter name and are untouched; no header changed, so no dependent target beyond `zene`
and `DevicePanelTest` needed a rebuild (both rebuilt, see the table). No command, model, save format or
undo step is touched — the change is construction-time GUI layout only, so the audio thread, the journal
and old project files are unaffected.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-device-controls-d-val3-34b5e30a245f.r1/logs`.

| Check | Exact command | Exit | Result |
|---|---|---:|---|
| Reproduce (before) | `QT_QPA_PLATFORM=offscreen python3 drive-gui-1129.py build/zene .../logs/before/device-card-before.png` | 0 | card drawn, 27 parameters / 16 shown, 14 captions cut (shot above) |
| RED, test first | `ctest -R DevicePanelTest --output-on-failure` (from `build/tests`) | 8 | `FAIL! : DevicePanelTest::aParameterCaptionIsTheWholeName() '!caption.contains(QChar(0x2026))' returned FALSE. (Osc 1 panni…)`; 32 passed, 1 failed — log `test-1-red.log` |
| GREEN | `cmake --build build --target DevicePanelTest zene -j4` then `ctest -R DevicePanelTest --output-on-failure` | 0 / 0 | `BUILD_EXIT=0`, `100% tests passed out of 1 Test #487 DevicePanelTest` — `build-2-green.log`, `test-2-green.log` |
| GREEN, the test alone | `./DevicePanelTest aParameterCaptionIsTheWholeName` | 0 | `PASS : DevicePanelTest::aParameterCaptionIsTheWholeName()` — `test-3-green-function.log` |
| 4b: patch + revert | `git diff -- src/gui/shell/DeviceCard.cpp > .../logs/fix.patch` (PATCH_EXIT=0) and `git apply -R .../logs/fix.patch` (REVERT_EXIT=0) | 0 | product file back to the base; `git status --short` then shows only the test file |
| 4b: RED with the fix reverted | `cmake --build build --target DevicePanelTest -j4` then `./DevicePanelTest aParameterCaptionIsTheWholeName` | 0 / 1 | `FAIL! : aParameterCaptionIsTheWholeName() '!caption.contains(QChar(0x2026))' returned FALSE. (Osc 1 panni…)`, `Totals: 2 passed, 1 failed` — `build-4-red-after-revert.log`, `test-4-red-after-revert.log` |
| 4b: GREEN with it restored | `git apply .../logs/fix.patch` (APPLY_EXIT=0), `cmake --build build --target DevicePanelTest -j4` then `./DevicePanelTest aParameterCaptionIsTheWholeName` | 0 / 0 / 0 | `BUILD_EXIT=0`, `PASS : DevicePanelTest::aParameterCaptionIsTheWholeName()`, `Totals: 3 passed, 0 failed` — `build-5-green-restored.log`, `test-5-green-restored.log` |
| Final rebuild + family | `cmake --build build --target zene DevicePanelTest -j4`; `ctest -R DevicePanelTest`; `./DevicePanelTest aParameterCaptionIsTheWholeName` | 0 / 0 / 0 | `BUILD_EXIT=0`, `1/1 Test #487 DevicePanelTest ... Passed`, `PASS ... Totals: 3 passed, 0 failed` — `build-8-final-green.log`, `test-8-final-family.log`, `test-9-final-function.log` |
| Dependent targets | `cmake --build build --target InstrumentSetupUiTest RackMenuTest -j4`; `ctest -R "DevicePanelTest\|InstrumentSetupUiTest\|RackMenuTest"` | 0 / 0 | 3/3 ctest targets passed — `build-10-family.log`, `test-10-family.log` |
| GUI harness | `QT_QPA_PLATFORM=offscreen timeout 900 python3 tests/control-devices.py build/zene .../logs/harness` | 0 | `PASS: device panel control-surface driver (every check held)`, shot `harness/device-panel-arrange.png` — `harness-2-after.log` |
| GUI after-state driver | `QT_QPA_PLATFORM=offscreen python3 drive-gui-1129.py build/zene .../logs/after/device-card-after.png` | 0 | `window.select -> {"cards": [{"name": "TripleOscillator", "parameters": 27, "shown": 16, ...}]}`, `window.screenshot -> {"height": 1000, ..., "width": 1600}` — `gui-after-2.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) — `gate-1-feature-check.log` |

The 4b cycle above is the proof the test catches the bug: the same source tree, rebuilt, fails with the
product change reverted (EXIT 1) and passes with it restored (EXIT 0).

After the fix the same session shows every caption whole: `Osc 1 coarse detuning`,
`Osc 1 fine detuning left`, `Osc 1 phase-offset`, `Osc 1 stereo phase-detuning`,
`Osc 2 coarse detuning`, `Osc 2 fine detuning right`, `OSC 1 WAVE SHAPE`, `MODULATION TYPE 1` — and the
card is wider by exactly what those captions need (`after/device-card-after.png`, crop
`after/device-card-after-crop.png`, sha256 `53527cf4f68e328f9d29e7a7b26f61da8f8aaeba0b683598444e9a396caee4fb`).

## The regression test

`tests/src/gui/DevicePanelTest.cpp` — `aParameterCaptionIsTheWholeName()`, with three helpers next to the
file's existing ones (`parameterCaptions`, `parameterNames`, `captionsWiderThanACell`):

- a real instrument track with the build's `tripleoscillator` loaded (`loadInstrument`, the same way
  `theProjectMenuMonitorsAnArmedLatentInstrument` does), a real `DevicePanel` at 1600x300, the track
  selected and the panel rebuilt — no timing, no sleeps, no event-loop races;
- every caption the card draws (knob labels, switch texts, readout captions, menu-cell captions found by
  their buddy) must contain no `U+2026` (the mark `elidedText` leaves) **and** must be one of the
  instrument's parameter names in full;
- at least two captions must be wider than one cell (`DeviceCard::CellWidth - 4`), so the case remains the
  finding's case rather than a card of short names.

It fails on the base tree because the card's captions are cut (`Osc 1 panni…`); it passes with the fix.
No skip and no `QEXPECT_FAIL` was added; the module the test needs is a build dependency of this test
(`tests/CMakeLists.txt:3436`, `add_dependencies(DevicePanelTest tripleoscillator amplifier)`), so the test
builds its own triple oscillator.

## Files changed

- `src/gui/shell/DeviceCard.cpp` — the fix (a fork-NEW file, already registered in `tests/fork-sources.txt:2548`).
- `tests/src/gui/DevicePanelTest.cpp` — the regression test (already registered in `tests/all-sources.txt:3477`).
- `tests/fork-sources.txt` — this report's path, as the other cluster reports are registered.
- `docs/qwen-fixes-2026-10/cluster-gui-1129-session-device-controls-d-val3-34b5e30a245f.md` — this report.

## Self-check

The submit check asked five questions; each is answered here with the evidence above.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Yes — `test-4-red-after-revert.log`: `git apply -R .../logs/fix.patch` (REVERT_EXIT=0), rebuild
   (BUILD_EXIT=0), `./DevicePanelTest aParameterCaptionIsTheWholeName` -> `TEST_EXIT=1`, `FAIL! ... (Osc 1
   panni…)`, `Totals: 2 passed, 1 failed`. `test-5-green-restored.log`: `git apply .../logs/fix.patch`
   (APPLY_EXIT=0), rebuild (BUILD_EXIT=0), same test -> `TEST_EXIT=0`, `PASS`, `Totals: 3 passed, 0 failed`.
   The test file is byte-identical in both runs (`git status --short` after the revert listed only
   `tests/src/gui/DevicePanelTest.cpp`), and the first RED run (`test-1-red.log`, ctest EXIT=8) was on the
   untouched tree before any fix existed.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values
   it uses)."** No clock, no sleep, no `processEvents` polling loop. The test builds the widget tree
   directly (`DevicePanel` + `rebuild()`, the same seam every other test in the file uses) and reads the
   captions the controls were constructed with (`Knob::getLabel()`, `LedCheckBox::text()`,
   `ReadoutField::caption()`, the buddy label's text). The only "injected" values are the model's own
   display names, which are static for a build's module. RED reproduced identically in two separate runs
   (`test-1-red.log`, `test-4-red-after-revert.log`); GREEN in three (`test-2`, `test-5`, `test-9`).
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and
   stays consistent."** One function `shortLabel()` had exactly four callers — a Bool caption, a Knob
   label, a ReadoutField caption and a menu cell's caption label (`src/gui/shell/DeviceCard.cpp:122, 129,
   137, 101`) — all four now pass the whole name, and the function is deleted (no wrapper, no `_unused`
   parameter). Siblings checked: `ModulatorCard`'s captions (`src/gui/shell/ModulatorCard.cpp:82,99`) and
   `DevicePanel::addSection`'s heading are untouched and already either whole or a fixed-width heading;
   no other file in the tree called `shortLabel` (it was file-local in an anonymous namespace).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers that legitimately exceed it."** Nothing serialised changes: no model,
   no `saveSettings`/`loadSettings`, no project-format, no command schema, no undo entry is touched — the
   diff is two GUI construction sites and one deleted helper. No limit or check was added; the cell
   *minimum* width (`DeviceCard::CellWidth = 76`, `include/DevicePanel.h:86`) is unchanged, so short names
   lay out exactly as before and a long name widens only its own column. Old projects render the same
   widgets with the same models; only the caption's text is no longer pre-cut.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
   that shows it."** Not applicable: the verdict is FIXED. The pre-fix code that produced the defect is
   `src/gui/shell/DeviceCard.cpp:85` at base `34b5e30a24`
   (`elidedText(name, Qt::ElideRight, kCellWidth - 4)`), and the fix removes it.

Also checked for this job's own gates:

- **Realtime / undo / commands** — GUI construction only; nothing added to the audio thread, no command
  added (the ControlCommandsSnapshot canary is untouched, `control-commands-snapshot.py` is not in the
  changed set and `tests/control-devices.py` still passes).
- **Registration and gates** — `feature_check.py` prints `RESULT: PASS` (all eight rows).
- **GUI proof** — the harness `tests/control-devices.py` exits 0 and its screenshot plus the before/after
  pair from `drive-gui-1129.py` show the driven interaction and the resulting state.

## Other findings

- Not fixed here (out of this lane's scope): this host's `build/` had no plugin modules until this job's
  test build produced them, so the first `tests/control-devices.py` run (`harness-before-1.log`, EXIT 1)
  failed on `the LADSPA host plugin 'ladspaeffect' is not in this build` and on "no loadable effect", not
  on the Device panel. After `cmake --build build --target zene DevicePanelTest` (which builds
  `tripleoscillator` and `amplifier`) the same harness passes.
- Not a defect here, but worth knowing: `TripleOscillator`'s wave shape and modulation type are plain
  `IntModel`s (`plugins/TripleOscillator/TripleOscillator.h`), so the card draws them as numeric readouts
  (`0`, `2`) rather than as named menus. That is the model's kind, not this card's choice, and it is
  unchanged by this fix.
