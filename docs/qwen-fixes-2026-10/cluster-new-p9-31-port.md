FIXED

# Cluster new-p9-31-port: a zoom span at the maximum tick overflowed

The finding is **REAL**. `arrangement.zoom` with a `start`/`end` span forced the
end one tick past the start with `begin + 1` in signed `tick_t`
(`src/gui/ControlCommandsArrangerView.cpp`, formerly `:187`). Both arguments are
`tickProperty()` (0..INT_MAX, `src/core/ControlVocabulary.cpp:117-120`), so a span
starting at the maximum tick is in-contract: `begin + 1` overflowed (undefined
behaviour), wrapped negative, and `fitSpan` then divided by a negative/zero span
width, landing the view at the minimum zoom (4 px per bar) instead of fitting the
span at the end of the timeline.

## Evidence in the product files

- `src/gui/ControlCommandsArrangerView.cpp:190-195` (fixed) — the span's end floor
  is now saturated in `qint64`: `min(begin + 1, INT_MAX)`. Before the fix this was
  `std::max(begin + 1, args...)`, read back at `:187` after the fix was reversed
  this session (4b below).
- `src/gui/ControlCommandsArrangerView.cpp:107-116` (fixed) — `fitSpan` now forms
  the span width in `qint64` and floors it at one tick before the division, so a
  zero-width span at the maximum tick fits at the maximum zoom instead of dividing
  by zero bars. This also covers the `fit` paths (`fitRange` at `:89-104`), whose
  spans come from the loop/selection/song and reach the same function.
- `src/gui/ControlCommandsArrangerView.cpp:138-145` (fixed) and
  `src/gui/ArrangerZoom.cpp:142-146` (fixed) — the two view-middle anchors
  (`start + visibleTicks/2`) shared the same shape: a view starting at the last
  bar line added half the visible width past `INT_MAX` and wrapped. Both now
  saturate at the maximum tick in `qint64`. For every input that did not overflow,
  the result is identical.
- Reachability: the schema admits `start = end = INT_MAX`
  (`tickProperty` 0..0x7fffffff), and a song can carry material at the last tick
  (`ArrangerTimelineTest::theNavigatorRangeIncludesSongsNearTheTickLimit` and
  `aRulerLaneClickAtTheTickLimitNamesTheChordThere` in
  `tests/src/gui/ArrangerTimelineTestParts3.h` already drive clips there), so the
  span is reachable in-contract, not only from a malformed caller.

## Siblings checked, deliberately untouched

- `NoteEditor::zoomToSelection` (`src/gui/noteeditor/NoteEditorToolbar.cpp:501`)
  computes `last - first + 2 * room` in `int`, but notes are capped at
  `MaxSongLength` (1,919,808 ticks, `include/Song.h:81`; `Note::loadSettings`
  clamps at `src/core/Note.cpp:678`), so the span cannot approach `INT_MAX`.
- `NoteEditor::zoomToFit` (`src/gui/noteeditor/NoteEditor.cpp:389-390`) divides by
  the clip length, floored at one bar.
- `arrangement::anchoredViewStart` (`src/core/ArrangementEdits.cpp:543-552`) works
  in `double` throughout and is pinned by `ArrangementModesTest`.
- `SampleSelectionView::zoomToSelection` (`src/gui/SampleSelectionView.cpp:132-137`)
  was already flagged in `cluster-new-p10-351.md` as the same class on a frame
  count; it is a different domain (sample frames, not ticks) and left for its own
  job, as that report did.

## Regression test and test matrix

`tests/src/gui/ArrangerTimelineTestParts3.h` — `aZoomSpanAtTheMaximumTickDoesNotWrap`
(declared in `ArrangerTimelineTest.cpp`, slot list), next to its sibling
`aRulerLaneClickAtTheTickLimitNamesTheChordThere`.

| Path | How it is driven | Assertion |
|---|---|---|
| Normal path | `arrangement.zoom {start:0, end:4*Bar}` | view starts at 0, as before |
| Exhaustion (the bug) | a clip in the last bar, then `arrangement.zoom {start:INT_MAX, end:INT_MAX}` | view is at the scrollbar maximum and `pixelsPerBar()` is 400 (the maximum zoom), not 4 |
| Reconfiguration | the same case first fits an ordinary span, then the maximum-tick span | both fits land where they should |
| Evidence capture | `ZENE_EVIDENCE_DIR` set: `m_editor->grab().save(...)` after the assertions (the `TouchLayoutTest` convention) | the image shows the arranger at the last bars (bar labels ~11,184,811); unset, the case behaves exactly as before |
| Audio thread | not reached: `arrangement.zoom`, `fitSpan`, `zoomAnchor` and `keyboardAnchor` are GUI-only; the case never starts playback | not applicable |
| Platform | standard C++ (`qint64`, `std::max`/`std::min`), no Qt-6-only API; Qt 5.15/MSVC build the same code | - |

