FIXED

# cluster-new-p17-57: Moving a folder summary clip can move its contents before tick zero

## Verdict: REAL, and fixed here

The lane sent the raw mouse delta to the move commands, so dragging the first
summary clip left past the song's start was refused outright (and, in the
selected route, likewise) instead of landing at tick zero the way the copy
path already clamped (`FolderSummaryLane.cpp:390`: `copySpan(span, std::max(0,
span.start + delta))`). No clip ever went negative in storage: the commands
refuse a delta that would pass zero (`src/core/ControlCommandsArrangeTools.cpp:269`
for `track.folder_move`, `src/core/ControlCommandsFolderSpans.cpp:291` for
`track.folder_span_move`) and `Clip::movePosition` also clamps at 0
(`src/core/Clip.cpp:297`). The defect is the missing clamp in the lane:
`moveSpan()` (`src/gui/tracks/FolderSummaryLane.cpp:180`) forwarded `delta`
unchanged, and `finishDrag()`'s selected branch (`:398-406`) did the same.

## Fix (`src/gui/tracks/FolderSummaryLane.cpp` only, no header, no new command)

- `moveSpan()` (`:186`): `clamped = std::max<tick_t>(-span.start, delta)` is sent
  as `delta`. `span.start` is the earliest child clip of the summary clip
  (`include/FolderSummary.h` / `src/core/FolderSummary.cpp:69-84`), so the
  earliest clip lands at or after tick zero; a drag that overshoots becomes the
  exact move to zero (one undo step), and a drag already at zero becomes
  delta 0, which the command refuses as a no-op - clips stay put.
- `finishDrag()` selected branch (`:405`): `std::max<tick_t>(-span.start, delta)`
  likewise, closing the sibling route (`track.folder_span_move`). The dragged
  span is in the selection and every other held clip starts no earlier than
  its own span, so this keeps the whole selection at or after zero; the command
  still refuses past zero for any other caller.

