FIXED

# Cluster gui-1202 — "Tab skips transient navigation when a clip has focus"

Verdict: **FIXED**. The finding is real: a click on a clip moves the keyboard focus into the clip, and the arranger's
Tab handler only claimed the key while the focused widget was exactly the `SongEditor`, so `QWidget::event` took Tab
for focus traversal and the play position never moved. The fix claims Tab / Shift+Tab from a focused clip as well, in
the same handler, so a clip-focused arranger behaves like a focused arranger. No control command was added and no
command, reversibility row or saved format changed.

## Why it is real (the cause, file:line)

- `src/gui/clips/ClipView.cpp:179` — `setFocusPolicy( Qt::StrongFocus );` in the `ClipView` constructor: a plain
  click on a clip gives that `ClipView` the keyboard focus. That is the state Luna's repro produced.
- `src/gui/ArrangerClipKeys.cpp:329` (before the fix, `:332`) — `return QApplication::focusWidget() == editor;`
  in `claimsTransient`: the key was claimed only for the editor widget itself, never for a focused clip.
- `src/gui/clips/ClipView.cpp` had **no** `event()` override before this change, so Tab / Backtab pressed on a
  focused clip ran `QWidget::event` → `focusNextPrevChild` before any key handler — the same trap
  `src/gui/editors/SongEditor.cpp:411-413` already documents for the editor and why it intercepts in `event()`.
  `SongEditor::event` never sees a key delivered to a child widget, so the old interception could not help.
- Observed and reproduced this session by the new test on the unfixed product
  (`test-1-red.log`, `test-10-red.log`, ctest EXIT=8):
  `FAIL! : tabWithAClipFocusedReachesTheTransients() 'std::abs(next - 58) <= 6' returned FALSE. (Tab with a clip
  focused went to 30, burst at 58)` and `FAIL! : tabAtTheLastTransientKeepsThePositionAndTheFocus()
  'QApplication::focusWidget() == view' returned FALSE. (Tab moved the focus out of the arranger)`. That is exactly
  Luna's "position remained at 1.1.1 and focus moved to the Views control".

## The fix

| File | Change |
| --- | --- |
| `src/gui/ArrangerClipKeys.cpp:322-331` | new `holdsArrangerFocus(editor, focus)`: the editor itself **or** a `ClipView` inside it; `claimsTransient` (`:333-341`) returns it, so a text field or any other widget still keeps Tab (only `ClipView`/editor pass, and only inside this editor) |
| `src/gui/clips/ClipView.cpp:646-666` | new `ClipView::event()`: a `KeyPress` is offered to `arrangerkeys::handleTransientKey` — the same dispatcher `SongEditor::event` calls — before `QWidget::event` can take Tab for traversal; every other event and key goes to `QWidget::event` unchanged |
| `include/ClipView.h:168` | the `event( QEvent * )` override declaration |
| `src/gui/editors/SongEditor.cpp:412` | comment: the focused arranger *and* a focused clip claim the keys |
| `include/ArrangerClipKeys.h:63-64,78-80` | the documented contract ("only while the arranger itself has the focus") now names a focused clip |
| `docs/050-features/Q050-468.md` | the focus guard description and the "Known limits" line match the fixed behaviour |
| `tests/upstream-modifications.txt` | one entry each for `include/ClipView.h` and `src/gui/clips/ClipView.cpp` (inherited files), with the reason |
| `tests/fork-sources.txt`, `tests/all-sources.txt` | register the new test part header (all-sources regenerated with its own recipe; `bash tests/all-sources-reproduce.sh` prints REPRODUCES) |

Tests: `tests/src/gui/ArrangerKeysNavigatorTest.cpp` gains the two slot declarations and the include of
`tests/src/gui/ArrangerKeysNavigatorTestParts1.h`, which holds the definitions (Gate 7 split: with the slots inline the
file measured 512 code lines and the file-length ratchet failed — `gate-1-feature-check.log`; after the split it is
under the limit again — `gate-2-feature-check.log`).

