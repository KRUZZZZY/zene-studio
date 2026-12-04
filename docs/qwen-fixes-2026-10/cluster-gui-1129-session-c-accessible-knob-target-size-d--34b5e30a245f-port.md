ALREADY-FIXED

# cluster gui-1129-session-c-accessible-knob-target-size-d--34b5e30a245f-port — elided parameter captions

Finding: "Port: Elided parameter captions are not clipped values". The patrol's own capture is
`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-55/chunk-15/shot-29.png`: the
TripleOscillator card in the Devices panel reads `Osc 1 coars…`, `Osc 1 fine d…`, `Osc 2 phas…`, `MODULATION …`,
`OSC 1 WAVE …` inside its knobs and menus while the panel has empty space to the right of the card.

## Verdict: ALREADY-FIXED on this branch (product code unchanged; the regression is now ported here)

The defect was real at the lane's base, and this branch already carries its product fix. Round 3 ports the
regression itself into this branch's test file, because round 2's manifest named a test this branch had not changed.

The cause was `shortLabel()` in `src/gui/shell/DeviceCard.cpp` (base `34b5e30a2`, lines 83-86): every parameter
caption was cut by `QFontMetrics::elidedText(name, Qt::ElideRight, kCellWidth - 4)` — the constant 72 px
(`include/DevicePanel.h:87`, `CellWidth = 76`) — before the layout ran, so a name was elided even when the panel had
room. Its four callers were the four caption paths of one card: the menu cell's caption label, the switch's text, the
knob's own label, the readout's caption.

At this HEAD:

| Where | What it does now |
|---|---|
| `src/gui/shell/DeviceCard.cpp:101` (`comboCell`) | `new QLabel(name, cell)` — the whole name, and a `QLabel`'s minimum width is its text. |
| `src/gui/shell/DeviceCard.cpp:122` (`parameterWidget`, switch) | `new LedCheckBox(name, parent)` — whole name; `LedCheckBox::onTextUpdated` (`src/gui/widgets/LedCheckBox.cpp:106-113`) sets a fixed size from its text. |
| `src/gui/shell/DeviceCard.cpp:129` (knob) | `new Knob(KnobType::Bright26, name, parent)` — whole name as the knob's label. |
| `src/gui/shell/DeviceCard.cpp:137` (readout) | `new ReadoutField(name, parent)` — whole name as the field's caption. |
| `src/gui/shell/DeviceCard.cpp:113-116` | the contract in words: "The caption is the whole name, never a cut of it … a parameter the user cannot read at a glance was the gui-1129 defect." |
| `grep 'shortLabel'` over the tree | only the VST wrapper's struct field and the old report mention it; no `shortLabel` in `src/gui`. |
| `grep 'elidedText' src/gui/shell/DeviceCard.cpp` | 0 matches — no caption on a card goes through an elision call. |

The knob's caption fits because the knob sizes itself from that caption: `Knob::updateFixedSize()`
(`src/gui/widgets/Knob.cpp:177-211`) sets `width = max(pixmap, QFontMetrics(font()).horizontalAdvance(m_label))`
(`:206`) and height from the label too (`:207`); `DeviceCard` then sets the caption font (`DeviceCard.cpp:130`),
which arrives as `QEvent::FontChange` and recomputes that size (`Knob.cpp:514-521`); `drawLabel()` centres the whole
`m_label`, which is then no wider than the widget (`Knob.cpp:476-491`). In accessible mode the floor
`tokens::targetSize()` (`Knob.cpp:179`, `:209`) only ever *raises* that size, so the 44 px targets this unit's slug
names cannot reintroduce the elision.

