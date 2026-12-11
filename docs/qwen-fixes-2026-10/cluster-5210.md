FIXED

# Cluster 5210 — a nonzero pattern track's view teardown targets pattern 0

Finding (Luna patrol, BUG 4): `PatternTrackView` teardown read
`PatternTrack::s_infoMap.value(m_patternTrack)` after the track's own destructor
had erased its registry entry, so `value()` returned 0 — a real pattern index —
and `removeViewsForPattern(0)` ran instead of the deleted track's own pattern.

## Verdict: REAL

| Evidence | Where |
|---|---|
| `~PatternTrack` erases the entry: `s_infoMap.remove(this)` after renumbering | `src/tracks/PatternTrack.cpp:103` |
| `~Track` emits `destroyedTrack()`; `TrackView` closes itself from that signal (`connect(m_track, SIGNAL(destroyedTrack()), this, SLOT(close()))`), so `PatternTrackView::close()` runs inside `~PatternTrack`'s call stack, after the erase | `src/core/Track.cpp:437`, `src/gui/tracks/TrackView.cpp:161` |
| the deferred-delete path reaches the same erase first: `deleteTrackView` deletes the view, then the track; `removeAllTrackViews`/wholesale restore deletes views after tracks; `WA_DeleteOnClose` defers the view destructor past the track erase | `src/gui/editors/TrackContainerView.cpp:475-486`, `src/gui/tracks/TrackView.cpp:158` |
| both teardown sites read the map: `removeViewsForPattern(s_infoMap.value(m_patternTrack))` in `~PatternTrackView` and `close()` | base `src/gui/tracks/PatternTrackView.cpp:64,73` (shown in `fix.patch`) |
| `patternIndex()` documents the hazard: only the constructor may insert, only the destructor may erase; a read of an erased entry returns 0 | `include/PatternTrack.h:65-80` |
| the positional strip: `removeClipView(int)` unlists `m_clipViews[clipNum]`, so a swap-renumbered pattern strips the wrong slot even with the right number | `include/TrackContentWidget.h:72-78` (base), `src/gui/editors/PatternEditor.cpp:153-159` (base) |

The earlier `value()` fix (control-undo) stopped `operator[]` manufacturing a
ghost entry, but left the wrong-number strip: deleting pattern track 1 or 2
stripped pattern 0's listed views, and after a `swapPatternTracks` renumber a
close stripped the pre-swap slot.

## Fix

- `include/PatternTrackView.h:66` / `src/gui/tracks/PatternTrackView.cpp:56`:
  the view caches its pattern number at construction (`m_patternIndex`,
  -1 = never captured).
- `src/gui/tracks/PatternTrackView.cpp:69-95,107,119`: `patternForTeardown`
  refreshes from the live registry by pointer comparison only
  (`findPatternTrack` compares pointers, never dereferences a dead track);
  when no live number matches (track destroyed, entry erased) it falls back to
  the cached number. -1 strips nothing instead of slot 0. Both `~PatternTrackView`
  and `close()` use it, guarded against a null GUI/pattern editor.
- `src/gui/editors/PatternEditor.cpp:157` +
  `include/TrackContentWidget.h:83` + `src/gui/tracks/TrackContentWidget.cpp:197`:
  `removeViewsForPattern` now removes by clip bar (`removeClipViewForPattern`),
  not list position, so a swap (which renumbers clips without reordering views)
  strips its own view.
- `include/TrackContentWidget.h:86`: `clipViews()` exposes the listed views so
  the test observes the same list the strip mutates (`removeClipView` unlists
  without deleting the widget, so child-widget counting would mask the bug).

No control commands added; no audio-thread code touched (GUI thread only);
undo/journal untouched; saved data unchanged (no serialization change).

## Regression test

