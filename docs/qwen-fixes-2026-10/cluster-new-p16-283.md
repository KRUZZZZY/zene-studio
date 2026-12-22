FIXED

# Cluster new-p16-283 — Navigator End stops one bar short

Finding: `src/gui/ArrangerNavigator.cpp` (Luna's patrol, "BUG 6", historical lines 341, 350).
Round 2 answers the review that sent round 1 back: the GUI proof now captures the End key being pressed
on the navigator itself, with the strip on screen.

## Verdict and evidence

**REAL, fixed on `bugs/qwen-new-p16-283`.**

The End key derived its target from the song's length, while the navigator strip draws and scrolls
against a span with a bar to spare:

- `src/gui/ArrangerNavigator.cpp:222` — `follow()` gives the slider the range
  `setRange(0, std::max<tick_t>(start, spanTicks() - view))`, so the navigator's last position (its
  maximum) is `spanTicks() - view`.
- `src/gui/ArrangerNavigator.cpp:366-372` — `spanTicks()` is
  `max((song length + 1) * ticksPerBar, start + view)`: one bar past the song's last bar.
- Before the fix, `keyScrolls` computed `const tick_t song = length * ticksPerBar;` and
  `case Qt::Key_End: to = song - view; break;` — exactly one bar before the range's maximum.
- `arrangement.scroll` (`src/gui/ArrangerNavigator.cpp:404-412`) clamps only to the arranger's
  scroll bar (`SongEditor::updateScrollBar`, `src/gui/editors/SongEditor.cpp:675-678`:
  `length * ticksPerBar`), which the navigator's end is inside whenever the view is at least one bar
  wide, so nothing else moved the target.

The fix, unchanged since round 1: `src/gui/ArrangerNavigator.cpp:341-342` computes
`const tick_t end = spanTicks() - view;` with a comment naming `follow()`, and `:351` uses it for
`Qt::Key_End`. `spanTicks() >= start + view` for every input, so this is exactly the maximum `follow()`
sets. The product file is byte-identical to `8258a64328`; the train merge `d1cbeb45f7` did not touch it
(`git diff --stat 8258a64328 d1cbeb45f7 -- src/gui/ArrangerNavigator.cpp tests/src/gui/ArrangerKeysNavigatorTest.cpp`
printed nothing).

Siblings and callers checked:

- `keyScrolls` is reached only from `Navigator::keyPressEvent` (`:204-208`), which accepts the keys it
  handles, so `QAbstractSlider`'s own End handling never runs; the slider path
  (`sliderChange` → `arrangement.scroll`, `:157-161`) is unchanged.
- The other keys in the same switch are relative to `start` (Left/Right/Page Up/Page Down) or zero
  (Home) and are unchanged.
- `Qt::Key_End` for the arranger exists only here; the other `Key_End` handlers are the model key stepper
  (`src/gui/AccessibleWidgets.cpp:329`) and the comp strip's own lanes (`src/gui/CompSwipeStrip.cpp:472`).
- Both users of the song end stay consistent: the scroll bar keeps `length * ticksPerBar`
  (`SongEditor::updateScrollBar`), the navigator keeps `(length + 1) * ticksPerBar` (`spanTicks`), and End
  now asks for the navigator's end, which the scroll bar can still reach while the view is at least a bar
  wide. For a narrower view the scroll bar clamps to the song's last bar — the furthest the arranger can
  go — instead of overshooting.

Behaviour that changes, in full: End now lands on the navigator's maximum instead of one bar before it,
and when the view already extends past the song's end (so the navigator's maximum equals the current
start) End leaves the position alone instead of scrolling backwards. Nothing else moves: no saved data,
no serialisation, no control command, no undo step.

## Round 2: the GUI proof the review asked for

Round 1's capture was rejected: `logs/gui-end-driver.py:59` reached the end position with
`arrangement.scroll`, so the picture showed neither the key nor the strip. That driver is superseded and
is not part of this proof.