Determinism: a one-bar clip at the last bar line plus two `arrangement.zoom`
commands through the real registry; the assertions read `currentPosition()` and
`pixelsPerBar()` immediately after. No timer, sleep, thread or event-loop wait;
the capture's `processEvents()` is a single-threaded flush before `grab()`.

Visual evidence: `evidence/arranger-zoom-span-max-tick.png` in the log folder,
sha256 `e1deb651ff1d573b26f19dec9bf069992d0f125cfa2113fb2af83b6222c6434b`, rendered
by the case itself after the maximum-tick span fit. It shows the ruler at bars
11184811/11184812 — the last bars of the tick range — which is the state the fix
leaves the view in. (Without the fix the same case asserts 4 px per bar; the
assertion is the behaviour proof.)

## Commands and exit codes (this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-31-port.r2/logs`.

| Step | Command | EXIT | Log / result |
|---|---|---:|---|
| RED build (test only) | `cmake --build build --target ArrangerTimelineTest -j4` | 0 | `build-1.log`, `build-2.log` |
| RED test (first assertion, scroll position) | `./tests/ArrangerTimelineTest aZoomSpanAtTheMaximumTickDoesNotWrap` | 1 | `test-2-red.log` (then the assertion was moved to the zoom level, which is where the overflow shows) |
| GREEN build | `cmake --build build --target zene ArrangerTimelineTest -j4` | 0 | `build-3-green.log`, `build-4.log` |
| GREEN test | `ctest -R ArrangerTimelineTest --output-on-failure` (in `build/tests`) | 0 | `test-5-green.log`, `test-9-final.log`: `Totals: 54 passed` in the full run log (`test-4.log` shows the 54/1 split before the `fitSpan` floor) |
| 4b: save patch | `git diff -- src/gui/ArrangerZoom.cpp src/gui/ControlCommandsArrangerView.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| 4b: reverse | `git apply -R .../logs/fix.patch` | 0 | |
| 4b: RED build | `cmake --build build --target zene ArrangerTimelineTest -j4` | 0 | `build-5-red4b.log` |
| 4b: RED test | `ctest -R ArrangerTimelineTest --output-on-failure` | **8** | `test-6-red4b.log`: `FAIL! ... Actual (m_editor->pixelsPerBar()): 4 / Expected (400) / Loc: [ArrangerTimelineTestParts3.h(424)]` |
| 4b: restore | `git apply .../logs/fix.patch` | 0 | |
| 4b: GREEN build | `cmake --build build --target zene ArrangerTimelineTest ArrangerZoomBoundTest -j4` | 0 | `build-6-green4b.log` |
| 4b: GREEN test | `ctest -R 'ArrangerTimelineTest\|ArrangerZoomBoundTest' --output-on-failure` | 0 | `test-7-green4b.log`, `test-9-final.log` |
| Evidence run | `ZENE_EVIDENCE_DIR=.../logs/evidence ./tests/ArrangerTimelineTest aZoomSpanAtTheMaximumTickDoesNotWrap` | 0 | `test-8-evidence.log`; image sha256 above |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log`: all 8 gates PASS, `RESULT: PASS` |

## Files in the commit

- `src/gui/ControlCommandsArrangerView.cpp` — the saturated span floor, the
  `qint64`/one-tick floor in `fitSpan`, and the saturated view anchor.
- `src/gui/ArrangerZoom.cpp` — the saturated view-middle in `keyboardAnchor`.
- `tests/src/gui/ArrangerTimelineTest.cpp` — the slot declaration.
- `tests/src/gui/ArrangerTimelineTestParts3.h` — the regression case and its
  env-gated capture.
- `docs/qwen-fixes-2026-10/cluster-new-p9-31-port.md` — this report.

No registration lines were needed: both product files and both test files are
already in `tests/fork-sources.txt`, and the gates pass (`gates-1.log`).

## Limitations

- Local TSan does not run on this box; the change is integer arithmetic in GUI
  command handlers and adds no shared state, so there is no concurrency path to
  reason about.
- The two view-middle saturations (`zoomAnchor` "view", `keyboardAnchor` fallback)
  have no dedicated case of their own: driving a keyboard zoom with the view at
  the last bar line and no selection/playhead on screen needs the playhead parked
  off-view at the tick limit, which the existing tick-limit cases do not set up.
  They are the same one-line saturation as the pinned span fix and are covered by
  the full `ArrangerTimelineTest` run staying green.

