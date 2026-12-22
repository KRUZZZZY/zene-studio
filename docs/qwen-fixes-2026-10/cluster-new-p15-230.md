FIXED

Cluster new-p15-230: Clearing tracks may leave pinned views registered in the pin strip.

## Decision: REAL (stale pin-strip state, not a reproduced crash)

Evidence, all read this session:

- `TrackContainerView::clearAllTracks()` (src/gui/editors/TrackContainerView.cpp:543,
  before the fix lines 543-552) deleted every `TrackView` and its `Track` and returned
  without touching the pin strip. Its sibling `removeAllTrackViews()` (:162-169) deletes
  the same views and then calls `m_pinStrip->sync( m_trackViews, m_scrollLayout )` with
  the comment "drops the pinned rows' placeholders".
- The pin strip's state that outlived the deleted views: `TrackPinStrip::m_placeholders`
  maps each pinned `TrackView*` to its zero-height placeholder widget
  (include/TrackPinStrip.h:78, src/gui/TrackPinStrip.cpp:86-95), the placeholder sits in
  the scrolling layout at the pinned row's index, and the strip `QWidget` stays shown
  until `sync()` -> `updateShown()` runs (src/gui/TrackPinStrip.cpp:116-146).
- Production caller: `Song::clearProject()` calls
  `getGUI()->songEditor()->m_editor->clearAllTracks()` (src/core/Song.cpp:2016-2019,
  and the pattern editor at :2012-2014) on project replace/load. That path reaches
  `clearAllTracks()` directly, not via `TrackContainer::aboutToClearTracks()`
  (which would have run the syncing `removeAllTrackViews()`).