Why a socket-only driver could never show the strip: nothing in the product calls
`installArrangerNavigator` (`src/gui/ArrangerNavigator.cpp:429`); `git log -S installArrangerNavigator`
shows it only ever arrives with its definition and the GUI tests, and `navigatorBar()` returns null in
the running shell. The strip exists in the GUI process that installs it, as
`ArrangerKeysNavigatorTest::initTestCase` does (`tests/src/gui/ArrangerKeysNavigatorTest.cpp:117`).

So the capture is now taken inside the regression test, around the real key press:

- `tests/src/gui/ArrangerKeysNavigatorTest.cpp:378` — `proofShot("ZENE_NAVIGATOR_SHOT_BEFORE")`, the
  strip and the arranger before the key;
- `:379` — `QTest::keyClick(nav, Qt::Key_End)`, a real `QKeyEvent` delivered by Qt's event system to the
  `Navigator` widget, which runs `Navigator::keyPressEvent` → `keyScrolls`;
- `:380` — `QCOMPARE(positionNow(), end)`: the arranger must stand on the slider's maximum;
- `:381` — `proofShot("ZENE_NAVIGATOR_SHOT_AFTER")`, the state the key leaves.

`proofShot` (`:578-585`) runs the control surface's own `window.screenshot` command — the same handler
the socket invokes through `ControlRegistry::invoke` — with the absolute path from the environment
variable, and `QVERIFY2`s that it succeeded. When the variables are unset (every ordinary CI run) no file
is written and the test is unchanged.

The captures, from `test-4-capture-green.log` (EXIT 0):

