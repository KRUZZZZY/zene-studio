FIXED

# Cluster 4548 — preserved unknown tracks can move to the end of the arrangement

Finding (Luna patrol, BUG 5): captures in `src/core/UnclaimedElements.cpp` stored only the
element name and XML, and re-emission appended each element to its parent. A project holding
known track A, an unsupported track B, then known track C therefore re-saved as A, C, B, and
the next load by a build that can construct B showed B at the end of the arrangement.

## Verdict: REAL (before the fix, in this worktree)

| Evidence | Where |
|---|---|
| `captureUnclaimed()` stored only `key` and `xml`, with no sibling position | `src/core/UnclaimedElements.cpp:37-42` at base (the `git diff` in `fix.patch` shows the removed shape) |
| `reemitUnclaimed()` appended every captured element to the parent | `src/core/UnclaimedElements.cpp:61` at base: `parent.appendChild( document.importNode( root, true ) )` |
| `TrackContainer::saveSettings()` wrote every claimed track first and only then re-emitted the refused children — the append that moved B after C | `src/core/TrackContainer.cpp:123-137` at base |
| The load report compounded it: a refused child's path index was computed as `tracks().size() + j`, i.e. after every claimed track regardless of its original position | `src/core/Song.cpp:3118-3124` at base |
| RED run, mechanism slot: actual order `"known,known,unknown,tail"`, expected `"known,unknown,known,tail"` | `test-red-1.log`; `tests/src/core/UnclaimedElementsTest.cpp:251` |
| RED run, integration slot: the interleaved unknown track was reported as `/song/trackcontainer/track[2]` instead of `track[1]` | `test-red-1.log`; `tests/src/core/UnclaimedTrackTypeTest.cpp:294` |

## Fix (product code, 5 files)

- `include/UnclaimedElements.h:65-79` — `UnclaimedElement` gains `siblingIndex` (default -1):
  the element's index among its parent's element children at capture time. The declaration of
  `reemitUnclaimed()` (`:111-113`) gains `preserveSiblingPosition = true`.
- `src/core/UnclaimedElements.cpp:41-54` — `siblingIndexOf()` counts preceding element
  siblings that survive a save: a `metadata="1"` sibling is excluded because
  `DataFile::cleanMetaNodes()` removes it on write, so it never occupies a position in the
  saved document (the same `metadata` predicate the load walks themselves use,
  `src/core/TrackContainer.cpp:216`, `src/core/Track.cpp:996`). A detached element records -1.
  `captureUnclaimed()` stores it (`:81`).
- `src/core/UnclaimedElements.cpp:86-118` — `reemitUnclaimed()` inserts a positioned entry
  before the child currently at its recorded index (`childElementAt()`, `:59-68`), clamped to
  an append when the parent holds fewer children than the source document did. Capture order
  is document order, so positions ascend and earlier insertions count towards later ones.
  An entry with no recorded position (-1, e.g. one built by hand — the existing malformed-entry
  test constructs two-field aggregates) still appends, exactly as before.
- `src/core/TrackContainer.cpp:131-137` — the container passes `true`: track order in
  `<trackcontainer>` IS the arrangement order, so a refused row goes back between the claimed
  tracks it was read between.
- `src/core/Song.cpp:2654-2664` and `src/core/Track.cpp:806-814` — the other two callers pass
  `false` explicitly and keep their documented appended tail. Section order inside `<song>`
  carries no meaning (sections are claimed by name, and this writer emits a fixed sequence —
  see the comment at `Song.cpp:2654-2661`, and the provenance tail it must stay after), and
  child order inside a `<track>` carries none either (children claimed by name, clips by their
  position attributes). honouring absolute positions there would move preserved `<song>`
  sections from the tail into the middle of the writer's fixed sequence for no semantic gain.
- `src/core/Song.cpp:3126-3144` — `Song::unclaimedElements()` now reports a refused
  `<trackcontainer>` child at its recorded sibling index (clamped to its append position,
  falling back to the old `tracks().size() + j` for an entry that recorded none), so the report
  names the position the element actually occupies in the saved document.

### Round 2 (reviewer regression: known-track child indices)