- Severity, honestly: the next `sync()` would have cleaned the placeholders, and
  `dropStalePlaceholders()` compares membership before dereferencing a dead key
  (src/gui/TrackPinStrip.cpp:104-114, "Membership first: a key whose row is gone is a
  dead pointer, compared and never read"), so no crash through that path was reproduced.
  What is real and proven by the RED test below: between the clear and the next sync the
  scrolling list still holds the pinned row's placeholder widget, the empty strip is
  still shown, and the placeholder map keeps the dead view pointer as a key
  (a pointer-reuse hazard for any code querying the strip in that window).

## Fix

`src/gui/editors/TrackContainerView.cpp:556` (in `clearAllTracks()`, after the delete
loop): `m_pinStrip->sync( m_trackViews, m_scrollLayout );` — exactly the call
`removeAllTrackViews()` makes at :168. With the now-empty view list, `sync()` refills
both layouts empty, `dropStalePlaceholders()` deletes the placeholders keyed by the
deleted views, and `updateShown()` hides the empty strip.

Siblings checked, unchanged because they already sync before a view dies:
`deleteTrackView()` (:475-486) -> `removeTrackView()` (:248-264) -> `realignTracks()`
-> `m_pinStrip->sync(...)` (:451), all before `delete _tv`;
`TrackView::close()` (src/gui/tracks/TrackView.cpp:367-372) goes through the same
`removeTrackView()`. `~TrackContainerView()` (:174-180) deletes views without syncing,
but it is terminal: the strip, scroll layouts and placeholders are children of the
container being destroyed and no observer can query the strip afterwards, so it was
left as is (smallest correct change).

No realtime/undo/command impact: the added line is GUI-thread widget layout work on an
existing path; no audio-thread code, no undo step and no control command is touched,
so the ControlCommandsSnapshot canary is unchanged.

## Regression test

`tests/src/gui/TrackFolderMenuTest.cpp` — new last slot
`clearingAllTracksDropsThePinnedStripState` (:532). It creates a folder and a sample
track, pins the folder through the real `track.set_pinned` command, captures the
zero-height placeholder widget at the folder's index in the scrolling layout, then
calls `editor->clearAllTracks()` (the `Song::clearProject` entry point) and asserts
synchronously — before any `processEvents()` could trigger a realign/sync:
`trackViews()` empty, the captured `QPointer<QWidget>` placeholder null,
scroll layout count 0, strip hidden, `pinnedViews()` empty. A second
pin/clear cycle on the emptied container covers reuse of the strip afterwards
(a new view may reuse a deleted view's address). The slot runs last because
`clearAllTracks()` deletes the tracks earlier slots accumulated; `~Track` removes each
deleted track from its container (src/core/Track.cpp:480), so nothing dangles.

## Commands run (logs in ~/.config/kads/zene/state/runs/new-p15-230.r1/logs)

- RED build: `cmake --build build --target TrackFolderMenuTest -j4 > …/build-1.log 2>&1` EXIT=0
- RED test: `cd build/tests && ctest -R TrackFolderMenuTest --output-on-failure > …/test-1-red.log 2>&1` EXIT=8
  — `FAIL! : TrackFolderMenuTest::clearingAllTracksDropsThePinnedStripState() 'placeholder.isNull()' returned FALSE. (clearAllTracks left the pinned row's placeholder in the scrolling list)`; Totals: 12 passed, 1 failed.
- GREEN build: `cmake --build build --target TrackFolderMenuTest zene -j4 > …/build-2-green.log 2>&1` EXIT=0
- GREEN test: `cd build/tests && ctest -R TrackFolderMenuTest --output-on-failure > …/test-2-green.log 2>&1` EXIT=0
- GUI screenshot run: `cd build/tests && ZENE_GUI1129_SHOT_DIR=…/logs/shots ./TrackFolderMenuTest clearingAllTracksDropsThePinnedStripState > …/test-3-shot.log 2>&1` EXIT=0
- Negative control (procedure 4b): `git diff -- src/gui/editors/TrackContainerView.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch` EXIT=0;
  rebuild `…/build-3-reverse.log` EXIT=0;
  `ctest -R TrackFolderMenuTest … > …/test-3-reverse-red.log 2>&1` EXIT=8 (same placeholder FAIL line);
  `git apply …/logs/fix.patch` EXIT=0; rebuild `…/build-4-reapplied.log` EXIT=0;
  `ctest -R TrackFolderMenuTest … > …/test-4-reapplied-green.log 2>&1` EXIT=0.
- Neighbours: `cmake --build build --target TrackFolderTest MixerPinnedStripsTest -j4 > …/build-5-family.log 2>&1` EXIT=0;
  `cd build/tests && ctest -R "^(TrackFolderTest|MixerPinnedStripsTest)$" --output-on-failure > …/test-5-family.log 2>&1` EXIT=0.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > …/gates-1.log 2>&1` EXIT=0 — all PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

## GUI screenshot evidence

Driven by the GUI test above (its `saveShot()` grabs the real main window when
`ZENE_GUI1129_SHOT_DIR` is set; driver command is the screenshot-run command above).
Before (`clear-pinned-before.png`, sha256 88d07a517b5a47012e61f6fd3883959e95c3047b8299f626f0a10a6ffd845d26):
the pinned folder's header row sits in the strip above the scrolling "Sample track"
row. After (`clear-pinned-after.png`, sha256 5c61f45077b081d6947d1483efc6136d02f943c949d5feb27122431027e4d256):
the arranger track area is empty. Caveat: the placeholder itself is zero-height by
design, so its deletion is proven by the test's `QPointer` assertion, not by pixels;
the screenshot shows the driven interaction (pin, then clear) and the resulting state.

## Registration

Both changed files were already listed in `tests/upstream-modifications.txt`; a reason
line for this cluster was appended for each in the same commit, file still ends with a
newline (verified). No new product file, so `tests/fork-sources.txt` is unchanged.

## Self-check

- Verdict backed by code read this session: REAL, cited above (clearAllTracks at
  TrackContainerView.cpp:543 vs the syncing removeAllTrackViews at :168; caller
  Song.cpp:2018).
- Regression test fails without the fix and passes with it: RED EXIT=8 and the
  reverse-patch rerun EXIT=8 on the same assertion; GREEN and reapply EXIT=0.
- No sleeps/races in the test: assertions are synchronous immediately after
  `clearAllTracks()` returns, using a `QPointer` to the placeholder widget.
- Collateral: only behaviour changed is that the pin strip is synced after a clear;
  project load/save data paths untouched (`TrackContainer::clearAllTracks` unchanged).
- Realtime/undo/commands: none touched (see Fix above).
- ALREADY-FIXED / FALSE-POSITIVE ask: not applicable — the verdict is FIXED/REAL,
  with the file:line evidence in the Decision section above.
- No test, gate or ratchet weakened; no skip added anywhere.
- Gates: feature_check EXIT=0, all PASS (`gates-1.log`).
- GUI change screenshot: captured and inspected this session (see above), hashes recorded.

## Other findings

None. (`~TrackContainerView()` discussed above under Fix; not a defect because the
whole container, strip included, is destroyed right after.)