The old path is unchanged: with the editor itself focused, `SongEditor::event` still claims the key through
`claimsTransient` (the four pre-existing slots pass, `test-11-green.log`), Ctrl/Alt/Meta+Tab still pass through, and a
focused text field still keeps Tab (`tabDoesNotTouchTextEntry`, same log).

## Test matrix

| Path | Case | Where |
| --- | --- | --- |
| normal | click a clip (focuses the `ClipView`), Tab → the next burst transient, Shift+Tab → the previous one, focus stays on the clip | `tabWithAClipFocusedReachesTheTransients` |
| failure / exhaustion | at the last transient the position stays, the refusal is announced, and Tab does **not** move the focus out of the arranger | `tabAtTheLastTransientKeepsThePositionAndTheFocus` |
| reconfiguration | the arranger itself focused (the original slots), a focused `QLineEdit`, Ctrl/Alt+Tab | `tabMovesToNextTransientAndShiftTabToPrevious`, `tabWithNoTransientLeavesPositionAndSays`, `tabDoesNotTouchTextEntry`, `otherChordsAreNotClaimed` (unchanged, green) |
| audio thread | no audio-path code touched: the change is one GUI key filter and one seek command call; `arrangement.next_transient` stays `not_mutating` and `transport.seek` records itself | `ControlReversibilityTableDevices.cpp:217` unchanged |
| undo | a key move records no undo step (the command is `not_mutating`); nothing about journaling changed | same |
| platform | Qt 5.15/Qt 6 API only (`QEvent`, `QKeyEvent`, `dynamic_cast`, `QWidget::event`); no Qt-6-only call, no `windows.h`, no `std::filesystem` | build of `zene`, the test and 18 sibling targets of the changed header (EXIT=0) |

