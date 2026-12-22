FALSE-POSITIVE

## Verdict and evidence

**FALSE-POSITIVE.** The finding read `Note::setId` in isolation. On the
document-load path the caller intercepts an invalid stored id (negative or
unparseable) and calls `ProjectIds::noteLoadAssignment(id())` instead of
`setId`, so the counting - and the counter floor that prevents a collision -
already happens at the call site.

- `src/core/Note.cpp:334-347` - `Note::setId(int)` returns early on
  `id < 0` (line 336), keeping the constructor id; for `id >= 0` it sets
  `m_id` and calls `ProjectIds::observe(id)` (line 346), as reported.
- `src/core/Note.cpp:706-718` - the only document-load caller guards before
  calling it: gated on `if( ProjectIds::isDocumentElement( _this ) )`
  (line 706, precisely the document-element case the report describes),
  `if( ok && stored >= 0 ) { setId( stored ); } else { ProjectIds::noteLoadAssignment( id() ); }`
  (lines 712-713), and a missing id takes the same call (line 717). A
  negative or unparseable stored id never reaches `setId` on this path and
  IS counted.
- `src/core/Note.cpp:188` - the kept id is `m_id( ProjectIds::allocate() )`
  from the constructor, which is what `noteLoadAssignment(id())` then floors.
- `src/core/ProjectIds.cpp:242-249` - `noteLoadAssignment(int)` increments
  `s_loadAssignments` and raises `s_documentFloor`/`s_next` above the kept
  id (via `successorOf`), so `restoreFromDocument`
  (`src/core/ProjectIds.cpp:185`, `s_next = next > s_documentFloor ?
  next : s_documentFloor`) cannot hand the kept number out again - the
  collision the report fears is already prevented.

Siblings keep the same guard+else shape (verified this session):
`src/core/Track.cpp:984-996`, `src/core/Clip.cpp:229-237`,
`src/core/Effect.cpp:207-220`, `src/core/Mixer.cpp` (MixerChannel load) and
the duplicate-repair pass `src/core/Song.cpp:2242-2257`
(`note->setId(ProjectIds::allocate())` then `noteLoadAssignment(note->id())`
at line 2256 - always >= 0). No other caller passes a negative id to
`Note::setId`.

Deliberately NOT "fixed" by adding `noteLoadAssignment` to `setId`'s negative
branch: the counting must stay behind the `isDocumentElement` gate
(`src/core/Note.cpp:706`) so COPY/clipboard/clone payloads (rule R4,
constructor id kept, nothing counted) are not inflated, and it would
double-count alongside the existing else branches in the sibling loaders.
Saved-project compatibility is already safe: the negative wire value is
dropped and the save writes the kept non-negative constructor id.

## Regression test (pins the contract; fails without the guard, passes with it)

