FIXED

# Cluster 5212-port — Missing pattern index is confused with pattern zero

## The finding

`BUG-INVENTORY.jsonl` line 1042 (`finding_id 3351`, cluster members `[3351, 5212]`):

> **what:** `patternIndex()` uses `QMap::value(this)` with default 0, but 0 is a valid pattern index and the
> method documents it as the "none" result.
> **when:** A track has no registry entry; callers receive pattern 0 and can play or edit the wrong pattern.
> **fix:** Return an optional/result or explicitly check map membership before using the index.

The cluster's first report (lane `core`, batch-04) closed as `SKIPPED-SCOPE`, not as a false positive, with the
argument that "0 is the documented 'none' result" and that a real fix "changes the return type across roughly ten
call sites". Both halves of that argument were re-checked here: 0 is a *pattern number* (the first pattern exists
and is the track that carries the pattern store), so documenting it as "none" is the ambiguity itself, and the
finding's own `fix:` line allows the second remedy — check membership before using the index. That is the fix below.

## What the code did, and what it does now

- `include/PatternTrack.h:78` — new `std::optional<int> patternNumber()`: the registry answers a number or
  `std::nullopt`, never a stand-in value. `include/PatternTrack.h:101` keeps `int patternIndex()` (still 0 for a
  missing entry) for the int callers that only *measure* a live track through a clip — `src/gui/clips/ClipView.cpp:1042`
  and `src/gui/clips/PatternClipView.cpp:119` — whose arithmetic needs an in-range value; the doc comment says
  anything that *acts* on the number asks `patternNumber()` first.
- `include/PatternTrack.h:111` — `forgetPatternNumberForTest()`, `#ifdef LMMS_TESTING` only (the idiom
  `include/Track.h:287-290` already uses): it drops a live track's entry, which is the state `~PatternTrack`
  leaves behind for the rest of its own destruction (`s_infoMap.remove()` at `src/tracks/PatternTrack.cpp:105`
  runs before `~Track` emits `destroyedTrack()`; `docs/CONTROL-UNDO-CONNECTION-DROP.md` §2 measures that window).
- `src/tracks/PatternTrack.cpp:95-113` (`~PatternTrack`) — a track with no number removes no pattern, renumbers
  no track and tells the session grid nothing. Before: `s_infoMap.value(this)` answered 0, so the destructor ran
  `PatternStore::removePattern(0)` (deleting pattern zero's clip on every pattern-store track and shifting the
  rest) and shifted every other track's number down by one.
- `src/tracks/PatternTrack.cpp:131-134` (`play`, audio thread) — no entry means nothing to play; before, it played
  pattern zero (`Engine::patternStore()->play(..., 0)`).
- `src/tracks/PatternTrack.cpp:204-210` (`saveTrackSpecificSettings`) — only a real pattern-zero track writes the
  pattern store into its element (`<trackcontainer type="patternstore">`); before, an unregistered track took the
  `== 0` branch. The clone branch (`:212`) writes no `sourcepattern` for a track that has no number.
