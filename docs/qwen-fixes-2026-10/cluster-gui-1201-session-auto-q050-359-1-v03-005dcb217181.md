FIXED

# cluster gui-1201-session-auto-q050-359-1-v03-005dcb217181 — long oscillator captions run together in the device card

## Verdict: REAL, fixed at the cause

The finding is real: in the TripleOscillator card, neighbouring knob captions are drawn with a gap of one
word space, so `Osc 1 coarse detuning`, `Osc 1 fine detuning right` and `Osc 1 stereo phase-detuning` read
as one continuous run of words.

Where the defect lives:

- `src/gui/shell/DeviceCard.cpp:331` (before this branch's fix) — the parameter grid's horizontal gap was
  `tokens::space::xs`, i.e. 4 px (`include/DesignTokens.h:100`).
- `src/gui/widgets/Knob.cpp:177` (`Knob::updateFixedSize`) makes every knob exactly as wide as its whole
  caption (the accepted gui-1129 decision), and `src/gui/widgets/Knob.cpp:476` (`Knob::drawLabel`) centres
  that caption inside the knob with no inset. So two captions in neighbouring grid columns are separated by
  the grid's gap and nothing else: 4 px, which at the caption font's 10 px pixel size
  (`src/gui/shell/DesignTokens.cpp:325`) is about one word space — the reason the names read as one string.

Reproduced on this branch before the fix, with this tree's binary, by the same driver that takes the
evidence screenshot (log `gui-2-before.log`, EXIT 0): `shots/gui-1201-before.png`
(sha256 `5f0a8386949bea863aaef993c22b52941b29a2d472981b71f5f6a1a14e73e57f`, see the table below) and its
crop `shots/crop-captions-before.png` show
`Osc 1 coarse detuningOsc 1 fine detuning rightOsc 1 stereo phase-detuning`. The regression test measures
the same gap and reports **5 px** (`test-1-red-direct.log`).

## The fix

`src/gui/shell/DeviceCard.cpp:335` — the knob grid's horizontal gap is `tokens::space::lg` (12 px), the gap
the Inspector's own caption grid keeps (`src/gui/shell/InspectorPanel.cpp:380`), with the reason in a
comment. One line of product code; no command, no model, no save data, no undo step, nothing on the audio
thread.

After the fix, with the same driver and the same interaction (log `gui-3-after-final.log`, EXIT 0):
`shots/gui-1201-device-card.png` (sha256 `e890c506bda1b9abbf493c6b7ed94c99c3df98c919cad6a8a21dcd6356313275`)
and `shots/crop-captions-after.png` show each name as its own label.

## Regression test

`tests/src/gui/DevicePanelTest.cpp:1223` — `aKnobCaptionKeepsItsDistanceFromTheNext()`, in the file that
already covers this panel (so it builds with `DevicePanelTest`, which already depends on the
`tripleoscillator` and `amplifier` modules, `tests/CMakeLists.txt:3486`). It builds the TripleOscillator
card in a real `DevicePanel`, takes each knob's caption rectangle the way `Knob::drawLabel` paints it
(`captionRect`), and asserts the tightest gap between two captions painted side by side on one row is at
least `tokens::space::md` (8 px) — the floor below which two names read as one run of words.
Helpers `captionRect`, `sideBySide` and `tightestCaptionGap` are at `tests/src/gui/DevicePanelTest.cpp:188`,
`:198` and `:205`.

It has no skip, no `QEXPECT_FAIL`, no sleep, no timer and no clock: it reads the laid-out geometry of the
widgets it just built, so it is deterministic and platform-independent (the gap is the layout's spacing
constant; font metrics only decide where the columns land).

## Commands and exit codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-auto-q050-359-1-v03-005dcb217181.r1/logs`.

| step | command | EXIT | log |
| --- | --- | --- | --- |
| RED build (test only, no fix) | `cmake --build build --target DevicePanelTest -j4` | 0 | `build-1-red.log` |
| RED run | `cd build/tests && ./DevicePanelTest aKnobCaptionKeepsItsDistanceFromTheNext` | **1** | `test-1-red-direct.log` |
| GREEN build (fix applied) | `cmake --build build --target zene DevicePanelTest -j4` | 0 | `build-2-green.log` |
| GREEN run | `cd build/tests && ./DevicePanelTest aKnobCaptionKeepsItsDistanceFromTheNext` | 0 | `test-2-green-direct.log` |
| family | `cd build/tests && ctest -R DevicePanelTest --output-on-failure` | 0 | `test-3-ctest-family.log` |
| product patch | `git diff -- src/gui/shell/DeviceCard.cpp > LOGS/fix.patch` | 0 | `fix.patch` |
| 4b revert | `git apply -R LOGS/fix.patch` | 0 | — |
| 4b build without the fix | `cmake --build build --target DevicePanelTest -j4` (`Building CXX object src/CMakeFiles/lmmsobjs.dir/gui/shell/DeviceCard.cpp.o`) | 0 | `build-3-reverted.log` |
| 4b run: must FAIL | `cd build/tests && ./DevicePanelTest aKnobCaptionKeepsItsDistanceFromTheNext` | **1** | `test-4-red-without-fix.log` |
| 4b re-apply | `git apply LOGS/fix.patch` | 0 | — |
| 4b build with the fix | `cmake --build build --target zene DevicePanelTest -j4` | 0 | `build-4-reapplied.log` |
| 4b run: must PASS | `cd build/tests && ./DevicePanelTest aKnobCaptionKeepsItsDistanceFromTheNext` | 0 | `test-5-green-with-fix.log` |
| before screenshot (fix reverted again) | `git apply -R LOGS/fix.patch` ; `cmake --build build --target zene -j4` ; `QT_QPA_PLATFORM=offscreen python3 LOGS/gui-drive.py build/zene tests LOGS/shots/gui-1201-before.png` | 0 / 0 / 0 | `build-5-before-shot.log`, `gui-2-before.log` |
| final build | `git apply LOGS/fix.patch` ; `cmake --build build --target zene DevicePanelTest -j4` | 0 / 0 | `build-6-final.log` |
| final family | `cd build/tests && ctest -R DevicePanelTest --output-on-failure` | 0 | `test-6-ctest-family-final.log` |
| GUI harness (after) | `QT_QPA_PLATFORM=offscreen python3 LOGS/gui-drive.py build/zene tests LOGS/shots/gui-1201-device-card.png` | 0 | `gui-3-after-final.log` |
| gates | `FEATURE_CHECK_LOG_DIR=LOGS/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | `gates-1.log` |

The 4b evidence in the two failure logs is the assertion itself:

```
FAIL!  : DevicePanelTest::aKnobCaptionKeepsItsDistanceFromTheNext() 'gap >= tokens::space::md' returned FALSE.
         (the closest two captions on one row leave 5 px between them, under the 8 px a reader needs to see
         them as two names)
```

Gate table (`gates-1.log`, `gates-2-with-report.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no
new item), file-length PASS (no new item), `RESULT: PASS`, exit 0.