`tests/src/gui/PatternTrackViewTeardownTest.cpp` (registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt`; offscreen):

- `deletingMiddlePatternRemovesOnlyItsViews`: three patterns, delete the
  middle track; pattern 0's listed view survives, the deleted slot is gone,
  the third renumbers to 1.
- `viewsFollowPatternSwapAndClose`: swap patterns 0 and 2, close the
  renumbered view; pattern 0's listed view is stripped, the others remain.

RED (product fix reverted, accessor kept so the test compiles; commands in
`proof.json`): both cases FAIL with
`Actual (patternZeroClipViews()): 0 Expected (1)` —
`test-red-proof-2.log` EXIT=2. GREEN (fix applied): 4 passed —
`test-green-final-1.log` / `test-green-7.log` EXIT=0. Family:
`ctest -R PatternTrackViewTeardownTest|TrackViewDeferredLifetimeTest` from
`build/tests` EXIT=0 (`ctest-family-1.log`, 2/2 passed).

Procedure 4b (exact commands, from the worktree):
`git diff -- <product files> > .../logs/fix.patch` EXIT=0;
`git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0; run EXIT=2 (FAIL);
`git apply --exclude=include/TrackContentWidget.h .../logs/fix.patch` EXIT=0;
rebuild EXIT=0; run EXIT=0 (PASS). The accessor-only header is kept during the
revert so the test compiles — reverting it too is a compile error, not a test
failure, which proves nothing. See `build-red-proof-2.log` / `test-red-proof-2.log`
and `build-green-final-1.log` / `test-green-final-1.log`.

## GUI evidence

Driven end to end over `--control-socket` with the real binary
(`build/zene`, `drive-5210.py`, log `drive-5210d.log` EXIT=0):
`track.add pattern` x2 (Pattern 1, Pattern 2 beside the default Pattern 0),
`window.toggle pattern` (Pattern Editor panel visible),
`window.screenshot` before, `track.remove` Pattern 1 (`trk-9`),
`window.screenshot` after. Before: arranger rows Pattern 0 / Pattern 1 /
Pattern 2, Pattern Editor combo "Pattern 2".
`pattern-after-delete4-before.png` sha256
fd13368dd939e5bdbd904286f62b69e3f6c769322f1beb5d05581d157401d9d1.
After: Pattern 1 row gone, Pattern 0 and Pattern 2 remain, Pattern Editor
still on "Pattern 2" with its step row intact.
`pattern-after-delete4.png` sha256
2b4159c8e3b048e5ed249566f9d9aa8804a3c22e484889c198a2bdb608e0e283.
Both images opened and checked this session: the difference is exactly the
deleted Pattern 1 row.

## Gates

`python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS
(`feature-check-1.log`): fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures,
complexity (no new item), file-length (no new item).

## Self-check

- FAILS without / PASSES with (exit codes): reverted product change (accessor kept) run EXIT=2, both cases FAIL patternZeroClipViews Actual 0 Expected 1 (test-red-proof-2.log); applied run EXIT=0, 4 passed (test-green-final-1.log). Family ctest -R PatternTrackViewTeardownTest|TrackViewDeferredLifetimeTest EXIT=0 (ctest-family-1.log).
- Deterministic, no timing/sleeps/races: the test drives the GUI model synchronously (Track::create / addPatternTrack / swapPatternTracks / delete / close) and pumps the event loop with sendPostedEvents/processEvents only (runEvents helper); no wall-clock waits, timers or threads. The seam is the listed clip views (clipViews()) asserted after each synchronous operation.
- REAL with evidence: table above (erase at PatternTrack.cpp:103 before the
  destroyedTrack-driven close at Track.cpp:437 / TrackView.cpp:161).
- RED/GREEN proven: revert EXIT=2 (test-red-proof-2.log), apply EXIT=0
  (test-green-final-1.log); family ctest EXIT=0.
- Siblings checked: `close()` and `~PatternTrackView` both fixed;
  `swapPatternTracks` renumber path covered; `removeViewsForPattern` callers
  (only the two teardown sites) consistent; positional `removeClipView(int)`
  left untouched for its other callers.
- No collateral: no serialization, command, undo or audio-thread change;
  old projects load identically (no format change).
- Registration: new test in fork-sources.txt; five inherited files reasoned in
  upstream-modifications.txt; both end with newline; feature_check PASS.
- GUI harness: control-socket drive + before/after screenshots above, opened
  and verified; sha256 recorded.

## Other findings

None.
