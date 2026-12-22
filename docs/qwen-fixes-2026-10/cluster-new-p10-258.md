FIXED

# Cluster new-p10-258 - "Compact routing view hides send amounts"

## The finding

`src/gui/MixerStripInfo.cpp:208-216` (historical): `routingDetail` calls
`routeLabels(info, !compact)`, so the compact density drops every send amount, even though the
routing view contract says amounts appear when they are not full. In compact routing view, a send
at 0.25 is shown only by its destination, just like a full send. Proposed fix: keep amounts in
compact routing labels and collapse the resulting labels onto the single line.

## Verdict: FIXED (the bug is REAL)

Evidence (all read this session):

1. The contract, `include/MixerStripInfo.h:111-113`:
   "The routing view's lines: where the signal comes from ("<- Kick"), where it goes (WITH EACH
   SEND'S AMOUNT WHEN NOT FULL) and the hardware output; @a compact keeps one line each way."
   Compact is documented as a line-count property only; amounts are unconditional.
2. The bug, `src/gui/MixerStripInfo.cpp:211` (before this fix):
   `const QStringList labels = routeLabels(info, !compact);` - the amount flag is tied to the
   density flag, so every compact routing label loses its amount.
3. The amount itself is formatted in exactly one place, `src/gui/MixerStripInfo.cpp:115`:
   `if (withAmount && route.amount < 0.995) { label += " %1%" ... }` - full sends stay bare by
   design; only the flag was wrong.
4. Line collapsing in compact mode does not need amounts dropped:
   `src/gui/MixerStripInfo.cpp:214-217` already collapses each direction with
   `arrowLine(kTo, labels)` / `arrowLine(kFrom, info.inputs)`.
5. The sole caller, `src/gui/MixerStripTags.cpp:127`, dispatches
   `routingView() ? routingDetail(info, compact) : routingSummary(info, compact)` with the
   density-derived `compact` (`MixerStripTags.cpp:118`, `mixerviewoptions::compactDensity()`).
   A repository-wide search this session found no other `routingDetail`/`routingSummary` caller.