Review sent the round-1 submission back for one sibling the first pass missed: a preserved
child of a *known* track that follows an unknown track was reported under the unknown track's
index. In the interleaved fixture (known A at 0, preserved B at 1, known C), C is
`tracks()[1]`, but C's saved position is 2, so C's preserved `<futureChild>` must report as
`/song/trackcontainer/track[2]/futureChild` — round 1 reported `track[1]/futureChild`, which
points at B. The QA hunk already on this branch (`5dd6d8d22a`, "qa-fix(4548): report preserved
children at saved track indices") fixes exactly this, and this round verifies and keeps it:

- `src/core/Song.cpp:3100-3124` — for each claimed track, `savedIndex` starts at its
  `tracks()` index and is incremented once per preserved container child whose recorded
  `siblingIndex` is at or before the running saved index (capture order is document order, so
  positions ascend and one pass reaches the fixed point). The track's preserved children are
  then reported under `savedIndex`. I verified the accounting by brute force over every
  claimed/preserved interleaving up to 6 claimed + 4 preserved slots: reported index == saved
  slot in all cases.
- The fixture in `anUnknownTrackBetweenKnownTracksKeepsItsArrangementPosition` now carries
  `<futureChild/>` inside the second known track (`tests/src/core/UnclaimedTrackTypeTest.cpp:306`)
  and asserts `/song/trackcontainer/track[2]/futureChild` is reported (`:317`), alongside B at
  `track[1]` (`:314`) and the saved child order `known,future,second`.
- Round 2 also restores the explanatory comment QA's hunk had dropped and documents the
  `qMin` clamp on the refused-child index (`src/core/Song.cpp:3138-3139`). No other behaviour
  changed in round 2.

### Callers, siblings and the wider type (checked, consistent)

Three callers of `reemitUnclaimed()` exist, all handled above: `Song` (`false`),
`Track` (`false`), `TrackContainer` (`true`, also the default). Three callers of
`captureUnclaimed()` exist (`Song.cpp:2279`, `Track.cpp:198,205`, `TrackContainer.cpp:93`);
all record positions now, and only the track-container caller consumes them — the recording
itself is harmless for the other two. The `UnclaimedElement` aggregate gains a defaulted third
field, so the two existing constructions with two fields
(`tests/src/core/UnclaimedElementsTest.cpp`, the malformed-entry slot) compile unchanged and
append as before. No serialisation of `UnclaimedElement` exists anywhere (it is in-memory
load state), so no file format changed: old projects load and save byte-identically when every
track is claimed (an empty list appends nothing, and a refused row captured after all claimed
tracks inserts at the end, which is the append it always did). No control command was added,
removed or altered; nothing runs on the audio thread (capture and re-emission are load/save
walks on the control thread).

## Regression tests

Deterministic fixtures written by the tests themselves: no clock, no sleeps, no threads.

| Path | Slot | Assertion |
|---|---|---|
| normal, mechanism | `UnclaimedElementsTest::aCapturedElementIsReemittedAtItsCapturedSiblingPosition` (`tests/src/core/UnclaimedElementsTest.cpp:251`) | two captured unknowns re-emit between the target's existing `known` children, in their captured positions: `known,unknown,known,tail` |
| normal, integration (the reported scenario) | `UnclaimedTrackTypeTest::anUnknownTrackBetweenKnownTracksKeepsItsArrangementPosition` (`tests/src/core/UnclaimedTrackTypeTest.cpp:294`) | known A, unknown type-9 B, known C: 2 claimed tracks built, B reported at `track[1]`, a load -> save -> load -> save round trip keeps the saved `<trackcontainer>` child order `known,future,second` both times |
| reconfiguration of a sibling expectation | `UnclaimedTrackTypeTest::aTrackWithAMissingOrMalformedTypeIsNotFabricatedIntoAnInstrumentTrack` | the two unreadable rows between two readable ones are now reported at their original `track[1]`/`track[2]` (were `track[2]`/`track[3]`, the appended positions the bug produced) |
| failure / exhaustion | existing slots, unchanged | malformed entries are still skipped and the sound ones re-emit; a null element captures nothing; an empty list re-emits nothing; a recorded position beyond the target's child count clamps to an append (head of `reemitUnclaimed`, and exercised whenever a refused row was captured last) |
| audio thread | n/a | load/save walks only; no per-period code touched |
| platforms | — | plain QDom/QVector code, no Qt-6-only API; the tests link the same `lmmsobjs` every platform builds |

## Commands and exit codes (copied from the logs in the run's log folder)

RED (tests written first; the first build failed on a `QCOMPARE` braced-initialiser macro in
the new test code itself — `build-1.log`, exit 2 — fixed in the test, then rebuilt):

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build -j4 --target UnclaimedElementsTest UnclaimedTrackTypeTest` | 2 (test compile error, fixed) then 0 | `build-1.log`, `build-2.log` |
| `ctest -R Unclaimed --output-on-failure` (from `build/tests`, buggy code) | **8** — mechanism actual `"known,known,unknown,tail"`; interleaved track reported as `track[2]` | `test-red-1.log` |

GREEN:

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build -j4 --target UnclaimedElementsTest UnclaimedTrackTypeTest` | 0 | `build-3.log` |
| `ctest -R Unclaimed --output-on-failure` (from `build/tests`) | **0** — 2/2 passed | `test-green-1.log` |
| `cmake --build build -j4 --target zene` (header changed, rebuilt) | 0 | `build-zene-1.log` |
| `cmake --build build -j4 --target DocumentIndexTest PartialLoadTest` | 0 | `build-4.log` |
| `ctest -R 'DocumentIndex\|PartialLoad' --output-on-failure` (from `build/tests`) | **0** — the `<song>` tail order the document index pins is unchanged | `test-siblings-1.log` |

Procedure step 4b (product patch reverted, then re-applied):

| Command | Exit | Log |
|---|---:|---|
| `git diff -- include/UnclaimedElements.h src/core/UnclaimedElements.cpp src/core/TrackContainer.cpp src/core/Track.cpp src/core/Song.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| `git apply -R .../logs/fix.patch` | 0 | |
| `cmake --build build -j4 --target UnclaimedElementsTest UnclaimedTrackTypeTest` | 0 | `build-4b-red.log` |
| `ctest -R Unclaimed --output-on-failure` (from `build/tests`) | **8** — both suites fail (`track[2]` reported; `known,known,unknown,tail`) | `test-4b-red.log` |
| `git apply .../logs/fix.patch` | 0 | |
| `cmake --build build -j4 --target UnclaimedElementsTest UnclaimedTrackTypeTest zene` | 0 | `build-4b-green.log` |
| `ctest -R Unclaimed --output-on-failure` (from `build/tests`) | **0** — 2/2 passed | `test-4b-green.log` |

Gates (`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`,
unpiped): fork-sources 0, all-sources-reproduce 0, no-upstream-regression 0, check-namespace 0,
no-tautology 0, doc-figures 0, complexity "no new item in your files", file-length "no new item
in your files", `RESULT: PASS`, script exit **0**. Log: `feature-check-1.log`.

Round 2 (logs in the `4548.r2` run folder; the QA hunk was already committed on this branch,
so `fix.patch` there is `git diff e7b71b8ba8 5dd6d8d22a -- src/core/Song.cpp`, the round-2
product change isolated from round 1):

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build -j4 --target UnclaimedTrackTypeTest UnclaimedElementsTest zene` (HEAD with QA hunk) | 0 | `build-1.log` |
| `ctest -R '^UnclaimedTrackTypeTest$' --output-on-failure` (from `build/tests`) | **0** — the cited reviewer command now passes | `test-1.log` |
| `git apply -R .../4548.r2/logs/fix.patch` (QA hunk only) | 0 | |
| `cmake --build build -j4 --target UnclaimedTrackTypeTest` | 0 | `build-2-red.log` |
| `ctest -R '^UnclaimedTrackTypeTest$' --output-on-failure` (from `build/tests`) | **8** — `[/song/trackcontainer/track[1]/futureChild, /song/trackcontainer/track[1]]` at `UnclaimedTrackTypeTest.cpp:317`, exactly the reviewer's regression | `test-2-red.log` |
| `git apply .../4548.r2/logs/fix.patch` (+ round-2 comment patch) | 0 | |
| `cmake --build build -j4 --target UnclaimedTrackTypeTest UnclaimedElementsTest zene` | 0 | `build-3-green.log` |
| `ctest -R Unclaimed --output-on-failure` (from `build/tests`) | **0** — 2/2 passed | `test-3-green.log` |
| `ctest -R '^UnclaimedTrackTypeTest$' --output-on-failure` (from `build/tests`) | **0** | `test-4-cited.log` |
| `python3 .../feature_check.py <worktree>` (unpiped) | **0** — `RESULT: PASS` | `feature-check-1.log` |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** With
  `git apply -R logs/fix.patch` (exit 0) and a rebuild (exit 0), `ctest -R Unclaimed` from
  `build/tests` gave **exit 8**: the mechanism slot got `known,known,unknown,tail` and the
  interleaved-track slot got `/song/trackcontainer/track[2]` (`test-4b-red.log`, round-1 run
  folder). After `git apply logs/fix.patch` and a rebuild (both exit 0), the same ctest gave
  **exit 0**, 2/2 passed (`test-4b-green.log`). The same failures were seen before the fix
  existed (`test-red-1.log`, exit 8). Round 2 isolates the QA hunk the same way: reverting
  only it (exit 0) and rebuilding (exit 0) makes the cited
  `ctest -R '^UnclaimedTrackTypeTest$'` fail with **exit 8**, reporting
  `/song/trackcontainer/track[1]/futureChild` at `UnclaimedTrackTypeTest.cpp:317`
  (`4548.r2/logs/test-2-red.log`); re-applying it (exit 0) and rebuilding (exit 0) makes the
  same command pass with **exit 0** (`4548.r2/logs/test-4-cited.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Both new slots write a
  fixed project string / DOM, drive the synchronous load and save, and assert on the parsed
  saved document and the load report. No timer, thread or tolerance is involved.
- **The fix is at the cause and complete.** The cause was the missing sibling position at
  capture and the unconditional append at re-emission. Capture now records the position
  (`UnclaimedElements.cpp:41-54,81`) and re-emission inserts at it (`:102-118`). Every caller
  was checked: `TrackContainer` (the arrangement-order case) honours positions; `Song` and
  `Track` pass `false` for the documented reasons in their own comments (fixed writer sequence
  and name-claimed sections; name-claimed children and attribute-positioned clips). The load
  report in `Song::unclaimedElements()` was updated to agree (`Song.cpp:3100-3144`),
  including — round 2 — the saved indices of known tracks' own preserved children
  (`Song.cpp:3111-3122`), checked against the interleaved fixture and by brute force over all
  claimed/preserved interleavings up to 6+4 slots.
- **No collateral damage.** No file format, serialisation or command schema changed;
  `UnclaimedElement` is never written to disk. A project whose tracks are all claimed re-saves
  byte-identically (empty refused list). A refused row captured after every claimed track
  still lands at the end. Hand-built entries without a position still append. The sibling
  suites that pin the `<song>` tail (`DocumentIndexTest`) and partial-load reports
  (`PartialLoadTest`) pass unchanged (`test-siblings-1.log`, exit 0), as do all pre-existing
  slots in both Unclaimed suites. Nothing new rejects any caller: the only new branch clamps
  an out-of-range position to an append.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the
  REAL evidence is quoted in the Verdict table (`UnclaimedElements.cpp:61` at base,
  `TrackContainer.cpp:137` at base, `Song.cpp:3118-3124` at base, plus the RED output).
- **Realtime, undo and commands.** Capture and re-emission run inside load/save walks on the
  control thread; no audio-thread path was touched, and no allocation, lock or log was added
  to one. No control command was added or changed, no undo step touched, so the
  ControlCommandsSnapshot canary does not move (feature check otherwise PASS).
- **Registration.** No new product or test file: all five changed product files and both test
  files were already registered (`UnclaimedElements.h/.cpp` are fork-new in
  `tests/fork-sources.txt`; `Song.cpp`, `Track.cpp`, `TrackContainer.cpp` already carry
  `tests/upstream-modifications.txt` entries). The feature check's fork-sources and
  all-sources-reproduce gates pass (`feature-check-1.log`, exit 0).
- **GUI.** No `src/gui` change, so no screenshot/recording artifact applies. The changed paths
  are the headless load/save walks the tests drive directly.
- **Platforms.** Plain QtCore/QtXml code (`QDomNode`, `QDomElement`), no Qt-6-only API, no
  `LMMS_PLUGIN_DIR` set by any test. Local TSan does not run on this box; the change adds no
  shared state (the index is a value copied at capture), so there is no new race to reason
  about beyond the existing load-thread confinement of the unclaimed lists.
- **What is not verified here.** A refused row whose claimed neighbours are reordered by the
  user between load and save keeps its recorded absolute index rather than following a
  neighbour track; that is the "restore at that position" contract the finding specifies, and
  no test drives a move-then-save here. Windows/macOS builds were not run (Linux only, as on
  this lane).

## Other findings

- The `<song>`-section and `<track>`-child append behaviour is deliberate (documented
  fixed writer sequence / name-based claiming), not a second instance of this bug, and is
  pinned as such by `DocumentIndexTest` passing unchanged.
- Round-2 review noted an untracked `Testing/` directory in the worktree. At the start of
  this round `git status --short --untracked-files=all` was clean and there is no
  `<worktree>/Testing`; the only such directory is ctest's own `build/tests/Testing` inside
  the ignored build tree, removed as scratch before submission. Nothing untracked remains.