`resizeSpan()` and `copySpan()` are unchanged: resize already validates its
edge against the song start in the command (`ControlCommandsFolderSpans.cpp:214-225`),
and copy already clamped. Nothing new on the audio thread; no allocation,
lock or signal added (plain tick arithmetic on the GUI thread). Undo stays one
step per edit (one `track.folder_move` / `track.folder_span_move` invocation).
Old projects load as before: no save-format change, no new limit that rejects
legitimate callers (the commands' refusals are untouched).

Registration: `src/gui/tracks/FolderSummaryLane.cpp` already in
`tests/fork-sources.txt:2608` and `tests/upstream-modifications.txt:1479`;
`tests/src/gui/FolderSummaryLaneTest.cpp` already registered
(`tests/CMakeLists.txt:1581`, `tests/upstream-modifications.txt:1169`). No
registration change needed.

## Regression test

`tests/src/gui/FolderSummaryLaneTest.cpp` :: `aDragLeftPastZeroClampsAtZero`
(`:455`): drives the real lane with `QTest` mouse events (deterministic, no
timing/sleeps).

1. Lone first span (clips at 0 and 96): drag the summary clip two bars left.
   Without the fix `track.folder_move` is refused ("'delta' moves the clips,
   and not before the song's start") and the warning is printed; with the fix
   the clamped delta 0 is refused as a no-op and both clips stay put.
2. Selected second span (768..960): select it, drag five bars left (raw
   -960 ticks, snap-rounded). Without the fix the clip stays at 768 (refused)
   / moves only by the unclamped overshoot; with the fix the clamped delta
   -768 lands it at 0 (`Spans{{0,192},{0,192}}`), then one `control.undo`
   restores the original layout.

RED (product fix reverted, step 4b below): `./FolderSummaryLaneTest
aDragLeftPastZeroClampsAtZero` EXIT=1 - `FAIL! ... Actual (layoutOf(m_a)):
std::vector(std::pair(0, 192), std::pair(192, 384)) Expected
((Spans{{0, 192}, {0, 192}}))` plus the `track.folder_move refused` warning.
GREEN (fix restored): same command EXIT=0, `PASS`.

Note on the first probe round: a three-bar drag from 768 is raw -576 (snap),
which is inside the song and correctly moves to 192; the test uses five bars
(-960) so the clamp, not the snap, decides. Probed and corrected before the
final runs (logs/test-probe-*.log document the arithmetic; no probe remains
in the shipped test).

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-57.r1/logs)

- RED first (test only, no product change): `cmake --build build --target
  FolderSummaryLaneTest -j4 > logs/build-1.log` EXIT=0; `cd build/tests &&
  ./FolderSummaryLaneTest aDragLeftPastZeroClampsAtZero > logs/test-red-1.log`
  EXIT=1 (refusal warning + FAIL as above).
- GREEN: `cmake --build build --target zene FolderSummaryLaneTest -j4 >
  logs/build-2.log` EXIT=0; same run `logs/test-green-2.log` EXIT=0, `PASS`.
- Step 4b proof on the final tree: `git diff -- src/gui/tracks/
  FolderSummaryLane.cpp > logs/fix.patch` EXIT=0; `git apply -R logs/fix.patch`
  EXIT=0; rebuild `logs/build-red.log` EXIT=0; run `logs/test-red-4b.log`
  EXIT=1; `git apply logs/fix.patch` EXIT=0; rebuild `logs/build-green-4b.log`
  EXIT=0; run `logs/test-green-4b.log` EXIT=0.
- Family: `cd build/tests && ctest -R FolderSummaryLaneTest --output-on-failure
  > logs/test-family-1.log` EXIT=0, `1/1 Passed` (whole binary, 6.04 s).
- Gates: `python3 .../qwen/feature_check.py <worktree> > logs/gate-1.log`
  EXIT=0, all 8 rows PASS, `RESULT: PASS`.
- GUI harness (src/gui change): `QT_QPA_PLATFORM=offscreen python3
  logs/gui-drive-folder.py <worktree>/build/zene logs/gui-shots after-fix >
  logs/gui-1.log` EXIT=0. The driver starts the real `build/zene` with
  `--control-socket`, adds FolderA/ChildA with clips at 0 and 768, issues the
  lane's clamped move (`track.folder_move delta=-768`) - `ok=True, moved=1` -
  then `track.folder_spans` reports one span `{start:0, end:192, clips:2}`,
  and the raw over-left move (`delta=-1536`) is still refused
  (`invalid_args`). `window.screenshot` captured `logs/gui-shots/
  folder-summary-clamp-after-fix.png` (1600x1000, sha256
  `be4a8ba20b9af3c04e60eb642cf36584eb08d9310f5305fe00a7d06f51e52768`): the
  FolderA summary bar and the ChildA clip sit at bar 1 / tick zero. The drag
  itself (the changed widget entry point) is driven by the QTest regression
  above; the socket cannot synthesise a lane mouse drag, so the screenshot
  shows the resulting clamped state the lane produces.

## Self-check

- Regression test FAILS without the fix and PASSES with it: RED EXIT=1
  (`logs/test-red-4b.log`, reverted) / GREEN EXIT=0 (`logs/test-green-4b.log`,
  restored); also RED-first `logs/test-red-1.log` EXIT=1 before any product
  change. Commands recorded above with unpiped exit codes.
- Deterministic: no wall-clock, sleeps or races. The test injects fixed mouse
  positions via QTest synchronously; snap/grid come from the real editor
  defaults already used by neighbouring slots in this file.
- Fix at the cause and complete: both lane move routes clamped (`moveSpan`
  and the selected branch in `finishDrag`); copy already clamped, resize
  already guarded in its command. No clip can be placed before tick zero by
  the lane, and the commands' own refusals are unchanged for direct callers.
- No collateral damage: old projects/saved data untouched (no format change);
  the clamp only affects overshooting drags (overshoot-to-zero now succeeds
  instead of being refused); a drag already at zero degrades to the existing
  delta-0 refusal with clips unmoved. Verified by the family ctest (EXIT=0)
  and the driver log (`logs/gui-1.log`: raw `-1536` still `invalid_args`).
- ALREADY-FIXED/FALSE-POSITIVE clause: n/a - verdict is FIXED. Evidence that
  storage was never corruptible (command refusals at
  `ControlCommandsArrangeTools.cpp:269`, `ControlCommandsFolderSpans.cpp:291`;
  `Clip::movePosition` clamp `src/core/Clip.cpp:297`) is why the fix is a
  lane clamp rather than a command change.
- Audio thread / undo / commands: no audio-path code touched; no allocation,
  lock, wait, log or signal added (two `std::max` tick computations on the GUI
  thread). Each drag remains one command / one undo step (proven by the
  `control.undo` assertion in the new slot). No control command added or
  changed, so the snapshot/canary is untouched.
- Qt 5.15 / MSVC / macOS portability: only `std::max<tick_t>` and existing
  headers (`<algorithm>` already included); no Qt-6-only API, no
  `std::filesystem`, no platform macros. TSan not run on this box (per
  brief); the change is pure arithmetic on GUI-thread state, introducing no
  new sharing.

## Other findings

None. (The selected-route clamp assumes the dragged span is the selection's
earliest edge, which holds for a drag begun on a held span; if a future
multi-span selection ever binds the drag to a non-earliest span, the clamp
should move to the selection minimum - the command refusal remains the
backstop either way.)