Deviation from the scout's test plan (checked, not assumed): the scout expected the Lead strip's
compact tooltip to contain "Verb 50%". It cannot: every channel auto-sends to Master first -
`src/core/Mixer.cpp:2755-2765` (`clearChannel` -> `createChannelSend(index, 0)`, "send only to
master") - and the compact `arrowLine` shows only the first send plus a "+N" count, so the
pre-fix tooltip on the Lead strip is "-> Master +1", never reaching Verb. The regression test
therefore asserts the contract at the pure-function level
(`routingDetail(info, true) == "-> Verb 50% +1"`) and drives the real strip with the Master send
set partial (through `mixer.send_to`, the same command `initTestCase` uses), asserting the
tooltip (full unelided text, `src/gui/MixerStripTags.cpp:111`) contains "Master 25%".

## The fix

One line, `src/gui/MixerStripInfo.cpp:211`:

```diff
-	const QStringList labels = routeLabels(info, !compact);
+	const QStringList labels = routeLabels(info, true);
```

`routingDetail` now always requests amounts, in both densities; the compact branch keeps its
existing `arrowLine` collapse, and full sends (>= 0.995) still print bare via `routeLabel`
(`:115`). Expanded routing detail already passed `true` (`!compact` was true there), so that path
is byte-for-byte unchanged.

## Siblings and callers checked (kept consistent, unchanged)

| site | amounts? | verdict |
|---|---|---|
| `src/gui/MixerStripInfo.cpp:202` `routingSummary` -> `routeLabels(info, false)` | no | unchanged: its contract (`include/MixerStripInfo.h:108-110`) promises receiver names only; the new test pins both densities of it |
| `src/gui/MixerStripInfo.cpp:236` `spokenText` -> `routeLabels(info, true)` | yes | unchanged: already correct, as the scout noted |
| `src/gui/MixerStripTags.cpp:127` (sole dispatch) | routes by view | unchanged: routing view in compact density now keeps amounts; mix view still summarizes without them |

No header changed, so no wider rebuild was needed beyond `zene` + the test.

## Test matrix

The regression slot is `theCompactRoutingViewKeepsTheSendAmount`
(`tests/src/gui/MixerModesTest.cpp:356`), deterministic, UI-thread only, no sleeps or timing.

| path | what is exercised | result |
|---|---|---|
| normal | partial send (0.5 Verb, 0.25 Master) in compact routing view, pure function + driven strip via `window.mixer_view`/`mixer.send_to` | green with fix (`logs/test-green-proof.log`); red without (`logs/test-red-proof.log`, EXIT 8) |
| failure | the fix reverted (`git apply -R logs/fix.patch`) | FAIL: actual `"-> Verb +1"`, expected `"-> Verb 50% +1"` - the compact label drops the amount; re-applied, PASS |
| exhaustion | many sends collapsed by `arrowLine` ("+1" tail) | asserted in the pure checks; amounts of collapsed sends stay unshown by the pre-existing collapse design - not changed here |
| reconfiguration | view/density/strip_width toggled by the test, then restored to mix/expanded/normal and the Master send restored to amount 1.0 | subsequent slots unaffected (full suite green, `Totals: 34 passed, 1 failed` pre-fix -> all pass post-fix) |
| audio thread | `routingDetail` runs on the interface thread from `MixerStripTags::apply` during the mixer's half-second sync; nothing new allocates, locks or logs on the audio thread | no realtime impact |
| platform | `QString::arg`/`qRound` only; Qt 5.15 and Qt 6 | builds under the installed Qt 6.12 offscreen |

## GUI evidence (screenshot of the changed entry point in use)

The test drives the mixer itself - `window.mixer_view {view: routing, density: compact,
strip_width: wide}` plus `mixer.send_to` (Lead -> Master, 0.25) - settles the layout with
`QCoreApplication::processEvents()` (the idiom the existing markup proof test uses), asserts the
tooltip, then captures through the product's own `window.screenshot` command via the suite's
`saveProof` seam (`tests/src/gui/MixerModesTest.cpp:156`):

- `docs/ui-logs/new-p10-258/compact-routing-window.png`
  (sha256 `796f48c24f26d58eed3a2ade91f45ab38b50a3ed3f879b7460343e363e79fbe0`) - opened and checked
  this session: mode bar shows View=Routing and Density=Compact active, and the Lead strip's
  routing line reads "Master 25%".
- `docs/ui-logs/new-p10-258/compact-routing-labels.png`
  (sha256 `169b3d98022e5548bb51cf88797ae21863e8e9ff14a3bae1470ee18b00ac9bea`) - the 4x crop of that
  label: "Master 25%" is legible. Before the fix the same label would read only "Master".

Run: `MIXER_TAGS_PROOF_DIR=<worktree>/docs/ui-gui-capture ./MixerModesTest
theCompactRoutingViewKeepsTheSendAmount` from `build/tests` (`logs/test-proof-3.log`, EXIT 0,
label rect `QRect(349,905 56x13)`). The two PNGs were moved to `docs/ui-logs/new-p10-258/` for
the commit (hashes identical before and after the move).

## What was run

All builds `cmake --build build --target ... -j4` from the worktree root; all tests
`ctest -R MixerModesTest --output-on-failure` from `build/tests`. Logs in
`~/.config/kads/zene/state/runs/new-p10-258.r1/logs/`.

| # | command (short) | log | EXIT |
|---|---|---|---|
| 1 | build `MixerModesTest` (scout-shaped test) | `build-1.log` | 0 |
| 2 | ctest (pre-fix) | `test-red-1.log` | 8 - new slot FAIL: tooltip `"-> Master +1"` (Master-first auto-send; see deviation above) |
| 3 | build (refined test) | `build-4.log` | 0 |
| 4 | ctest (pre-fix, refined test) | `test-red-2.log` | 8 - FAIL: actual `"-> Verb +1"`, expected `"-> Verb 50% +1"` (`MixerModesTest.cpp:370`) |
| 5 | build `zene MixerModesTest` (with fix) | `build-5.log` | 0 |
| 6 | ctest (with fix) | `test-green-1.log` | 0 |
| 7 | proof capture run (label 6px, layout unsettled) | `test-proof-2.log` | 0 (picture discarded; led to the `processEvents()` settle) |
| 8 | build (after settle edit) | `build-6.log` | 0 |
| 9 | proof capture run | `test-proof-3.log` | 0 - label rect `QRect(349,905 56x13)`, "Master 25%" legible |
| 10 | ctest (final test shape) | `test-green-2.log` | 0 |
| 11 | `git diff -- src/gui/MixerStripInfo.cpp > logs/fix.patch` | `fix.patch` | 0 |
| 12 | `git apply -R logs/fix.patch` | - | 0 |
| 13 | build `zene MixerModesTest` (fix reverted) | `build-red-proof.log` | 0 |
| 14 | ctest (fix reverted) | `test-red-proof.log` | 8 - same FAIL as #4 (`Totals: 34 passed, 1 failed`) |
| 15 | `git apply logs/fix.patch` | - | 0 |
| 16 | build `zene MixerModesTest` (fix restored) | `build-green-proof.log` | 0 |
| 17 | ctest (fix restored) | `test-green-proof.log` | 0 - `100% tests passed out of 1` |
| 18 | `python3 .../feature_check.py <worktree>` (pre-commit, 3 changed files) | `feature-check-1.log` | 0 - `RESULT: PASS`, all eight rows PASS |
| 19 | `python3 .../feature_check.py <worktree>` (post-commit, 5 changed files) | `feature-check-2.log` | 1 - `no-upstream-regression` FAIL: the two proof PNGs were undeclared (`docs/` allows only `.md`) |
| 20 | declared both PNGs in `tests/upstream-modifications.txt` (same convention as `docs/ui-logs/050-ui-shell/shell-mix.png`, lines 1211-1213 there), then `feature_check.py` again | `feature-check-3.log` | 0 - `RESULT: PASS` |
| 21 | `python3 .../submit_check.py <worktree> new-p10-258` | `submit-check-1.log` | 1 - `gates` FAIL (the #19 finding); fixed by #20 |
| 22 | `python3 .../submit_check.py <worktree> new-p10-258` (after #20) | `submit-check-2.log` | 0 - `RESULT: PASS - submit`, all rows PASS |

Intermediate iteration builds `build-2.log`/`build-3.log` (EXIT 2) were test-authoring compile
errors (missing namespace qualification, `QScopeGuard` misuse) on the way to #3; they touched no
product code.

## Self-check

1. **Regression test red/green:** `tests/src/gui/MixerModesTest.cpp`,
   `theCompactRoutingViewKeepsTheSendAmount`. RED without the fix: `logs/test-red-proof.log`
   (EXIT 8, actual `"-> Verb +1"` vs expected `"-> Verb 50% +1"`, produced by
   `git apply -R logs/fix.patch` + rebuild). GREEN with it: `logs/test-green-proof.log`
   (EXIT 0). Both runs execute the whole `MixerModesTest` family (35 slots), so the rest of the
   family is covered in both states.
2. **Determinism:** no sleeps, wall-clock timing or races. The slot drives commands and
   `syncMixer()` synchronously and reads the tooltip immediately; the only event processing is
   one `processEvents()` so strip widths settle before the screenshot (same idiom as
   `aChannelNameWithMarkupIsShownAsCharacters`). No skips added (`QSKIP`/`QEXPECT_FAIL` absent).
3. **Cause and completeness:** the cause is the `!compact` flag at
   `src/gui/MixerStripInfo.cpp:211`, conflating line collapsing with amount visibility. Every
   caller/sibling was checked (table above): the sole dispatch
   (`MixerStripTags.cpp:127`), `routingSummary` (`:202`, deliberately amount-free per
   `MixerStripInfo.h:108`) and `spokenText` (`:236`, already `true`) are consistent and
   unchanged; the new slot pins `routingSummary` in both densities so the boundary cannot drift.
   No header changed; `zene` and `MixerModesTest` rebuilt.
4. **No collateral damage:** one line in UI formatting code. No project/save format, no undo, no
   audio-thread code is touched; old projects load identical data (amounts are display-only).
   Nothing new is rejected or limited. Behaviour outside the bug is unchanged: expanded routing
   detail already requested amounts, the mix-view summary is untouched, full sends still print
   bare, and the compact `arrowLine` collapse (first send + "+N") is exactly as before - only the
   named send's amount now appears when it is not full. Realtime: `routingDetail` runs on the
   interface thread only; no allocation/lock/log added anywhere near the audio thread. No
   control commands added.
5. **GUI evidence:** driven through the real widgets/commands (`window.mixer_view`,
   `mixer.send_to`, mode bar state) and captured with the product's `window.screenshot`
   (`docs/ui-logs/new-p10-258/compact-routing-window.png` + 4x label crop, sha256 in the GUI
   evidence section and in `proof.json`). The picture was opened and read this session: Routing +
   Compact are the active modes and the Lead strip shows "Master 25%" - the state this fix
   changes (pre-fix: "Master").

## Other findings

- The scout's planned assertion ("Verb 50%" in the Lead strip tooltip) does not hold for any
  channel: the automatic Master send is first in `m_sends`
  (`src/core/Mixer.cpp:2765`) and compact `arrowLine` names only the first send. That collapse
  is the documented compact behaviour (`MixerStripInfo.h:112`, "keeps one line each way"), not
  part of this bug; noted here so a future fixture does not re-derive it the hard way.
- At `strip_width: narrow` (40 px, `src/gui/MixerViewOptions.cpp:95`) the visible label may
  still elide the amount; the tooltip and accessible name carry the full text
  (`src/gui/MixerStripTags.cpp:111-112`). Pre-existing elision design (`setLines`), outside this
  finding, not changed.