Determinism: no sleeps and no wall-clock time. The focus state is produced by a real `QTest::mousePress`/`mouseRelease`
on the clip and awaited with the existing bounded `QTest::qWaitFor` (5 s, the file's own idiom for focus); the key is
delivered synchronously with `QTest::keyClick`; the play position is read from the song after each key. The transient
positions come from the injected fixture audio (`test::burstAudio(200, {10, 58, 106, 154})`, deterministic samples),
not from a timer.

## RED → GREEN (product change reverted, then restored)

Product diff saved to `logs/fix.patch` (`git diff -- src/gui/ArrangerClipKeys.cpp include/ArrangerClipKeys.h
include/ClipView.h src/gui/clips/ClipView.cpp src/gui/editors/SongEditor.cpp`), all logs in
`~/.config/kads/zene/state/runs/gui-1202-session-tab-and-shift-tab-move-the-play--4a2f1a27cf19.r1/logs/`.

| Step | Command | Log | Exit |
| --- | --- | --- | --- |
| save the fix | `git diff -- src/gui/ArrangerClipKeys.cpp include/ArrangerClipKeys.h include/ClipView.h src/gui/clips/ClipView.cpp src/gui/editors/SongEditor.cpp > logs/fix.patch` | `step4b-final.log` | 0 |
| revert it | `git apply -R logs/fix.patch` | `step4b-final.log` | 0 |
| rebuild unfixed | `cmake --build build --target zene ArrangerKeysNavigatorTest -j4` | `build-10-red.log` | 0 |
| RED run | `cd build/tests && ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure` | `test-10-red.log` | **8** (2 failed: the two new slots, quoted above) |
| restore the fix | `git apply logs/fix.patch` | `step4b-final.log` | 0 |
| rebuild fixed | `cmake --build build --target zene ArrangerKeysNavigatorTest -j4` | `build-11-green.log` | 0 |
| GREEN run | `cd build/tests && ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure` | `test-11-green.log` | **0** (1/1 passed) |

An earlier identical cycle on the inline-slot layout gave the same verdicts (`test-3-red.log` EXIT=8,
`test-4-green.log` EXIT=0, `build-3-red.log`/`build-4-green.log` EXIT=0).

Direct run of the two slots with the fix (`./ArrangerKeysNavigatorTest tabWithAClipFocusedReachesTheTransients
tabAtTheLastTransientKeepsThePositionAndTheFocus`): `test-2b-green-direct.log`, EXIT=0, `Totals: 4 passed, 0 failed`.

Family — every test target that includes the changed header (`ClipView.h`, `SampleClipView.h`, `MidiClipView.h`):
built with `cmake --build build --target ArrangerClipboardKeysTest ArrangerFileDropTest ArrangerKeysNavigatorTest
ArrangerOverlaysVideoLaneTest ArrangerTimelineTest AutomationLaneChildGuiTest BrowserDragUrlTest ClipMuteRepaintTest
ClipWaveformEditTest FolderSummaryLaneTest MidiClipLinkedEditTest MidiClipLinkedTransposeTest MidiClipStepMenuTest
SampleClipContextMenuTest TouchLayoutTest TrackGripContrastTest TrackViewDeferredLifetimeTest SampleClipWarpEditTest
SampleClipWarpRefusalTest -j4` (`build-5-family.log`, EXIT=0) and run with
`ctest -R '^(...the same 19...)$' --output-on-failure` (`test-5-family.log`, EXIT=0, 19/19 passed).

## GUI harness and the driven interaction

The keyboard path cannot be driven over the control socket (no command injects a key, and adding one is forbidden for a
bug fix), so the interaction is driven by the GUI test above — a real `QGuiApplication` with the shell's own
`MainWindow`, a real click and real `QTest::keyClick` events — and the socket harness is run beside it to prove the
built binary still starts, is drivable and renders:

| Step | Command | Log | Exit |
| --- | --- | --- | --- |
| socket GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene logs/shots` | `gui-1-harness-control-shell.log` | 0 (`PASS: shell control-surface driver (every check held)`) |
| interaction capture | temporary `grab()` lines added to the new slot, then removed; driver patch kept as `logs/screenshot-driver.patch`; `./ArrangerKeysNavigatorTest tabWithAClipFocusedReachesTheTransients` | `build-6/7-screenshot.log`, `test-6/7-screenshot.log` | 0 |

`logs/shots/clip-tab-1-clip-focused.png` (pen/`1.1.1`), `clip-tab-2-after-tab.png` (position `1.1.11`: the playhead
and the transport readout moved after the Tab), `clip-tab-3-after-shift-tab.png` (back to `1.1.1` after Shift+Tab),
`clip-tab-2b-arranger-after-tab.png` (the arranger the key acted on). `logs/shots.sha256.txt` (verbatim):

```
abc1790fe0494f0e9dd3bb45b5f33e084404b31fffaec63853a992e6205a657c  clip-tab-1-clip-focused.png
eab88236550a994e8ca4a67216dfa1eff8074a2bff468abfb6d156fb78256740  clip-tab-2-after-tab.png
9b71e32897d5b003bc1613d262eb9255d2f8be1951b55a9f741068977747f3e9  clip-tab-3-after-shift-tab.png
bd6c6cb0f4976b782e89804eb75707ae60364a6764807c98a792ac5a80e69500  clip-tab-2b-arranger-after-tab.png
981b2ba654a218b5c20ece5736d5785e4ee96257318197b55a7155b81610356f  shell-arrange.png
bca390b2ad3b524bf2558d364893072269f7fce92f971745de6d8f7032034da0  shell-edit.png
41bf7684e1be80219927b3e5a2f49cfb93a5e04929b3e14797ca8b1373cc86f2  shell-mix.png
``` After the capture the test file was restored byte for byte
(`cmp logs/test-intended.patch logs/test-restored.patch`, identical) and rebuilt (`build-8-final.log` EXIT=0,
`test-8-final.log` EXIT=0).

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gate-2-feature-check.log`,
EXIT=0, unpiped):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

