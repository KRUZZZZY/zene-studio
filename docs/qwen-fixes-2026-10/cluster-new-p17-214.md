FIXED

# cluster new-p17-214 — Screen readers are not told about the chord lane

## Round-2 review and what changed

The fix and its regression test were accepted; the proof picture was not: it grabbed the painted lanes only, so the
image could not show the changed accessible description. The regression test's opt-in proof picture now composes the
lanes with the strings `QAccessible` hands a screen reader for that same live widget — its name and its description,
read at capture time — so the image itself shows that the description names chords and says a click on a chord moves
the play position to where it starts. Details and hashes under "Proof picture of the accessible description" below.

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

`src/gui/ArrangerRulerLanes.cpp:134` only (committed in round 1 as `42ff0835b9`): the description now reads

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

Declared as a private slot in `tests/src/gui/ArrangerTimelineTest.cpp:318-321` (next to the chord-lane test), defined in
`tests/src/gui/ArrangerTimelineTestParts2.h:441-484` as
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
code-line limit: the first placement there made it 501 (`logs r1 gates-1`), so the test moved whole to the next part and
Parts1 is byte-identical to its base again.

## Proof picture of the accessible description (round-2 review)

The opt-in hook now calls `saveRulerLanesProofPicture` (`tests/src/gui/ArrangerTimelineTest.cpp:205-243`). It draws the
widget's own paint into a white canvas and beneath it, as text:

- the heading "QAccessible for the ruler lanes above, read live from this widget (what a screen reader is handed):";
- `QAccessible::queryAccessibleInterface(lanes)->text(QAccessible::Description)` — read from the live widget at capture
  time, the same string the test asserts;
- `QAccessible::Name` ("Ruler lanes").

`logs/ruler-lanes-accessible-description.png` (1076x196, sha256
`d97f2b42fe33e8b314c0d44f32268a978963374280a0c20279392fd302283a7a`) shows the four lanes — Sections, Markers, Tempo,
**Chords** with the "G Major" band — and under them the description, including "tempo and chords along the song" and
"click a chord to move the play position to where it starts". This is the actual text a screen reader is handed for the
running widget; the picture could not otherwise contain it because the product paints no accessible text.

The real binary is still driven end to end over its control socket and captured with `window.screenshot`:
`logs/arranger-chord-lane.png` (1600x1000, sha256
`5c87021fff8ee9b1279694be4e9ff8d5df3a05eb8d1f61ebaedab2e2894f80ec`) shows the arrange view with the Chords lane and
its "G Major" band. It proves the state the finding describes in the shipped application; the description itself is in
the picture above and in the regression test.

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-214.r2/logs`. WT is
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-214`.

Build of the changed test and the proof picture:

| command | EXIT | log |
| --- | --- | --- |
| `cmake --build build --target ArrangerTimelineTest -- -j4` | 0 | `build-1.log` (`BUILD_EXIT=0`) |
| `cd build/tests && GUI_P17_214_PROOF_PNG=<logs>/ruler-lanes-accessible-description.png ./ArrangerTimelineTest theChordLaneIsInTheAccessibleDescription` | 0 | `test-1-shot.log` (`TEST_EXIT=0`), picture written |

Proof the test catches the bug (procedure 4b). The product fix is already committed as `42ff0835b9`, so a plain
`git diff -- src/gui/ArrangerRulerLanes.cpp` is empty; the patch is the commit's own diff:

| command | EXIT | log |
| --- | --- | --- |
| `git diff 42ff0835b9~1 42ff0835b9 -- src/gui/ArrangerRulerLanes.cpp > <logs>/fix.patch` | 0 | `fix.patch`, one hunk, the description line |
| `git apply -R <logs>/fix.patch` | 0 | `step-4b-red-green.log` (`REVERSE_EXIT=0`); also `build-2-red.log` after the rebuild |
| `cmake --build build --target zene ArrangerTimelineTest -- -j4` | 0 | `step-4b-red-green.log` (`BUILD_RED_EXIT=0`) |
| `cd build/tests && ./ArrangerTimelineTest theChordLaneIsInTheAccessibleDescription` | 1 | `step-4b-red-green.log` (`TEST_RED_EXIT=1`), also `test-2-red.log`: `'description.contains(QStringLiteral("chord"), Qt::CaseInsensitive)' returned FALSE. (Sections, markers and tempo along the song; ...)` at `Parts2.h:460` |
| `git apply <logs>/fix.patch` | 0 | `step-4b-red-green.log` (`APPLY_EXIT=0`) |
| `cmake --build build --target zene ArrangerTimelineTest -- -j4` | 0 | `step-4b-red-green.log` (`BUILD_GREEN_EXIT=0`) |
| `cd build/tests && ./ArrangerTimelineTest theChordLaneIsInTheAccessibleDescription` | 0 | `step-4b-red-green.log` (`TEST_GREEN_EXIT=0`), also `test-3-green.log` |
| `cd build/tests && ctest -R '^ArrangerTimelineTest$' --output-on-failure` | 0 | `test-4-family.log` (`CTEST_EXIT=0`, 100% passed) |