One command is **not** evidence of a regression, and is listed so nobody reads its log as one:
`ctest -R 'DevicePanelTest|MainWindowTest|PanelShortcutsTest|InspectorChannelRoutingTest|MixerPinnedStripsTest|AccessibleShellSizingTest|DesignTokensTest'`
(`test-7-neighbours.log`, EXIT 8) reports six of those binaries "Not Run" — they are not built in this tree,
which is pre-configured with `zene` and the test targets that were asked for. The one that is built,
`DevicePanelTest`, passed. No other built test constructs a `DeviceCard` with parameters: the only other
references are `tests/src/gui/CarlaVst2HostingTest.cpp:333` (finds the card, asserts no geometry) and the
helper in `tests/src/gui/CarlaVst2TestSupport.h`.

## Screenshots

| file | sha256 | how |
| --- | --- | --- |
| `shots/gui-1201-before.png` (1600x1000) | `5f0a8386949bea863aaef993c22b52941b29a2d472981b71f5f6a1a14e73e57f` | `window.screenshot window=main` of the running `build/zene`, driven by `LOGS/gui-drive.py` with the product patch reverted |
| `shots/gui-1201-device-card.png` (1600x1000) | `e890c506bda1b9abbf493c6b7ed94c99c3df98c919cad6a8a21dcd6356313275` | the same driver and the same interaction with the fix applied (final binary; the same hash twice, `gui-1.log` and `gui-3-after-final.log`) |
| `shots/crop-captions-before.png` / `-after.png` | — | the caption rows of the two shots above, cropped (PIL) so the difference is visible at a glance |