The first run was red on `file-length` (`gate-1-feature-check.log`, EXIT=1:
`REGRESSION: new file over 500 lines: tests/src/gui/ArrangerKeysNavigatorTest.cpp (512)`); the Gate 7 split fixed it.
The gate baseline and limits were not touched.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: `ctest` EXIT=8 with
  both new slots failing (`test-10-red.log`, quoted above). Restored: `ctest` EXIT=0, 1/1 (`test-11-green.log`).
  `git apply -R` and `git apply` both EXIT=0 (`step4b-final.log`).
- **The test is deterministic.** No wall-clock timing, sleeps or retries. The seam is the focus state made by a real
  click (`QTest::mousePress`/`mouseRelease` on the clip view) and awaited with the file's existing bounded
  `QTest::qWaitFor`; the transients are the injected fixture samples of `test::burstAudio(200, {10, 58, 106, 154})`, so
  the expected ticks are constants. Keys are delivered synchronously; the position is read back from `Song::getPlayPos`.
- **The fix is at the cause and complete.** `handleTransientKey`'s only caller was `SongEditor::event`
  (`src/gui/editors/SongEditor.cpp:413`); the focused-clip path now reaches the same function from the widget that owns
  the focus, so both entry points run one handler and one command. The guard change is shared by both callers
  (`claimsTransient` → `holdsArrangerFocus`), so the editor path and the clip path cannot drift. The arranger's other
  keys (`arrangerkeys::handle` from `SongEditor::keyPressEvent`) already reached the editor from a focused clip because
  Qt propagates unhandled key events to the parent widget; only Tab is special, and only Tab needed the interception —
  checked in `src/gui/ArrangerClipKeys.cpp:302-320` and `src/gui/editors/SongEditor.cpp:421-424`. Other users of the
  same widget: `AutomationClipView`, `MidiClipView`, `PatternClipView`, `SampleClipView` inherit `ClipView::event`, so
  every clip kind behaves the same; a `ClipView` of another `TrackContainerView` (no `SongEditor` ancestor) is
  untouched (`dynamic_cast` fails and the event goes to `QWidget::event`).
- **No collateral damage.** No saved data, format, project loading or command table was touched; the only product
  behaviour that changes is Tab/Shift+Tab on a focused clip, which used to traverse the focus and now seeks like the
  menu items do. No limit or check was added. A focused text field still keeps Tab (`tabDoesNotTouchTextEntry`), Ctrl
  and Alt chords still pass through (`otherChordsAreNotClaimed`) — both green in `test-11-green.log`. The 19 targets
  that include the changed header were rebuilt and pass (`build-5-family.log`, `test-5-family.log`).
- **ALREADY-FIXED / FALSE-POSITIVE:** not this verdict — the bug reproduces on this branch (RED logs above).
- **Not verified / limits.** TSan does not run on this box; the change adds no shared state (a focus check and a GUI
  key handler only), so there is no race to reason about. The screenshots are grabbed from the offscreen platform, so
  the clip body renders very dark in the arranger lane; the transport position readout and the playhead marker carry
  the state shown. I did not replay the full Luna sweep against a live instance — the key path is proven by the GUI
  test and the shots, not by a human-driven session.

## Other findings

- `tests/upstream-modifications.txt` holds several duplicate entries for the same path (for example
  `src/gui/clips/ClipView.cpp` is listed ten times and `tests/CMakeLists.txt` dozens of times). I appended one new line
  per changed inherited file as the rule asks and left the duplicates alone; a dedupe is a housekeeping job of its own.
- In the offscreen theme a sample clip's body is nearly indistinguishable from the empty lane at 80 px/bar (visible
  in `logs/shots/clip-tab-2b-arranger-after-tab.png`); contrast of the clip body on the lane background may be worth a
  separate look, and I did not measure it here.