The GUI harness on the real binary:

| command | EXIT | log |
| --- | --- | --- |
| `QT_QPA_PLATFORM=offscreen python3 <logs>/gui-drive-chord-lane.py build/zene <logs>` | 0 | `gui-1-drive.log` (`GUI_EXIT=0`: "the chords lane is shown ok / a chord was set ok / the screenshot was written ok") |

The driver (kept in the log folder, not in the repository) starts `zene` headless via `tests/control_socket_harness.py`,
shows the chords lane with `arrangement.ruler_lanes`, sets a chord with `chord.set`, switches to the arrange view, waits
for the lane's 250 ms poll to lay it out, and captures `window.screenshot`.

## Gates

`FEATURE_CHECK_LOG_DIR=<logs>/gates-2 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <WT>`,
EXIT 0 (`gates-2.log`, the final content of this round):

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

Registration: no product file was added and no inherited file changed (the touched product file is a fork file already in
`tests/fork-sources.txt`), so the list files are untouched. The new proof-picture helper's complexity is within the gate
(no new complexity item).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED: `test-2-red.log` and
  `step-4b-red-green.log` (`TEST_RED_EXIT=1`, the assertion quoting the old description at `Parts2.h:460`); GREEN:
  `test-3-green.log` and `step-4b-red-green.log` (`TEST_GREEN_EXIT=0`). The reverse and re-apply of `fix.patch` and the
  two rebuilds are `REVERSE_EXIT=0`, `BUILD_RED_EXIT=0`, `APPLY_EXIT=0`, `BUILD_GREEN_EXIT=0` in the same log.
- **Deterministic: no wall-clock timing, sleeps or races.** The test waits on widget state with
  `QTRY_VERIFY`/`QTRY_COMPARE` (event-loop retries of the chord lane's own poll), clicks at an x derived from the fixed
  40 px/bar zoom `init()` sets, and gets its chord from `chord.set`. No timer value is asserted, no sleep. The proof
  picture only reads `laneRect`/`grab` and `QAccessible` after those waits and draws; it asserts nothing about time.
- **Fix at the cause and complete: every caller and sibling checked.** The description is one constructor string; its
  only reader is QAccessible. The lanes' accessible name, the context menu, `arrangement.ruler_lanes`, the chord lane's
  painting and its `transport.seek` click are unchanged and still consistent with the text; the three lanes already
  named stay named (asserted). No command family is involved, so there is no sibling command to reconcile.
- **No collateral damage.** No save, load, project, undo, transport, command-schema or limit change: the diff is one
  description string plus the test (and its opt-in picture). Old projects load exactly as before; nothing that could
  reject another caller was added.
- **ALREADY-FIXED / FALSE-POSITIVE item.** Not applicable: the verdict is FIXED.
- **Round-2 review item (proof picture).** Answered above: `logs/ruler-lanes-accessible-description.png` is a
  screenshot of the live widget plus the `QAccessible::Description` read from it, showing chords and the click-to-seek
  text; its sha256 is in the manifest.
- **Completion check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <WT> new-p17-214`: see
  `logs/submit.log`, `RESULT: PASS - submit`; its items (commits, clean tree, report verdict, changed tests, gates) and
  the five ASK bullets are answered here.

## Other findings

- `data/manual/index.html:168` says "Sections, markers and tempo have lanes of their own", stale for the chord lane
  since 0.5.0 E23. Not changed here: outside this finding's scope.
- The round-1 review noted two untracked `Testing/Temporary` logs predating it; `git status` is clean in this session
  and nothing of that kind is in this commit.