## Other findings

- `src/gui/SampleSelectionView.cpp:132-137` (`zoomToSelection()`) computes
  `to() - from() + 2 * pad` in `int` on a source of more than ~INT_MAX/1.1 frames —
  already recorded in `cluster-new-p10-351.md`; left for its own job.
- `src/gui/ArrangerZoom.cpp:131` (`playhead`) compares `at <= start +
  visibleTicks(editor)` in `tick_t`: a view starting at the last bar line adds the
  visible width past `INT_MAX`. It only feeds the boolean "playhead on screen",
  so the wrap can misreport that one bit at the extreme end; the anchor it gates
  is now saturated regardless. Not changed here to keep this fix to the span.

## Self-check

- **The regression test FAILS without the fix and PASSES with it.** RED (4b):
  `git apply -R fix.patch` EXIT 0, `build-5-red4b.log` EXIT 0, `test-6-red4b.log`
  EXIT 8 with `Actual (m_editor->pixelsPerBar()): 4` against `Expected (400)` at
  `ArrangerTimelineTestParts3.h(424)`. GREEN: `git apply fix.patch` EXIT 0,
  `build-6-green4b.log` EXIT 0, `test-7-green4b.log` / `test-9-final.log` EXIT 0
  for both `ArrangerTimelineTest` and `ArrangerZoomBoundTest`.
- **The screenshot shows the driven state.** The case drives the real
  `arrangement.zoom` command with `start=end=INT_MAX` on a song ending in the last
  bar, then grabs the editor: ruler labels 11184811/11184812 are the last bars of
  the tick range, sha256 `e1deb651...`. Captured after the zoom, before the case
  ends; the assertions above it are the behaviour proof.
- **Deterministic: no wall-clock timing, sleeps or races.** One clip placement,
  two registry commands, two integers read back, and an env-gated `grab()` whose
  result is not asserted on. No `QTest::qWait`, sleep, thread or clock.
- **The fix is at the cause and complete.** The cause was the `begin + 1` floor at
  the span handler and the width division in `fitSpan` that consumed it; both are
  fixed where they are. Siblings: the `fit` paths reach the same `fitSpan`; the
  two view-middle anchors that add to a view start got the same saturation; the
  note-editor spans are capped at `MaxSongLength` and were left alone with the
  reason above. No header declaration changed.
- **No collateral damage.** No saved data, project format, journal or undo step
  changes: zoom and scroll are interface state, and no control command was added
  or re-schematised (the ControlCommandsSnapshot canary is untouched). Every
  non-overflowing input keeps its exact previous result (the ordinary-span leg of
  the case, and the whole `ArrangerTimelineTest`/`ArrangerZoomBoundTest` families,
  stay green). The saturation only changes inputs that previously overflowed.
- **Realtime/undo:** nothing on the audio thread is touched; no allocation, lock
  or logging is added anywhere. No new command, so no canary movement.
- **Gates:** `feature_check.py` EXIT 0, all eight gates PASS (`gates-1.log`).
- **Verdict is FIXED**, so the code-or-contract item does not apply; the RED
  assertion and the product evidence above are the reproduction.
- **Completion check** (`submit_check.py <worktree> new-p9-31-port`, EXIT 0,
  `submit-check-1.log`): PASS on commits, clean tree, report, tests and gates.
  Its ASK items are answered here: RED/GREEN above; determinism above (the seam
  is the injected `start=end=INT_MAX` span on a song whose last bar is at the
  tick limit); cause-and-complete and no-collateral above; the verdict is FIXED,
  so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.
- **Sibling commands in `ControlCommandsArrangerView.cpp`** (the check's list):
  `arrangement.zoom` is the fixed command. Its zoom-history siblings
  `arrangement.zoom_back` / `zoom_forward` / `zoom_toggle` (:231, :244, :257)
  all anchor through `arrangerzoom::keyboardAnchor`, whose view-middle fallback
  is one of the two saturations, and all three are exercised by the green
  `ArrangerTimelineTest` walk cases. `arrangement.fit_tracks` (:299) sets track
  heights and shares no tick arithmetic with the span; `arrangement.nudge`
  (:398) and `arrangement.select_clip` (:418) move/select clips and were not
  touched — their arithmetic is clip positions, already pinned by the same
  suite. `arrangement.set_tool` (:323), `window.tool_menu` (:356) and the
  remaining handlers named by the check (`get_state`, `modes`,
  `modifier_tools`, `navigator`, `next_transient`, `ruler_lanes`, `scroll`) are
  registered from other files or only read the zoom model; none computes a span
  end from a start tick, so none is affected by this saturation.