The fix is commit `88cda5ed5a` ("fix(gui): draw a device card's parameter captions whole, not elided to the cell
width"), and it is an ancestor of this HEAD: `git merge-base --is-ancestor 88cda5ed5a HEAD` → EXIT=0. The lane's own
commit `287a164436` (same cluster id) sits on `bugs/qwen-gui-1129-session-c-accessible-knob-target-size-d--34b5e30a245f`
and is not an ancestor of this HEAD (`git merge-base --is-ancestor 287a164436 HEAD` → EXIT=1); its product change is
the same fix, already present here.

## The regression test, ported into this branch (round 3)

`tests/src/gui/DevicePanelTest.cpp:1316`, slot `aParameterCaptionIsTheWholeName()`, now carries two further checks
that this branch adds (`:1338-1348`):

- every `Knob` of the card is at least as wide as the caption it paints —
  `QVERIFY2(knob->width() >= QFontMetrics(knob->font()).horizontalAdvance(knob->getLabel()), …)`. `Knob::drawLabel`
  paints the label inside the widget's own rectangle, so a whole string on a knob that is narrower than it is still
  a cut caption;
- `QCOMPARE(static_cast<int>(captions.size()), shown.first()->shownParameters())` — every parameter the card drew
  contributes exactly one caption, so a control the collector does not know cannot hide the defect above.

The caption collector itself (knob label, switch text, readout caption, menu-cell caption) and the existing
assertions (`no U+2026`, the caption is one of the instrument's parameter names, at least two captions wider than a
cell) are unchanged; the two additions are 11 lines and add one loop to the slot. Registration:
`tests/upstream-modifications.txt`'s last line names `tests/src/gui/DevicePanelTest.cpp` and why it changed. The test
needs no new include: `QFontMetrics` (`tests/src/gui/DevicePanelTest.cpp:56`), `Knob.h` (`:87`) and
`DeviceCard::shownParameters()` (`include/DevicePanel.h:93`) are already there.

RED/GREEN with the extended test, this session:

- RED — the inverse of `88cda5ed5a`'s `DeviceCard.cpp` hunks (`logs/revert-caption-fix.patch`), applied and rebuilt
  (`build-2-red.log`): `FAIL!  : DevicePanelTest::aParameterCaptionIsTheWholeName() '!caption.contains(QChar(0x2026))' returned FALSE. (Osc 1 panni…)`, EXIT=1 (`test-2-red.log`).
- GREEN — restored (`patch-3.log`: `git diff --exit-code -- src/gui/shell/DeviceCard.cpp` EXIT=0) and rebuilt
  (`build-3-green.log`): `PASS   : DevicePanelTest::aParameterCaptionIsTheWholeName()`, `Totals: 3 passed, 0 failed`, EXIT=0 (`test-3-green.log`).
- The same extended slot passes on the untouched tree first (`test-1-green-preamble.log`, EXIT=0), so the RED run is
  the product change and not the new test code.
- Family, from `build/tests`: `ctest -R '^(DevicePanelTest|ControlDevices)$'` → 2/2 passed, EXIT=0
  (`test-4-family.log`).

## The live application

The driver (`logs/drive-device-card-captions.py`, using the repository's `tests/control_socket_harness.py`) starts the
real `build/zene`, adds an instrument track, loads the catalogue's TripleOscillator (`plugin.load` →
`{"display_name":"TripleOscillator","id":"inst","target":"trk-9"}`), selects the track (`window.select` →
`{"parameters":27,"shown":16}`), shows the Devices panel and calls `window.screenshot`.

- Round 3, with this HEAD's `build/zene`: `logs/device-card-captions-after.png` (sha256
  `faebbefabe22fceaf2c07e500212e9ef472f7c0260b4bd0e09084466a2cbb2f5`, driver EXIT 0, `gui-1-after.log`). Opened this
  session: the card reads `Osc 1 coarse detuning`, `Osc 1 fine detuning right`, `Osc 1 stereo phase-detuning`,
  `Osc 2 stereo phase-detuning`, `MODULATION TYPE 1`, `OSC 1 WAVE SHAPE`, with `+11 more in the editor`, and the
  panel's horizontal scrollbar at its bottom (the documented consequence: the card is wider than the viewport).
- Round 2, kept in the run folder: `device-card-captions-before.png` (sha256
  `54f4a181ed2f2e8669dc1037f64669b21726635cca8c0fc727ebc1b6a2f42456`, taken from the binary built by round 2's RED
  build) shows `Osc 1 coars…`, `Osc 1 fine d…`, `Osc 2 phas…`, `MODULATION …`; `device-card-captions-after.png` in the
  `.r2` log folder shows the fixed state. Both were checked visually in round 2.

## Test matrix

| path | what holds | evidence |
|---|---|---|
| normal | every caption kind on a real TripleOscillator card is the parameter's whole name, no `U+2026`, every knob at least as wide as its label, captions collected == drawn parameters | extended slot GREEN, EXIT 0 |
| failure (this bug) | with the landed fix reverted the same slot sees `Osc 1 panni…` | RED, EXIT 1 |
| exhaustion | TripleOscillator has 27 parameters; the card draws `MaxParameters` = 16 and still says `+11 more in the editor`; the count assertion makes the collector account for all 16 | `window.select` reply `{"parameters":27,"shown":16}`; the after shot shows the note |
| reconfiguration | aliases arrive through the same `name` argument (`parameteraliases::shownNamesOf`), so an alias is shown whole; the neighbouring gui-1201 caption-gap slot `aKnobCaptionKeepsItsDistanceFromTheNext` (`DevicePanelTest.cpp:1359`) passes in the family run | family, EXIT 0 |
| audio thread | no render-path code: the product change is widget construction/painting in GUI files; the test change is a Qt test slot | `git diff` of the landed fix: `DeviceCard.cpp` only |
| platforms | no new API: `Knob::setLabel`, `QFontMetrics::horizontalAdvance`, `QLabel`, `QGridLayout` exist in Qt 5 and Qt 6; this tree builds Qt 6 | builds EXIT 0 |

## Callers and siblings checked

- `comboCell` and `parameterWidget` were `shortLabel`'s only callers (its removal in `88cda5ed5a` left no wrapper);
  all four caption kinds on the card are in the table above.
- The other caption surface of the same panel, `src/gui/shell/ModulatorCard.cpp`, takes the modulator's names from
  its JSON untouched (`:44`, `:82`, `:99`) and never elided one — unaffected.
- `ReadoutField::paintEvent` (`src/gui/shell/TransportReadouts.cpp:144-161`) elides its caption and value against the
  room it actually has — the rule this card follows, not a caller of the removed constant.