- `src/tracks/PatternTrack.cpp:234-243` (`loadTrackSpecificSettings`) — the clone destination is the track's own
  number; a track with none receives nothing (before: it received pattern zero's clips).
- `src/tracks/PatternTrack.cpp:286-305` (`swapPatternTracks`) — both entries are looked up with `find()` and the
  swap is skipped if either is absent; before, `s_infoMap[t1]` / `s_infoMap[t2]` **inserted** 0 for the absent key,
  fabricating pattern zero for a track that had no number.
- `src/core/Song.cpp:742-745` (`processAutomations`, audio thread, pattern play mode) — a track with no number
  reads no automation for the tick, as the `tracklist.empty()` case directly above already does; before, `clipNum`
  became 0 and the tick read pattern zero's automation. `src/core/Song.cpp:1502` (`addPatternTrack`) — selects no
  pattern rather than pattern zero.
- `src/core/TrackContainer.cpp:606-613` (`collectAutomatedValues`, audio thread) — a pattern clip whose track has
  no number is skipped; before, it read pattern zero's automation (`lengthOfPattern(0)`, `fillAutomatedValues(..., 0)`).
- `src/core/SessionTransitions.cpp:121` and `:133` — session cells are named by a real number only; before,
  `cellsOfPattern(0)` / `restoreCells(cells, 0)`.

Every one of those changes is inside a branch that a registered track never takes: the constructor registers
(`src/tracks/PatternTrack.cpp:71-72`) and only the destructor erases (`:105`), so `patternNumber()` answers the same
number `patternIndex()` did for every track that has an entry. The regression test's normal-path cases pin that.

## The regression test

`tests/src/tracks/PatternTrackPatternIndexTest.cpp` (new, registered in `tests/CMakeLists.txt:1861-1864` and
`tests/all-sources.txt:3833`), 7 slots, no timing, no threads, no signals:

| slot | drives | before the fix |
| --- | --- | --- |
| `aRegisteredTrackReportsItsOwnNumber` | normal path: 0 and 1 | passes (unchanged behaviour) |
| `aTrackWithNoEntryHasNoPatternNumber` | the seam drops an entry | passes (the new query) |
| `theFirstPatternStillCarriesThePatternStore` | normal path: pattern 0 saves | passes |
| `aTrackWithNoEntryDoesNotSaveThePatternStore` | the save gate | **fails**: saved as pattern 0 |
| `destroyingATrackWithNoEntryLeavesPatternZeroAlone` | destructor | **fails**: 3 clips → 2 |
| `destroyingARegisteredTrackStillRenumbers` | normal path: 2 → 1 | passes |
| `swappingWithATrackThatHasNoEntryChangesNothing` | the swap | **fails**: fabricates 0 |

`PatternTrackPatternIndexTest.cpp:70` `initTestCase` calls `Engine::init(true)`, `:74` `Engine::destroy()`.

## Commands, with the exit codes I read

Log folder `L=/home/kruzzzzy/.config/kads/zene/state/runs/5212-port.r4/logs`.

| step | command | EXIT |
| --- | --- | --- |
| build the new target, first try | `cmake --build build --target PatternTrackPatternIndexTest -j4 > $L/build-1-red.log 2>&1` | 2 — "No rule to make target": the target did not exist until the tree's own `cmake_check_build_system` ran |
| re-configure by hand | `cmake -S . -B build > $L/configure-1.log 2>&1` | 97 — refused by `bunny-guard: configuring is the parent's job` |
| build `zene`, which regenerated the build system | `cmake --build build --target zene -j4 > $L/build-2-zene.log 2>&1` | 2 — my first header declared the accessors `const`, and `QMap<PatternTrack*, int>::value(this)` needs a non-const key; both are non-const now (as `patternIndex()` was) |
| build the test | `cmake --build build --target PatternTrackPatternIndexTest -j4 > $L/build-3-red.log 2>&1` | 0 |
| run it | `cd build/tests && ctest -R '^PatternTrackPatternIndexTest$' --output-on-failure > $L/test-1-green.log 2>&1` | 8 — 2 failures, both my test helper: `TrackContainer::saveSettings` names the element `classNodeName()` = `trackcontainer`, not `patternstore`; helper corrected |
| rebuild | `... > $L/build-4-green.log 2>&1` | 0 |
| run | `... > $L/test-2-green.log 2>&1` | 0 — 9 passed |
| **4b: make the patch** | `git diff -- src/tracks/PatternTrack.cpp src/core/Song.cpp src/core/TrackContainer.cpp src/core/SessionTransitions.cpp > $L/fix.patch` | 0 |
| **4b: revert it** | `git apply -R $L/fix.patch` | 0 |
| rebuild reverted | `... > $L/build-5-reverted.log 2>&1` | 0 |
| run reverted | `... > $L/test-3-red.log 2>&1` | 8 — 4 failures |
| restore | `git apply $L/fix.patch` | 0 |
| (test tightened: two slots made relative to the registry they find, so a failure cannot cascade) rebuild | `... > $L/build-6-green.log 2>&1` | 0 |
| run | `... > $L/test-4-green.log 2>&1` | 0 |
| **4b final: patch** | `git diff -- <the same four files> > $L/fix.patch` | 0 |
| **4b final: revert** | `git apply -R $L/fix.patch` | 0 |
| **4b final: rebuild** | `... > $L/build-7-reverted.log 2>&1` | 0 |
| **4b final: RED** | `... > $L/test-5-red.log 2>&1` | **8** — `aTrackWithNoEntryDoesNotSaveThePatternStore` (`!savesThePatternStore(second)` FALSE), `destroyingATrackWithNoEntryLeavesPatternZeroAlone` (Actual 2, Expected 3), `swappingWithATrackThatHasNoEntryChangesNothing` (`!second->patternNumber().has_value()` FALSE) |
| **4b final: restore** | `git apply $L/fix.patch` | 0 |
| **4b final: rebuild** | `... > $L/build-8-restored.log 2>&1` | 0 |
| **4b final: GREEN** | `... > $L/test-6-green.log 2>&1` | **0** — 9 passed |
| rebuild the app | `cmake --build build --target zene -j4 > $L/build-9-zene.log 2>&1` | 0 |
| build the sibling tests | `cmake --build build --target AutomationTrackTest SessionTransitionsTest AutomationRenderAllocationTest SamplePatternPassWindowTest -j4 > $L/build-10-family.log 2>&1` | 0 |
| run the family | `cd build/tests && ctest -R '^(PatternTrackPatternIndexTest\|AutomationTrackTest\|SessionTransitionsTest\|SamplePatternPassWindowTest\|AutomationRenderAllocationTest)$' --output-on-failure > $L/test-8-family.log 2>&1` | 0 — 5/5 passed (`AutomationRenderAllocationTest` 45.6 s) |
| an earlier, wider family attempt | `ctest -R 'Pattern\|SessionTransition\|Automation' ... > $L/test-7-family.log 2>&1` | 8 — every one "Not Run": those binaries are not built in this lane tree. Not a test failure, and not evidence about the change |
| gates, before staging | `python3 .../feature_check.py <worktree> > $L/gates-1.log 2>&1` | 1 — `fork-sources` and `all-sources-reproduce`: the new test file was untracked, so `git ls-files` (the manifests' own recipe) could not derive it |
| gates, after `git add` | `python3 .../feature_check.py <worktree> > $L/gates-2.log 2>&1` | **0** — all eight PASS |

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted (`git apply -R
   fix.patch`, rebuild EXIT 0): `test-5-red.log`, ctest EXIT 8, the three failures quoted in the table above.
   Restored (`git apply fix.patch`, rebuild EXIT 0): `test-6-green.log`, ctest EXIT 0, 9 passed. `fix.patch` holds
   the four product `.cpp` files; `include/PatternTrack.h` carries only the new query, the doc comments and the
   `LMMS_TESTING` seam, so the reverted tree still builds the test — the run measures the behaviour, not a compile
   error.
2. **Deterministic.** No timing, no sleeps, no threads, no signals. The seam is
   `PatternTrack::forgetPatternNumberForTest()` (`include/PatternTrack.h:111`, compiled only under `LMMS_TESTING`,
   which every `LMMS_TESTS` target defines at `tests/CMakeLists.txt:2948`). It drops one live track's entry — the
   state `docs/CONTROL-UNDO-CONNECTION-DROP.md` §2 measures between `~PatternTrack`'s `s_infoMap.remove()` and
   `~Track`'s `destroyedTrack()`. Each slot owns the tracks it creates, and the two slots that do not depend on
   pattern zero's absolute number compare against the number they find, so a failure in one slot cannot move the
   expectation of another.
3. **At the cause, every caller and sibling checked.** Callers of `patternIndex()`: `src/core/Song.cpp:742`,
   `:1502`; `src/core/TrackContainer.cpp:606`; `src/core/SessionTransitions.cpp:121`, `:133`;
   `src/gui/tracks/PatternTrackView.cpp:82`; `tests/src/tracks/AutomationTrackTest.cpp:376-384, 420`. The four
   acting ones are converted; `PatternTrackView::clickedTrackLabel` (`:82`) keeps the int accessor because it is
   only reachable from a live, registered track's own view (the view is closed from `destroyedTrack()`), and the
   test file's existing uses measure automation and a pattern length, which stay on the int accessor unchanged.
   Siblings inside `PatternTrack.cpp` that read the registry (`play` ×2, the destructor, the save gate's two
   reads, the clone destination) are all on `patternNumber()`; `swapPatternTracks`' `operator[]` — the one write
   that could fabricate a 0 — is replaced by `find()` plus a skip. `findPatternTrack()`, the constructor's insert
   and the destructor's erase are unchanged. Two friends of the registry, `src/gui/tracks/PatternTrackView.cpp:64`
   and `:73`, are **not** touched: they are cluster **5210**'s subject (`BUG-INVENTORY.jsonl` line 1185, "A nonzero
   pattern track's view teardown targets pattern 0"), they need the dying track's own number — not a membership
   check — to remove the right views, and that is a GUI change with its own lane. See "Other findings".
4. **No collateral damage.** `patternNumber()` answers exactly what `patternIndex()` answered for a registered
   track (constructor `:71-72` is the only insert, destructor `:108` the only erase), so every normal path is
   byte-identical: `destroyingARegisteredTrackStillRenumbers` pins the 2 → 1 renumbering and pattern zero's save
   gate, `theFirstPatternStillCarriesThePatternStore` pins the save, and `aRegisteredTrackReportsItsOwnNumber`
   pins the numbers. No saved-file format, no load path, no limit and no check on a value that a caller could
   legitimately exceed changed: the guards only refuse a *missing* entry. `PatternStore::lengthOfPattern`,
   `removePattern` and the pattern-store XML are untouched, so old projects load as before.
5. **Realtime, undo, commands.** `PatternTrack::play`, `Song::processAutomations` and
   `TrackContainer::collectAutomatedValues` run per period: each change is one `QMap::constFind` (the same lookup
   the old `value(this)` did) and a `std::optional<int>` on the stack — no allocation, no free, no lock, no wait,
   no logging, no Qt call that allocates, no signal. `AutomationRenderAllocationTest` (the allocation probe over
   this read path) passes, 45.6 s, in `test-8-family.log`. No undo/journal code is touched and no control command
   is added, so `ControlCommandsSnapshot` does not move and undo stays one honest step.
6. **Registration and gates.** `tests/fork-sources.txt` unchanged (no new product file);
   `tests/all-sources.txt:3833` names the new test; `tests/upstream-modifications.txt` gained one reason line for
   each inherited file changed (`include/PatternTrack.h`, `src/tracks/PatternTrack.cpp`, `src/core/Song.cpp`,
   `src/core/TrackContainer.cpp`), and `src/core/SessionTransitions.cpp` is fork-new so it needs none. All eight
   gates PASS, `gates-2.log`, exit 0, including complexity and file length with no new item.
**ASK item 5 - ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable.** The verdict is FIXED: the finding is real -
   0 is pattern zero, so `QMap::value(this)` could not also mean "no pattern", and the destructor's
   `removePattern(0)`, the save gate's `== 0` and `swapPatternTracks`' `operator[]` all acted on pattern zero in
   that window. No "already fixed" claim is made: the code quoted above is the state on this branch before this
   commit (`git show 8e48d6bd35:src/tracks/PatternTrack.cpp`).
7. **Portability.** No new API: `<optional>` (C++17) and `QMap::constFind`/`find`/`end`, all Qt 5.15-safe. No
   Windows-specific code, no `std::filesystem`.

## Other findings (not fixed here)

- `src/gui/tracks/PatternTrackView.cpp:64` and `:73` read the registry with `s_infoMap.value(m_patternTrack)`
  during teardown, when the entry is already gone, so a deleted non-zero pattern track removes **pattern zero's**
  clip views. That is cluster **5210** (`BUG-INVENTORY.jsonl` line 1185) and needs the view's own remembered
  number, not a membership check.
- `Track::getClip(std::size_t)` (`src/core/Track.cpp:1189`, "TODO reject Clip numbers less than zero") turns a
  negative index into a huge `size_t` and then *creates* a clip; `PatternStore::removePattern(int)` passes its
  argument straight in.
- `PatternClip::patternIndex()` (`src/core/PatternClip.cpp:106`) dereferences
  `dynamic_cast<PatternTrack*>(getTrack())` without a null check.