The driver opens the Devices panel through `window.toggle {"editor": "devices"}` — the command the bottom
region's Devices tab itself dispatches (`src/gui/ControlCommandsWindow.cpp:203-211`, "a panel id … a
region's tabs … dispatch exactly this") — then `track.add {"type": "instrument"}`, `plugin.load` of the
build's TripleOscillator, `window.select {"track": …}`, and only then `window.screenshot`. It asserts the
card exists in the panel's own `describe()` reply before it captures, and exits 0 only when every reply was
`ok` and the PNG was written. No sleeps: the harness's bounded readiness poll (`control.ping` until
`engine_ready`) is the only wait.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Proved in
  both directions this session. Reverted: build `build-3-reverted.log` (EXIT 0, it recompiled
  `DeviceCard.cpp.o`), run `test-4-red-without-fix.log` **EXIT 1** with `leave 5 px between them`. Applied:
  build `build-4-reapplied.log` (EXIT 0), run `test-5-green-with-fix.log` **EXIT 0**. The first RED build
  before the fix (`build-1-red.log` + `test-1-red-direct.log`, EXIT 1) shows the same failure.
- **The test is deterministic.** It uses no clock, no timer, no sleep and no thread: it builds the panel,
  reads the `QRect`s of the captions `Knob::drawLabel` paints from the laid-out widgets, and compares the
  minimum gap with the design token `tokens::space::md`. The only seam it needs is the widget geometry
  itself; nothing is injected and no event loop turn is waited for beyond the `processEvents()` the panel's
  own `rebuild()` path needs (the same pattern the file's existing card tests use).
- **The fix is at the cause and complete.** The cause is one number in one layout: the parameter grid's
  horizontal spacing in `DeviceCard::buildParameters`. Checked its callers and siblings: `buildParameters`
  is called only from the `DeviceCard` constructor, and the same file has no other grid of captioned knobs;
  the two other caption grids in the shell were already at or above the new gap
  (`src/gui/shell/InspectorPanel.cpp:380` `lg`, `src/gui/shell/InspectorChannelRouting.cpp:182` `md`), so
  `DeviceCard.cpp:331` was the outlier. The switches row below the grid keeps its `md` spacing and is
  unaffected (its captions each sit behind an LED indicator). Nothing else reads that spacing value.
- **No collateral damage.** The change is a layout constant: no model, no save data, no command, no undo
  entry, no `ControlCommandsSnapshot` entry, no audio-thread code. Old projects load exactly as before (the
  card is derived from the device's models at draw time; nothing about it is persisted). The card was
  already as wide as its widest caption needs (gui-1129), and the Devices panel already scrolls
  horizontally when that is wider than the panel — both screenshots show the same scrollbar, only longer by
  the 8 px per column gap; no control is covered and every knob stays visible. The limit the test asserts
  (>= 8 px) is below the fix's 12 px, so a platform with wider font metrics does not trip it.
- **ALREADY-FIXED / FALSE-POSITIVE: not applicable.** The verdict is REAL and FIXED: the code at
  `src/gui/shell/DeviceCard.cpp:331` set the gap to 4 px, the screenshot pair shows the run of words before
  and the separated names after, and the test measured 5 px before / passes after.

## Other findings

- `DevicePanelTest` prints `Error loading icon pixmap "knob02": "File not found"` in this offscreen test
  environment (visible in every run above, e.g. `test-2-green-direct.log`). Pre-existing, unrelated to this
  finding, not touched.
- Nothing else was changed: `git diff` for this cluster is the one spacing line plus its comment and the
  test.
