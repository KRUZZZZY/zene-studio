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

Round 1 cached the pattern number at construction and stripped by bar. The
reviewer showed that is still wrong twice over: (a) after a swap or an earlier
deletion the cached number is stale, and (b) PatternStore::removePattern
(src/core/PatternStore.cpp:114-126) deletes the removed clip --- each
ClipView closes itself from destroyedClip (src/gui/clips/ClipView.cpp:194)
--- and shifts survivors down (removeBar, src/core/Track.cpp:1320-1331)
BEFORE the view teardown runs, so a by-bar strip hits the shifted survivor.

Round-2 fix: strip only while the track still lives.

- src/gui/tracks/PatternTrackView.cpp:69-95: patternForTeardown resolves
  the LIVE registry number by pointer comparison (findPatternTrack compares
  pointers only, never dereferences a freed track) and returns -1 when no live
  number matches (track destroyed, entry erased). No cached index at all.
- src/gui/tracks/PatternTrackView.cpp:99-125: both ~PatternTrackView and
  close() strip only when the pattern is >= 0. A destroyed track strips
  nothing: its clips already unlisted their own views during removePattern,
  exactly once, and survivors keep theirs.
- src/gui/editors/PatternEditor.cpp:157 +
  include/TrackContentWidget.h:83 + src/gui/tracks/TrackContentWidget.cpp:197:
  removeViewsForPattern matches by clip bar, so the live-close path after a
  swap (views keep list order, clips renumber) strips its own view.
- include/TrackContentWidget.h:86: clipViews() exposes the listed views so
  the test observes the list the strip mutates.

No control commands added; no audio-thread code touched (GUI thread only);
undo/journal untouched; saved data unchanged (no serialization change).

## Regression test

tests/src/gui/PatternTrackViewTeardownTest.cpp (registered in
tests/CMakeLists.txt, tests/fork-sources.txt; offscreen), four cases
(independent fixtures; indices captured relatively because QtTest object state
persists across slots in one process):

- deletingMiddlePatternRemovesOnlyItsViews: three patterns, delete the
  middle; BOTH survivors stay listed on the instrument row ({0, 1}).
- liveCloseAfterSwapStripsOnlyCurrentPattern: swap two patterns, close the
  renumbered view live; only its current pattern is stripped.
- deletingAfterSwapRemovesOnlyItsViews: swap pattern 0's track to a higher
  number, then DELETE it; every survivor stays listed.
- patternZeroSurvivesMiddleDeletionInEditor: select pattern 0 via its track
  label (clickedTrackLabel), capture the main window, delete the middle
  pattern, re-select pattern 0, capture again (PNGs via env vars).

RED (round-2 product logic reverted, accessor kept so the test compiles):
test-red-final-1.log EXIT=2 --- middle deletion Actual {0} Expected {0,1};
delete-after-swap Actual 2 Expected 3. GREEN: test-green-final-5.log
EXIT=0, 6 passed. Family: ctest -R PatternTrackViewTeardownTest|
TrackViewDeferredLifetimeTest from build/tests EXIT=0 (ctest-family-3.log).

Procedure 4b commands (worktree root): git diff product files to fix.patch
EXIT=0; git apply -R fix.patch EXIT=0 (accessor header restored so the test
compiles); rebuild EXIT=0; run EXIT=2. git apply with the header excluded
EXIT=0; rebuild EXIT=0; run EXIT=0.

## GUI evidence

Two independent captures, both opened and checked this session:

1. Control socket (drive-5210.py, drive-5210-r2.log EXIT=0):
   track.add pattern x2, window.toggle pattern, window.screenshot,
   track.remove Pattern 1, session.pattern_list reads back
   {0: Pattern 0, 1: Pattern 2}, window.screenshot.
   Before pattern-after-delete-r2-before.png sha256
   fd13368dd939e5bdbd904286f62b69e3f6c769322f1beb5d05581d157401d9d1
   (rows Pattern 0/1/2). After pattern-after-delete-r2.png sha256
   2b4159c8e3b048e5ed249566f9d9aa8804a3c22e484889c198a2bdb608e0e283
   (Pattern 1 gone; Pattern 0 and Pattern 2 remain).
2. Unit-test grab (patternZeroSurvivesMiddleDeletionInEditor, env-var PNGs):
   selects pattern 0 through its track-label slot before and after deleting
   the middle pattern. Before editor-pattern0-before.png sha256
   da70032b266711c4097035038359dc7b3825fb113e81ef96a8ce7e26ef047816
   (combo "Pattern 0", rows 0/1/2). After editor-pattern0-after.png
   sha256 c66d36a654a75b604220e24af1c8b5622e90ad212febc7b85ee4affc8e5a2944
   (combo still "Pattern 0" with its step row; Pattern 1 row gone).
   Pattern 0's editor state is visible in both, which is exactly the
   preservation the finding is about.

## Gates

`python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS
(`feature-check-1.log`): fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures,
complexity (no new item), file-length (no new item).

## Self-check

- FAILS without / PASSES with (exit codes): reverted product change (accessor kept) run EXIT=2 (test-red-final-1.log); applied run EXIT=0, 6 passed (test-green-final-5.log). Family ctest EXIT=0 (ctest-family-3.log).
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
