FIXED

# cluster new-p17-214 — Screen readers are not told about the chord lane

## Verdict

REAL, fixed. The ruler lanes' accessible description at `src/gui/ArrangerRulerLanes.cpp:134` (the constructor,
the finding's historical line 127) read:

> Sections, markers and tempo along the song; click a section to select it, drag it to move its material on every
> track, click a marker to jump there; double-click either to zoom to it

It never named the chord lane, although the widget has had one since 0.5.0 E23
(`include/ArrangerRulerLanes.h:62-66`: "a fourth lane, the CHORD TRACK ... a click on a chord moves the play position
there (transport.seek)"). The lane is drawn at `src/gui/ArrangerRulerLanes.cpp:305-323` (`paintChords`), it takes room
whenever the chord track holds a chord (`laneDrawn`, and `followChordTrack` at `src/gui/ArrangerRulerLanes.cpp:170-173`),
and a click on a chord sends `transport.seek` from `chordAt` (`src/gui/ArrangerRulerLanes.cpp:325-334`). A screen-reader
user with the lane displayed was told nothing about it or its action.

## Fix

`src/gui/ArrangerRulerLanes.cpp:134` only: the description now reads

> Sections, markers, tempo and chords along the song; click a section to select it, drag it to move its material on
> every track, click a marker to jump there, click a chord to move the play position to where it starts;
> double-click a section or a marker to zoom to it

"double-click either" became "double-click a section or a marker" because "either" no longer names the two things it
referred to once four lanes are listed. The description is still one static string set in the constructor: it names
what the widget can show, exactly as the other three lanes stay named while the preference hides them, so an empty
chord track or a hidden lane does not silence it (the lanes' context menu brings the lane back). No command, undo,
save/load, audio-path or other behaviour changed; no control command was added.

Siblings checked: the accessible name stays "Ruler lanes" (`src/gui/ArrangerRulerLanes.cpp:133`); the chord lane has no
other accessible text; the description is the only place that lists the lanes (the sentence in `data/manual/index.html`
is a separate, pre-existing stale one, see Other findings). No translation file carries the old string.

## Regression test

Declared as a private slot in `tests/src/gui/ArrangerTimelineTest.cpp:276-279` (next to the chord-lane test), defined in
`tests/src/gui/ArrangerTimelineTestParts2.h:441-487` as
`ArrangerTimelineTest::theChordLaneIsInTheAccessibleDescription`. It reads the string through the interface a screen
reader asks — `QAccessible::queryAccessibleInterface(lanes)->text(QAccessible::Description)` — not only the widget
property, the way `tests/src/gui/AccessibilityWalkTest.cpp:114` reads names.

The matrix it drives:

| path | driven | asserted |
| --- | --- | --- |
| normal: chord lane on screen | `chord.set` (2 bars long at bar 2, root 7); the lane's own 250 ms poll lays it out | lane rect non-empty and the lanes took exactly the chord lane's height; `QAccessible::Description` names "chord" and "play position"; sections/markers/tempo still named |
| the described action | a real `QTest::mouseClick` on the chord lane over the chord | play position moves to the chord's start (2 bars) — the same `transport.seek` the description now promises |
| empty (chord removed) | `control.undo` twice (the seek, the chord) | chord lane takes no room again, the accessible description unchanged |
| reconfiguration | `arrangement.ruler_lanes {"chords": false}` then true | lane takes no room, description unchanged, preference restored for the cases after it |
| audio thread | not driven: the string is set once in the constructor on the GUI thread; no process/render path is touched | — |
| platform | `QAccessible::queryAccessibleInterface`/`text`, `QString::tr/contains(QLatin1String, Qt::CaseInsensitive)` — Qt 5.15-safe, no Qt-6-only API | — |

Determinism: no sleeps or wall-clock assertions. The lane is laid out by the widget's own poll and the test waits on the
resulting widget state with `QTRY_VERIFY`/`QTRY_COMPARE` (event-loop retries, not a sleep); the click's x comes from
`TimeLineWidget::markerX` at the 40 px/bar zoom `init()` sets, and the chord comes from the product's `chord.set`. The
proof picture is opt-in behind `GUI_P17_214_PROOF_PNG`, like the existing `GUI_1201_PROOF_PNG`.

The definition lives in the Parts2 file because the file-length gate keeps `ArrangerTimelineTestParts1.h` at its 500
code-line limit: my first placement there made it 501 (`gates-1.log`, GATES_EXIT=1), so the test moved whole to the
next part and Parts1 is byte-identical to its base again (`gates-6-file-length.log`, EXIT 0).

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-214.r1/logs`. WT is
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-214`.

RED (test before the fix, built first):

| command | EXIT | log |
| --- | --- | --- |
| `cmake --build build --target ArrangerTimelineTest -- -j4` | 0 | `build-1.log` |
| `cd build/tests && ./ArrangerTimelineTest theChordLaneIsInTheAccessibleDescription` | 1 | `test-1-red.log` |

The failure was the finding itself: `'description.contains(QStringLiteral("chord"), Qt::CaseInsensitive)' returned
FALSE. (Sections, markers and tempo along the song; ... double-click either to zoom to it)`.

Final cycle, with the test in its committed form (test moved to Parts2, QAccessible assertion added):

| command | EXIT | log |
| --- | --- | --- |
| `cmake --build build --target zene ArrangerTimelineTest -- -j4` | 0 | `build-9-final.log` (`BUILD_EXIT=0`) |
| `cd build/tests && ./ArrangerTimelineTest theChordLaneIsInTheAccessibleDescription` | 0 | `test-12-final-green.log` (sanity, fix in place) |
| `git apply -R <logs>/fix.patch` | 0 | `build-10-red.log` (`REVERSE_EXIT=0`) |
| `cmake --build build --target zene ArrangerTimelineTest -- -j4` | 0 | `build-10-red.log` (`BUILD_EXIT=0`) |
| `cd build/tests && ./ArrangerTimelineTest theChordLaneIsInTheAccessibleDescription` | 1 | `test-13-red.log` (`TEST_EXIT=1`, fails on the old description) |
| `git apply <logs>/fix.patch` | 0 | `build-11-green.log` (`APPLY_EXIT=0`) |
| `cmake --build build --target zene ArrangerTimelineTest -- -j4` | 0 | `build-11-green.log` (`BUILD_EXIT=0`) |
| `cd build/tests && ./ArrangerTimelineTest theChordLaneIsInTheAccessibleDescription` | 0 | `test-14-green.log` (`TEST_EXIT=0`) |
| `cd build/tests && ctest -R '^ArrangerTimelineTest$' --output-on-failure` | 0 | `test-15-family.log` (`CTEST_EXIT=0`) |
| `cd build/tests && GUI_P17_214_PROOF_PNG=<logs>/chord-lane.png ./ArrangerTimelineTest theChordLaneIsInTheAccessibleDescription` | 0 | `test-16-shot.log` (`SHOT_EXIT=0`) |

`<logs>/fix.patch` was written by `git diff -- src/gui/ArrangerRulerLanes.cpp > <logs>/fix.patch` (exit 0); it holds
one hunk, the description line, and nothing else. An earlier complete cycle on the Parts1 placement
(`build-5-proof-red.log`/`test-6-proof-red.log`: 0/1; `build-6-proof-green.log`/`test-7-proof-green.log`: 0/0) is
superseded by the final cycle above.

## GUI harness and pictures

The changed entry point is the ruler lanes widget in the running application. It was driven through the product's own
control socket with `zene`, not by calling a handler:

```
cd <WT> && QT_QPA_PLATFORM=offscreen python3 <logs>/gui-drive-chord-lane.py build/zene <logs>
GUI_EXIT=0   (log gui-4-drive.log: "the chords lane is shown ok / a chord was set ok / the screenshot was written ok")
```

The driver (kept in the log folder, not in the repository) starts the real `zene` headless via
`tests/control_socket_harness.py`, shows the chords lane with `arrangement.ruler_lanes`, sets a chord with `chord.set`,
switches to the arrange view, waits for the lane's 250 ms poll to lay it out, and captures `window.screenshot`:

- `logs/arranger-chord-lane.png` — 1600x1000 desktop screenshot of the arrange view; the ruler lanes show
  Sections / Markers / Tempo / **Chords**, the chord lane carrying the "G Major" band. sha256
  `1fd0688aa9ef93feae7a16c4e0d4cdac02676dbf14924fa077a942ea62926339`.
- `logs/chord-lane.png` — the lanes widget alone as the test grabbed it after the click, showing the same four lanes
  and the chord band. sha256 `710a1e2ffdac69a4426aa538adbb3668ec5d301828b6341eac1997dfc73c1d5d`.

Limitation, stated rather than hidden: the changed text is not painted by the product, so no screenshot can show it.
The pictures show the state the finding describes (the chord lane on screen with its chord); the text itself is
asserted by the test through `QAccessible::Description`, the string a screen reader is handed.

## Gates

`FEATURE_CHECK_LOG_DIR=<logs>/gates-7 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <WT>`,
EXIT 0 (`gates-7.log`):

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

The first run (`gates-1.log`, GATES_EXIT=1) failed file-length with `NEW: new file over 500 lines:
tests/src/gui/ArrangerTimelineTestParts1.h (501)`; after moving the test to Parts2 the file-length gate passed alone
(`gates-6-file-length.log`, EXIT 0) and the full table above passed. The same table was run again on the committed tree
(`gates-8.log`): every gate PASS, `GATES_EXIT=0`. Registration: no product file was added and no inherited file changed
(the touched product file is a fork file already in `tests/fork-sources.txt`), so the list files are untouched.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED: `test-13-red.log`, EXIT 1,
  the assertion quoting the old description; GREEN: `test-14-green.log`, EXIT 0. The reverse and re-apply of
  `fix.patch` and the two rebuilds are in `build-10-red.log` (`REVERSE_EXIT=0`, `BUILD_EXIT=0`) and `build-11-green.log`
  (`APPLY_EXIT=0`, `BUILD_EXIT=0`).
- **Deterministic: no wall-clock timing, sleeps or races.** The test waits on widget state with
  `QTRY_VERIFY`/`QTRY_COMPARE` (event-loop retries of the chord lane's own poll), clicks at an x derived from the fixed
  40 px/bar zoom `init()` sets, and gets its chord from `chord.set`. No timer value is asserted, no sleep.
- **Fix at the cause and complete: every caller and sibling checked.** The description is one constructor string; its
  only reader is QAccessible. The lanes' accessible name, the context menu, `arrangement.ruler_lanes`, the chord lane's
  painting and its `transport.seek` click are unchanged and still consistent with the text; the three lanes already
  named stay named (asserted). No command family is involved, so there is no sibling command to reconcile.
- **No collateral damage.** No save, load, project, undo, transport, command-schema or limit change: the diff is one
  description string plus the test. Old projects load exactly as before; nothing that could reject another caller was
  added.
- **ALREADY-FIXED / FALSE-POSITIVE item.** Not applicable: the verdict is FIXED.
- **Completion check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <WT> new-p17-214`: every item PASS,
  `RESULT: PASS - submit`, `SUBMIT_EXIT=0` (`submit-2.log`); commits on the branch, working tree clean, the report's
  verdict, the changed tests and the gates are the items it checked, and the five ASK items are the bullets above.

## Other findings

- `data/manual/index.html:168` says "Sections, markers and tempo have lanes of their own", stale for the chord lane
  since 0.5.0 E23. Not changed here: outside this finding's scope.