- The header's title/subtitle, the `+N more in the editor` note, the grid's `CellWidth` column floor
  (`DeviceCard.cpp:354`), the tooltips and accessible names, and every command the card dispatches are unchanged.
- No model, save format, undo step or control command changed: the product fix is construction-time GUI layout only.

## Commands and EXIT codes

`logs/` below is `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-c-accessible-knob-target-size-d--34b5e30a245f-port.r3/logs`.

| # | Command (worktree root unless noted) | EXIT | Log |
|---|---|---:|---|
| 1 | `cmake --build build --target DevicePanelTest -j4` (extended test) | 0 | `build-1.log` |
| 2 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./DevicePanelTest aParameterCaptionIsTheWholeName` (HEAD, before the revert) | 0 | `test-1-green-preamble.log` |
| 3 | `git diff 88cda5ed5a^ 88cda5ed5a -- src/gui/shell/DeviceCard.cpp > logs/revert-caption-fix.patch`; `git apply -R --check logs/revert-caption-fix.patch` | 0 / 0 | `patch-1.log` |
| 4 | `git apply -R logs/revert-caption-fix.patch` | 0 | `patch-2.log` (`M src/gui/shell/DeviceCard.cpp`) |
| 5 | `cmake --build build --target DevicePanelTest -j4` (RED build; recompiles the reverted file and relinks `zene`) | 0 | `build-2-red.log` |
| 6 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./DevicePanelTest aParameterCaptionIsTheWholeName` | 1 | `test-2-red.log` (`Osc 1 panni…`) |
| 7 | `git apply logs/revert-caption-fix.patch`; `git diff --exit-code -- src/gui/shell/DeviceCard.cpp` | 0 / 0 | `patch-3.log` |
| 8 | `cmake --build build --target DevicePanelTest -j4` (GREEN; recompiles `DeviceCard.cpp.o`, relinks `zene`) | 0 | `build-3-green.log` |
| 9 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./DevicePanelTest aParameterCaptionIsTheWholeName` | 0 | `test-3-green.log` |
| 10 | `cd build/tests && ctest -R '^(DevicePanelTest\|ControlDevices)$' --output-on-failure` | 0 | `test-4-family.log` (2/2) |
| 11 | `QT_QPA_PLATFORM=offscreen python3 logs/drive-device-card-captions.py build/zene logs/device-card-captions-after.png` | 0 | `gui-1-after.log` |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` — all 8 PASS |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-c-accessible-knob-target-size-d--34b5e30a245f-port` | 0 | `submit-check-1.log` (after the commit) |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes, with the
  ported test: `aParameterCaptionIsTheWholeName` EXIT=1 with the inverse of `88cda5ed5a` applied and rebuilt
  (`test-2-red.log`), EXIT=0 with it restored and rebuilt (`test-3-green.log`), and EXIT=0 on the untouched tree
  before the revert (`test-1-green-preamble.log`). The reverted state is exactly the pre-fix product code, so the
  same evidence shows the test detects the bug.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The slot fixes the panel size (`1600x300`),
  loads a fixed instrument, calls `panel.rebuild()` and one `QCoreApplication::processEvents()`, then reads widget
  text, `widget->width()` and `QFontMetrics`; no timer, sleep, random value, network or audio device, no skip, no
  `QEXPECT_FAIL`.
- **The fix is at the cause and complete.** The cause was `shortLabel()` cutting at a constant; it is gone, and each
  of its four call sites now hands the control the whole name (table above). The knob path is kept consistent by
  `Knob::updateFixedSize` measuring the label in the font `DeviceCard` sets, and accessible mode only raises the
  floor. The ported test now checks the knob's own width against its label and that every drawn parameter contributes
  a caption, so a whole string painted inside a narrower knob or a skipped control fails.
- **No collateral damage.** No model, project format, saved data, undo path or command changed; the product fix is
  construction-time layout in one GUI file. Cards whose captions fit behave exactly as before (`elidedText` of a
  short name was that name), and the only consequence is the documented horizontal scroll when a card outgrows the
  panel, visible in the after shot. The test change adds assertions to one slot and changes no other test; no limit
  or check was added to the product.
- **ALREADY-FIXED evidence.** `src/gui/shell/DeviceCard.cpp:101,113-116,122,129,137` hand the whole name;
  `src/gui/widgets/Knob.cpp:177-211,476-491,514-521` size and paint the caption; the fix commit `88cda5ed5a` is an
  ancestor of HEAD (`git merge-base --is-ancestor` EXIT=0); the ported regression is
  `tests/src/gui/DevicePanelTest.cpp:1316-1353`, registered in `tests/upstream-modifications.txt`.

## Other findings

- `MissingDevicesRound2Test` (ctest #221) is Not Run in this build tree: `ctest` cannot find its executable. It tests
  missing-device handling, not card captions; building it was left out of this unit.
- The Devices panel scrolls horizontally when a card's full captions are wider than the panel's viewport (the round 3
  screenshot's bottom scrollbar). That is the accepted consequence recorded in the landed fix's report, not a new
  defect; it was not changed here.