- `navigator-end-before.png` — sha256 `190fbb706a060da84122a6cae6958f0985f1694fb027b9e48573296d7163558d`,
  122597 bytes. The arranger shows bars 1 to 18; the navigator strip under it (the 600 px strip starting
  at the panel's left edge) has its viewport frame at its far left, with the Chorus band, the Drop marker
  flag and the loop bracket drawn.
- `navigator-end-after.png` — sha256 `ce7bd3418c04dd706e9956d804754598765d9dbc01399c631a19ee0662d24cb3`,
  120535 bytes. The same run, one line later: the arranger shows bars 26 to 43 (the 42-bar song's end)
  and the strip's viewport frame stands at the strip's far right — the navigator's maximum, which is what
  End did not reach before the fix.

Both images are written into
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-283.r2/logs/ui/` by the test binary; the run is
`build/tests` with the two variables set (exact command in the table below). The GUI harness itself,
`tests/control-shell.py`, was also run against the rebuilt `zene`: EXIT 0,
`PASS: shell control-surface driver (every check held)`.

## Regression test

`tests/src/gui/ArrangerKeysNavigatorTest.cpp:369` — slot `endStopsAtTheNavigatorsEnd`, in the existing
test file for the arranger keys and the navigator. It reads the navigator's own range off the slider,
drives the real key with `QTest::keyClick(nav, Qt::Key_End)` and asserts the arranger starts exactly at
the maximum:

| Path | Case |
| --- | --- |
| Normal | End from the start lands on `nav->maximum()` (`spanTicks() - view`) |
| Failure (the bug) | the unfixed build lands `Bar` short: `positionNow()` 4522 vs 4714 |
| Exhaustion | a second End stays there (the maximum is re-derived from the new start) |
| Reconfiguration | the song grows by a clip at bar 60: `nav->maximum()` moves out, End reaches the new maximum |
| Audio thread | `keyScrolls` is GUI-thread only; no audio-path file is touched |
| Platform | plain `tick_t` arithmetic in the existing key handler; no new API, no Qt-6-only call |

Determinism: no wall-clock reads, sleeps or threads. The play position, zoom and song length are set
through the test's own helpers; `arrangerzoom::visibleTicks` and `nav->maximum()` are read from the live
widget; `QTest::keyClick` delivers the key synchronously. The capture writes only when
`ZENE_NAVIGATOR_SHOT_BEFORE` / `ZENE_NAVIGATOR_SHOT_AFTER` name an absolute path.

## Commands and exit codes

`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-283`,
`L` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-283.r2/logs`.

Round 2 (all of it run in this session):

| Step | Command | EXIT |
| --- | --- | --- |
| Capture build | `CCACHE_DISABLE=1 cmake --build build --target zene ArrangerKeysNavigatorTest -j4 > L/build-1-capture.log 2>&1` | 0 |
| First capture run | `cd build/tests && ZENE_NAVIGATOR_SHOT_BEFORE=L/ui/navigator-before-end.png ZENE_NAVIGATOR_SHOT_AFTER=L/ui/navigator-after-end.png ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure > L/test-1-capture.log 2>&1` | 0 |
| 4b: save product patch | `git diff 8258a64328^ 8258a64328 -- src/gui/ArrangerNavigator.cpp > L/fix.patch` | 0 |
| 4b: reverse it | `git apply -R L/fix.patch` | 0 |
| 4b: unfixed rebuild | `CCACHE_DISABLE=1 cmake --build build --target zene ArrangerKeysNavigatorTest -j4 > L/build-2-red.log 2>&1` | 0 |
| 4b: unfixed run | `cd build/tests && ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure > L/test-2-red.log 2>&1` | **8** |
| 4b: restore | `git apply L/fix.patch` | 0 |
| 4b: fixed rebuild | `CCACHE_DISABLE=1 cmake --build build --target zene ArrangerKeysNavigatorTest -j4 > L/build-3-green.log 2>&1` | 0 |
| 4b: fixed run | `cd build/tests && ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure > L/test-3-green.log 2>&1` | 0 |
| Proof capture (final images) | `cd build/tests && ZENE_NAVIGATOR_SHOT_BEFORE=L/ui/navigator-end-before.png ZENE_NAVIGATOR_SHOT_AFTER=L/ui/navigator-end-after.png ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure > L/test-4-capture-green.log 2>&1` | 0 |
| Capture hashes | `cd L/ui && sha256sum navigator-end-before.png navigator-end-after.png > L/gui-1-sha256.log` | 0 |
| Family build | `CCACHE_DISABLE=1 cmake --build build --target ArrangerTimelineTest ArrangerClipboardKeysTest ArrangerOverlaysVideoLaneTest CanvasKeyboardTest PanelShortcutsTest -j4 > L/build-4-family.log 2>&1` | 0 |
| Family run | `cd build/tests && ctest -R '^(ArrangerKeysNavigatorTest\|ArrangerTimelineTest\|ArrangerClipboardKeysTest\|ArrangerOverlaysVideoLaneTest\|CanvasKeyboardTest\|PanelShortcutsTest)$' --output-on-failure > L/test-5-family.log 2>&1` | 0 (6/6) |
| GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene L/ui > L/gui-2-control-shell.log 2>&1` | 0 (`PASS: shell control-surface driver (every check held)`) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py WT > L/gates-1.log 2>&1` | 0, `RESULT: PASS` (8/8) |

Results read from those logs:

- 4b RED: `FAIL!  : ArrangerKeysNavigatorTest::endStopsAtTheNavigatorsEnd() Compared values are not the
  same / Actual (positionNow()): 4522 / Expected (end): 4714 / Loc:
  tests/src/gui/ArrangerKeysNavigatorTest.cpp(380)`, `Totals: 19 passed, 1 failed`, ctest
  `0% tests passed`.
- 4b GREEN: `1/1 Test #571: ArrangerKeysNavigatorTest ... Passed`, `100% tests passed out of 1`.
- Family: `100% tests passed out of 6`.
- Gates: every row PASS, complexity and file-length `no new item in your files`.

Builds use `CCACHE_DISABLE=1` because this lane cannot write ccache's temporary directory; compiler and
flags are unchanged. The 4b patch is taken from the fix commit (`8258a64328^..8258a64328`) instead of
`git diff -- src/gui/ArrangerNavigator.cpp`, which is empty now that the fix is committed; the reversed
tree printed the old line (`song = length * ticksPerBar`) before the RED build.

Round 1 (previous session, still on the branch) had the same RED/GREEN outcome and produced the rejected
GUI capture; it is not used as proof here.

## Files committed

- `src/gui/ArrangerNavigator.cpp` (the fix, committed in `8258a64328`, unchanged since)
- `tests/src/gui/ArrangerKeysNavigatorTest.cpp` (the regression test; this round adds the two
  `proofShot` calls and the `proofShot` helper)
- `docs/qwen-fixes-2026-10/cluster-new-p16-283.md`

No new file, so `tests/fork-sources.txt` / `tests/upstream-modifications.txt` are unchanged (the product
file and the test file are already registered, `tests/fork-sources.txt:2339` and `:3340`). No control
command added, so `ControlCommandsSnapshot` is untouched. No audio-path file, no header, no undo path.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Step 4b:
  `git diff 8258a64328^ 8258a64328 -- src/gui/ArrangerNavigator.cpp > L/fix.patch` (EXIT 0),
  `git apply -R L/fix.patch` (EXIT 0), rebuild (EXIT 0), `ctest -R '^ArrangerKeysNavigatorTest$'`
  **EXIT 8** with `FAIL!` at `tests/src/gui/ArrangerKeysNavigatorTest.cpp:380` (`4522` vs `4714`); then
  `git apply L/fix.patch` (EXIT 0), rebuild (EXIT 0), the same ctest **EXIT 0** (`100% tests passed out of
  1`). Logs: `L/test-2-red.log`, `L/test-3-green.log`.
- **The test is deterministic.** No wall-clock, sleeps, timers or races. Inputs: a fresh project, clips at
  fixed ticks, `arrangement.zoom` to 40 px per bar through the real command, the play position set by
  `Song::setPlayPos`. The oracle is the live `QAbstractSlider::maximum()` and
  `SongEditor::currentPosition()`, both read synchronously; the key is delivered synchronously by
  `QTest::keyClick`. The two proof captures are written only when the environment names their paths and do
  not affect any assertion.
- **The fix is at the cause and complete.** The cause is the End target, so that is the only product line
  changed, and it now reads the same `spanTicks()` that `follow()` uses for the range maximum
  (`src/gui/ArrangerNavigator.cpp:222`, `:342`, `:351`). Every key in the same switch, both entry points
  (`keyPressEvent` and the slider's `sliderChange`) and the other `Key_End` handlers in the tree were
  checked (listed above) and are consistent.
- **No collateral damage.** No saved data, loader or serialiser changes; old projects load exactly as
  before. No limit or check is added. Outside the bug, End with a view already past the song's end now
  stays put instead of scrolling backwards — the same maximum the slider reports, which is the reported
  behaviour. A view narrower than one bar still ends at the arranger's scroll maximum (the song's last
  bar). The capture writes nothing unless the proof environment variables are set.
- **Verdict is FIXED**, so the ALREADY-FIXED/FALSE-POSITIVE contract item does not apply; the pre-fix code
  is quoted above at its historical lines and the RED run shows it failing.
- **GUI proof (the round-1 send-back).** The captured state is produced by pressing End on the navigator
  widget, not by a command: `QTest::keyClick(nav, Qt::Key_End)` at
  `tests/src/gui/ArrangerKeysNavigatorTest.cpp:379`, with `proofShot` (the control surface's
  `window.screenshot` handler) on either side, `:378` and `:381`. The strip is on screen in both images
  because this GUI process installs it (`:117`); the product never calls `installArrangerNavigator`, so
  no socket-only driver can show it. Hashes: `190fbb706a060da84122a6cae6958f0985f1694fb027b9e48573296d7163558d`
  (before) and `ce7bd3418c04dd706e9956d804754598765d9dbc01399c631a19ee0662d24cb3` (after).

## Other findings

- Nothing in the product installs the navigator strip: `installArrangerNavigator`
  (`src/gui/ArrangerNavigator.cpp:429`, declared in `include/ArrangerNavigator.h:47`) is called only from
  `tests/src/gui/ArrangerKeysNavigatorTest.cpp:117,469`. `Navigate > Show Navigator` /
  `arrangement.navigator` therefore has no strip to show in the running application. This is why the
  round-1 socket capture could not contain the strip and why the proof is taken in the GUI test. Out of
  this finding's scope; not changed here.
- `tests/fork-sources.txt` lists `src/gui/ArrangerNavigator.cpp` twice (lines 2339 and 2351). Harmless for
  the gate (it passes), but the duplicate entry is a registration smell for whoever owns that file.