New file `tests/src/core/NegativeNoteIdTest.cpp`, its own target (registered
in `tests/CMakeLists.txt`; `StableTrackIdsTest.cpp` is at Gate 7's limit).
Five slots, hand-written project XML, no clock:

| slot | shape | assertion |
| --- | --- | --- |
| `negativeStoredIdsAreCountedAndReserved` | two notes, `id="-1"` | both ids >= 0 and distinct, `loadAssignments()==2`, `next()` above both, save/reopen round trip keeps ids with `loadAssignments()==0` |
| `unparseableStoredIdsAreCountedAndReserved` | two notes, `id="bogus"` | same |
| `singleNegativeStoredIdIsCountedAndReserved` | one note, `id="-1"` | `loadAssignments()==1`, `next()` above the kept id, round trip clean |
| `singleUnparseableStoredIdIsCountedAndReserved` | one note, `id="bogus"` | same |
| `singleMissingStoredIdIsCounted` | one note, no `id` attribute (control) | same (`Note.cpp:717` branch) |

Track and clip carry honest ids (90 and 91) so they count nothing; the
single-note slots are the pinning cases - the duplicate-repair pass
(`Song.cpp:2242`) is a no-op for a lone note, so only the
`Note.cpp:713` else branch can count the kept id.

Mutation proof (procedure step 4b, adapted to a false positive: the
"product change" is the guard itself, removed and restored):

- `git diff -- src/core/Note.cpp > …/logs/mutation.patch` - EXIT=0 (one line:
  `- else { ProjectIds::noteLoadAssignment( id() ); }`).
- With the guard removed (`cmake --build build --target NegativeNoteIdTest`,
  `010-build-red-mutation3.log` EXIT=0), `ctest -R '^NegativeNoteIdTest$'`
  (`011-test-red-mutation3.log`) EXIT=**8**: the four invalid-id slots fail
  with `Actual (ProjectIds::loadAssignments()): 0, Expected (2)/(1)` at
  `NegativeNoteIdTest.cpp(216)`/`(247)`; the missing-id control passes,
  confirming the failure isolates the line-713 branch.
- `git apply -R …/logs/mutation.patch` - EXIT=0; rebuild
  `cmake --build build --target zene NegativeNoteIdTest StableTrackIdsTest`
  (`012-build-green.log`) EXIT=0.

An earlier iteration of the two-note slots alone passed even with the guard
removed (`007-test-red-mutation.log` EXIT=0): the duplicate-repair pass
rescued the count. That is the documented pitfall of this finding family;
the single-note slots exist to defeat it.

## Commands, with exit codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-182.r1/logs`. Builds:
`cmake --build build --target <t> --parallel 4`. Tests: `ctest -R <regex>
--output-on-failure` from `build/tests`.

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target NegativeNoteIdTest` (before CMake saw the new target) | 2 | `001-build-green-baseline.log` - `No rule to make target` |
| 2 | `cmake -S . -B build` | 97 | `002-cmake-reconfigure.log` - `bunny-guard: configuring is the parent's job` |
| 3 | `cmake --build build --target zene` (regenerates the cache) | 0 | `003-build-existing-target-probe.log` |
| 4 | `cmake --build build --target NegativeNoteIdTest` (tree as found) | 0 | `004-build-negative-note-id.log` |
| 5 | `ctest -R '^NegativeNoteIdTest$'` (tree as found) | 0 | `005-test-green-baseline.log` |
| 6 | `git diff -- src/core/Note.cpp > …/logs/mutation.patch` | 0 | (stdout shown in session) |
| 7 | `cmake --build build --target NegativeNoteIdTest` (guard removed) | 0 | `006-build-red-mutation.log` |
| 8 | `ctest -R '^NegativeNoteIdTest$'` (guard removed, two-note test) | 0 | `007-test-red-mutation.log` - repair pass masked it |
| 9 | `cmake --build build --target NegativeNoteIdTest` (guard removed, single-note test) | 0 | `008-build-red-mutation2.log` |
| 10 | `ctest -R '^NegativeNoteIdTest$'` (guard removed) | 8 | `009-test-red-mutation2.log` - counts 2/3 vs 1 (track/clip counted too) |
| 11 | `cmake --build build --target NegativeNoteIdTest` (guard removed, honest-id fixtures) | 0 | `010-build-red-mutation3.log` |
| 12 | `ctest -R '^NegativeNoteIdTest$'` (guard removed) | **8** | `011-test-red-mutation3.log` - `loadAssignments(): 0, Expected 2/1` |
| 13 | `git apply -R …/logs/mutation.patch` | 0 | (session output) |
| 14 | `cmake --build build --target zene NegativeNoteIdTest StableTrackIdsTest` | 0 | `012-build-green.log` |
| 15 | `ctest -R '^(NegativeNoteIdTest\|StableTrackIdsTest\|TakeGroupIdReservationTest\|ProjectRevIdsTest)$'` | 8 | `013-test-green-family.log` - two binaries unbuilt (`Not Run`) |
| 16 | `cmake --build build --target ProjectRevIdsTest TakeGroupIdReservationTest` | 0 | `014-build-family-more.log` |
| 17 | `ctest -R '^(NegativeNoteIdTest\|StableTrackIdsTest\|TakeGroupIdReservationTest\|ProjectRevIdsTest)$'` | **0** | `015-test-green-family.log` - 4/4 passed |
| 18 | `python3 …/qwen/feature_check.py <worktree>` | 1 | `016-feature-check.log` - fork-sources + all-sources FAIL (stale report entry / unstaged file; see below) |
| 19 | `bash tests/fork-sources-gate.sh` | 1 | `017-gate-fork-sources.log` - same two failures, quoted in session |
| 20 | `git add tests/src/core/NegativeNoteIdTest.cpp tests/CMakeLists.txt tests/fork-sources.txt tests/all-sources.txt docs/qwen-fixes-2026-10/cluster-new-p23-182.md` then `bash tests/all-sources-reproduce.sh` | 0 | `018-gate-all-sources-reproduce.log` - `REPRODUCES` |
| 21 | `python3 …/qwen/feature_check.py <worktree>` (after staging) | **0** | `019-feature-check-final.log` - `RESULT: PASS`, all 8 gates PASS |
| 22 | `git commit -m "test(ids): pin negative-note-id load counting for cluster new-p23-182 (FALSE-POSITIVE)"` | 0 | `021-commit.log`; commit `2dbdd634c42f68b6ef0206cde2f933c6e3705614` (the commit named in proof.json) |
| 23 | `python3 …/qwen/submit_check.py <worktree> new-p23-182` | 0 | `020-submit-check.log` - `RESULT: PASS - submit` (6 PASS, 5 ASK answered below) |

## Gates

First `feature_check.py` run (`016-feature-check.log`, EXIT=1):

```
  FAIL  fork-sources            exit 1
  FAIL  all-sources-reproduce   exit 1
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: FAIL
```

Both failures are the same registration mechanics, not code:
`docs/qwen-fixes-2026-10/cluster-new-p23-182.md stale entry in
tests/fork-sources.txt (no such file)` (`017-gate-fork-sources.log`) and
`all-sources.txt does not match the recipe` with
`-tests/src/core/NegativeNoteIdTest.cpp` - the recipe derives from
`git ls-files`, so the new test file must be staged. Fixed by writing this
report (row 20) and staging the five paths; the re-run is row 21
(`019-feature-check-final.log`, EXIT=0, `RESULT: PASS`).

## Self-check

`submit_check.py` (`020-submit-check.log`, EXIT=0) printed `RESULT: PASS -
submit` with 6 PASS lines and the 5 ASK items below, answered with evidence
from this session's logs.

1. **The regression test FAILS with the product change reverted and PASSES
   with it (exit codes).** FALSE-POSITIVE adaptation: there is no product
   fix to revert, so the "change" removed is the guard the report
   describes (`Note.cpp:713` else branch), captured in
   `…/logs/mutation.patch` (`git diff`, EXIT=0). Removed:
   `cmake --build build --target NegativeNoteIdTest` (`010-build-red-mutation3.log`,
   EXIT=0) then `ctest -R '^NegativeNoteIdTest$'` (`011-test-red-mutation3.log`,
   EXIT=**8**) - the four invalid-id slots fail with
   `Actual (ProjectIds::loadAssignments()): 0, Expected (2)/(1)` while the
   missing-id control passes. Restored with `git apply -R mutation.patch`
   (EXIT=0) and rebuilt (`012-build-green.log`, EXIT=0); the family run
   (`015-test-green-family.log`, EXIT=**0**, 4/4 passed) includes
   `NegativeNoteIdTest` green. The proof.json `red_command`/`green_command`
   reproduce exactly these two states from the commit.
2. **The test is deterministic: no wall-clock timing, sleeps or races.**
   `tests/src/core/NegativeNoteIdTest.cpp` has no `qWait`, no sleep and no
   thread: five slots load hand-written project XML from a `QTemporaryDir`
   through `Song::loadProject` and assert `ProjectIds::loadAssignments()`,
   `ProjectIds::next()` and the loaded note ids. The injected values are
   the stored ids themselves (`-1`, `bogus`, absent; honest track/clip ids
   90/91). Runs observed: baseline green (`005-…log`, EXIT=0), mutation red
   (`011-…log`, EXIT=8), family green (`015-…log`, EXIT=0) - same outcomes
   on every completed run.
3. **The fix is at the cause and complete: every caller and sibling was
   checked and stays consistent.** No product code changed (FALSE-POSITIVE);
   the change is the new test + registration only (`git status` at commit:
   `tests/CMakeLists.txt`, `tests/all-sources.txt`, `tests/fork-sources.txt`,
   the new test file, this report). Siblings verified this session to keep
   the same guard+else shape: `Track.cpp:984-996`, `Clip.cpp:229-237`,
   `Effect.cpp:207-220`, `Mixer.cpp` (MixerChannel load, grep-verified
   `noteLoadAssignment` at line 3065/3069), and the duplicate-repair pass
   `Song.cpp:2242-2257`. `Note::setId` itself is left untouched on purpose:
   counting must stay behind the `isDocumentElement` gate so COPY/clipboard
   payloads are not inflated (see Verdict).
4. **No collateral damage: old projects and saved data still load as
   before; no limit or check added.** No product behaviour changed at all:
   `src/core/Note.cpp` is byte-identical to the base (the mutation was
   applied and reverted, `git status` clean apart from the five test/report
   paths). The test's save/reopen round trip asserts a malformed file's
   kept ids persist unchanged with zero second-load assignments, and the
   `StableTrackIdsTest` / `ProjectRevIdsTest` / `TakeGroupIdReservationTest`
   family stayed green (`015-test-green-family.log`, EXIT=0). No new check
   or limit was added to any caller.
5. **FALSE-POSITIVE evidence (code file:line / contract).**
   `src/core/Note.cpp:706-718` (the `isDocumentElement` gate and the
   `else { ProjectIds::noteLoadAssignment( id() ); }` at line 713),
   `src/core/Note.cpp:188` (constructor-allocated kept id),
   `src/core/ProjectIds.cpp:242-249` (count + floor raise) and
   `src/core/ProjectIds.cpp:185` (`restoreFromDocument` floored by
   `s_documentFloor`). The intended contract is stated at
   `src/core/Note.cpp:688-705` and `docs/specs/SPEC-stable-ids.md` R3/R4.

## Other findings

- `Track::setId` (`src/core/Track.cpp`, scout-noted) has no negative guard
  of its own, unlike Note/Clip/Effect/MixerChannel; its load caller guards
  the same way (`Track.cpp:990-991`). Left alone: the patrol finding is
  about `Note::setId`, and changing the Track family is a separate unit.
