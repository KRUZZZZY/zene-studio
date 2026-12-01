FIXED

# Cluster new-p21-201 - `~JournallingObject()` frees id 0 when a journal is live

Finding (Luna patrol, `src/core/JournallingObject.cpp`, destructor): objects created without a live
engine get id 0, but the destructor only checked `Engine::projectJournal()` before calling
`freeID( id() )`; when such an object is destroyed while an engine is live, `freeID( 0 )` runs for an
id that was never allocated.

## Verdict: REAL

`freeID( 0 )` is not a no-op. `freeID` is `reallocID( _id, nullptr )`
(`include/ProjectJournal.h:371-374`), and `reallocID` is a plain `m_joIDs[_id] = _obj`
(`src/core/ProjectJournal.cpp:342-349`). So the destructor of an object the journal never saw wrote an
entry for id 0 into the journal's own id table - an id `allocID()` can never hand out, because every id
it returns is masked with `EO_ID_MSB` (`src/core/ProjectJournal.cpp:43`, `:336`). The same entry is
where a live object that took id 0 through `changeID()` keeps its registration
(`src/core/JournallingObject.cpp:186-190` before this fix called `freeID( m_id )` with `m_id == 0`
first), so one object's destruction could erase another object's registration.

The code states the invariant it did not implement: the constructor stores 0 for "no journal saw this
object" and says the destructor's `freeID()` is skipped for exactly that reason
(`src/core/JournallingObject.cpp:39-51`, the sentence at `:49-50`). The destructor did not check the id.

Severity, stated honestly: no reader of the table is corrupted by the phantom entry today. Every walk
of `journallingObjects()` tolerates a null value - `ProjectJournal::clearJournal()`
(`src/core/ProjectJournal.cpp:453-458`), `stopAllJournalling()` (`:466-476`), and the two `Song` walks
(`src/core/Song.cpp:275`, `:303`, both `dynamic_cast` the entry). The defect is the write itself: a
journal entry for an id the journal never allocated, produced by destroying an object that has nothing
to give back.

## The fix (2 call sites, no behaviour change for a real id)

`freeID` has exactly two callers in the tree, both in this file (checked with the fff `grep` tool for
`freeID` - matches in `src/` and `include/` are the declaration at `include/ProjectJournal.h:371`, this
file's two calls, and nothing else).

1. `src/core/JournallingObject.cpp:69` - the destructor now requires an id the journal handed out:
   `if( Engine::projectJournal() && id() != 0 )`.
2. `src/core/JournallingObject.cpp:183-189` - the sibling: `changeID()` frees the id it is LEAVING, and
   an object that was never registered (id 0) has none, so `freeID( m_id )` is now inside
   `if( m_id != 0 )`.

Every id a project carries is unchanged by this: a file id reaches `changeID()` through
`restoreState()`'s `if( new_id )` guard (`src/core/JournallingObject.cpp:140-144`), and
`AutomatableModel`'s snapshot path (`src/core/AutomatableModel.cpp:429`, `:454`) skips 0 the same way
before it is ever looked at, so no saved data can name id 0 and nothing that used to be freed is
skipped now. The journal-null branch is untouched, so teardown ordering (`Engine::destroy()` deletes the
journal at `src/core/Engine.cpp:129`) behaves exactly as before.

## Regression test

`tests/src/core/JournallingObjectIdReleaseTest.cpp` (new; registered in `tests/CMakeLists.txt` beside
`JournallingObjectRestoreTest.cpp`, `tests/fork-sources.txt`, `tests/all-sources.txt`, and a reason line
for `src/core/JournallingObject.cpp` in `tests/upstream-modifications.txt`).

Test matrix, and what each row became:

| Row | Status |
| --- | --- |
| Normal path | `destroyingARegisteredObjectStillFreesItsId` - an object the journal registered through `allocID()` still frees its id on destruction (`journallingObject( id )` is the object, then null). This is the negative control: it passes with AND without the fix, so the two cases below cannot pass by the destructor doing nothing. |
| Failure path (the bug) | `destroyingAnUnregisteredObjectDoesNotClaimIdZero` - a `JournallingObject` built before `Engine::init()` (id 0), destroyed while the engine is live: the journal's table holds no entry for id 0. |
| Sibling path | `reassigningAnUnregisteredObjectDoesNotClaimIdZero` - `changeID()` on an object that was never registered, asserting the journal's table holds no entry for id 0 afterwards AND that the object ends up registered under the id it claimed. The new id is taken from a probe object the journal allocated and that was then destroyed, so the value is not a guess at the allocator's next pick. |
| Exhaustion | Not applicable, and deliberately not faked: the fix touches no allocation, no cap and no id range. `allocID()`'s 24-bit masked space (`src/core/ProjectJournal.cpp:43`, `:336`) is unchanged; a test that exhausted it would be a test of `allocID`, not of this bug. |
| Reconfiguration | The engine boundary is covered by the binary itself: the objects are built with no journal (before `Engine::init( true )`) and destroyed with one, and `cleanupTestCase()` runs `Engine::destroy()` on a journal that also holds live objects. The other direction (destruction after the journal is gone) is the pre-existing `Engine::projectJournal()` null check, already pinned by `tests/src/core/JournallingObjectRestoreTest.cpp`, which passes here. |
| Audio thread | The destructor is not audio-thread code, and the change REMOVES work (a hash insert) instead of adding any: no allocation, lock, wait or log is added on any thread. |
| Supported platforms | No platform-specific code in the fix or the test. The binary is a `QTEST_GUILESS_MAIN` with `Engine::init( true )`, the pattern `tests/src/core/JournalBeginGuardTest.cpp:144` already uses on every job, and it builds through the ordinary `LMMS_TESTS` target list (it compiled and ran here). |

Deterministic: no clock, no sleep, no thread, no timeout. The seam is the engine's own lifecycle
(`Engine::init`/`Engine::destroy`) and the journal's public map (`journallingObjects()`), and the id the
sibling case claims is allocated by the journal itself at run time.

## RED / GREEN (procedure step 4b) - all of it re-run this session

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-201.r1/logs/`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Reconfigure the tree for the new target | `cmake --build build --target zene -j4` | 0 | `build-4-reconfigure.log` |
| Build the new test (unfixed product code) | `cmake --build build --target JournallingObjectIdReleaseTest -j4` | 0 | `build-5-red.log` |
| **RED** | `cd build/tests && ctest -R '^JournallingObjectIdReleaseTest$' --output-on-failure` | **8** | `test-3-red.log` |
| Build again after the clearJournal start-of-case reset | `cmake --build build --target JournallingObjectIdReleaseTest -j4` | 0 | `build-6-red.log` |
| **RED** (final test file, unfixed product code) | same `ctest` | **8** | `test-4-red.log` |
| Save the fix | `git diff -- src/core/JournallingObject.cpp > .../logs/fix.patch` | 0 | `step4b-1-diff.log` |
| Revert the product change | `git apply -R .../logs/fix.patch` | 0 | `step4b-2-unapply.log` (`git diff --stat` prints nothing after it) |
| Rebuild with the fix reverted | `cmake --build build --target zene JournallingObjectIdReleaseTest -j4` | 0 | `build-8-reverted.log` (recompiles `JournallingObject.cpp.o`) |
| **4b RED** | `cd build/tests && ctest -R '^JournallingObjectIdReleaseTest$' --output-on-failure` | **8** | `test-6-reverted-red.log` |
| Reapply the fix | `git apply .../logs/fix.patch` | 0 | `step4b-3-reapply.log` (`git diff --stat`: 1 file, 15 insertions, 2 deletions) |
| Rebuild with the fix | `cmake --build build --target zene JournallingObjectIdReleaseTest -j4` | 0 | `build-9-reapplied.log` |
| **4b GREEN** | `cd build/tests && ctest -R '^(JournallingObjectIdReleaseTest|JournallingObjectRestoreTest|JournalBeginGuardTest)$' --output-on-failure` | **0** | `test-7-reapplied-green.log` |
| Green with the fix (first run, before 4b) | same `ctest` | 0 | `test-5-green.log` |
| Undo family, with the fix | `cmake --build build --target UndoBoundsTest -j4`, then `ctest -R '^UndoBoundsTest$'` | 0 / **0** | `build-10-undobounds.log`, `test-8-undobounds.log` |

RED output (`test-6-reverted-red.log`), both cases failing on their own assertion, with the negative
control still passing:

```
PASS   : JournallingObjectIdReleaseTest::destroyingARegisteredObjectStillFreesItsId()
FAIL!  : JournallingObjectIdReleaseTest::destroyingAnUnregisteredObjectDoesNotClaimIdZero() '!journalClaimsIdZero( journal )' returned FALSE. (~JournallingObject() called freeID( 0 ) for an id the journal never allocated, so the journal's id table now holds an entry for id 0)
   Loc: [../../tests/src/core/JournallingObjectIdReleaseTest.cpp(152)]
FAIL!  : JournallingObjectIdReleaseTest::reassigningAnUnregisteredObjectDoesNotClaimIdZero() '!journalClaimsIdZero( journal )' returned FALSE. (changeID() called freeID( 0 ) for the id the object held before it was ever registered, so the journal's id table now holds an entry for id 0)
   Loc: [../../tests/src/core/JournallingObjectIdReleaseTest.cpp(181)]
Totals: 3 passed, 2 failed, 0 skipped, 0 blacklisted, 573ms
```

GREEN output (`test-7-reapplied-green.log`):

```
1/3 Test #259: JournallingObjectRestoreTest .....   Passed    0.09 sec
2/3 Test #260: JournallingObjectIdReleaseTest ...   Passed    0.58 sec
3/3 Test #783: JournalBeginGuardTest ............   Passed    0.60 sec

100% tests passed out of 3
```

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`

| Run | EXIT | Log | Result |
| --- | --- | --- | --- |
| First | 1 | `gates-2.log` | `fork-sources` and `all-sources-reproduce` FAIL: the new test file was not tracked yet, and both gates derive their list from `git ls-files`, so the manifest named a path the recipe could not derive. |
| After `git add` of the six changed paths | **0** | `gates-3.log` | All eight rows PASS. |

```
feature-check kads-new-p21-201 (base 34b5e30a2, 6 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Callers and siblings checked

| Site | Verdict |
| --- | --- |
| `src/core/JournallingObject.cpp:69` (`~JournallingObject`) | fixed, the finding's site |
| `src/core/JournallingObject.cpp:186-189` (`changeID`) | fixed: the same `freeID` with the id the object is leaving, 0 for an object that was never registered |
| `include/ProjectJournal.h:371-374` (`freeID`) | unchanged; its only callers are the two above, so the guard belongs at the call sites (a header change would have rebuilt every target that includes it for a two-line fix) |
| `ProjectJournal::journallingObject(0)` | unchanged: before and after, id 0 maps to no object (the phantom entry it used to find was a null value anyway) |
| `ProjectJournal::clearJournal`, `stopAllJournalling`, `Song::discardPendingAutomationWrites`, `Song::applyPendingAutomationWrites` | unchanged: all four tolerate a null value and none depends on an id-0 entry existing |
| `AutomatableModel.cpp:429`, `:454` (`changeID` callers) | unchanged behaviour: they can still call `changeID( 0 )`, and the only difference is that an unregistered object no longer writes the phantom entry on its way to the id it claims |
| `JournallingObject::restoreState` (`:140-144`) | unchanged: `if( new_id )` already refuses a saved id of 0 |

## Other findings (not fixed here)

- `AutomatableModel::loadSettings` calls `changeID( nodeElement.attribute( "id" ).toInt() )`
  unconditionally (`src/core/AutomatableModel.cpp:429`). A model node with no `id` attribute therefore
  moves a live model to slot 0 (`changeID( 0 )` with `id() != 0`), and `docs/qwen-fixes-2026-10/cluster-2266.md`
  records that zero-id branch as the intended "this object has no saved id" fallback. Two objects that
  take id 0 share one table entry. That is a separate contract question from this finding, so it is
  left alone.
- The two `Song` walks (`src/core/Song.cpp:275`, `:303`) rely on `dynamic_cast` tolerating a null entry
  in `journallingObjects()`; they are correct today, and nothing in this change alters them.

## Self-check

Every ASK item from `submit_check.py`, answered with what was seen this session (logs in
`.../new-p21-201.r1/logs/`):

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** RED:
  `git apply -R fix.patch` (EXIT 0) -> `cmake --build build --target zene JournallingObjectIdReleaseTest -j4`
  (EXIT 0, `build-8-reverted.log`) -> `ctest -R '^JournallingObjectIdReleaseTest$'` **EXIT 8**
  (`test-6-reverted-red.log`, output quoted above). GREEN: `git apply fix.patch` (EXIT 0) ->
  rebuild (EXIT 0, `build-9-reapplied.log`) -> `ctest -R '^(JournallingObjectIdReleaseTest|JournallingObjectRestoreTest|JournalBeginGuardTest)$'`
  **EXIT 0** (`test-7-reapplied-green.log`, 3/3 passed). The first RED run of the same test before any
  product change is `test-3-red.log` / `test-4-red.log`, both EXIT 8.
- **The test is deterministic.** No wall-clock read, no sleep, no thread, no timeout, no retry. The seam
  is the engine's own lifecycle: two `JournallingObject`s are constructed in `initTestCase` before
  `Engine::init( true )` (id 0 by construction) and destroyed afterwards; the journal is read through its
  public map (`ProjectJournal::journallingObjects()`, `include/ProjectJournal.h:414`). The id the sibling
  case claims is allocated by the journal at run time (a probe object is created and destroyed, and its
  freed id is reused) rather than hard-coded, so the case cannot collide with a randomly allocated id.
  Each case starts from `clearJournal()`, which drops freed-id entries (`src/core/ProjectJournal.cpp:453-458`),
  so the two cases fail independently instead of the second inheriting the first one's entry.
- **The fix is at the cause and complete.** `freeID`'s only two callers (`src/core/JournallingObject.cpp:69`
  and `:186-189`) both now require an id the journal allocated; `freeID` itself is unchanged and has no
  other callers (checked with fff `grep` for `freeID`). `changeID`'s `reallocID( _id, this )` is untouched:
  `_id` comes from `if( new_id )`-guarded callers. See the "Callers and siblings checked" table.
- **No collateral damage.** The guard can only skip a `freeID` for id 0, and no saved document can name
  id 0 as a journal id: `restoreState` refuses a zero id (`:140-144`) and `AutomatableModel` parses its
  ids the same way. Nothing else that used to be freed is still freed: the negative-control case proves a
  registered object's id is still released on destruction. No limit or check was added, so no other
  caller can be rejected by one. `UndoBoundsTest` (undo depth, the drag rule, the byte budget) passes
  with the fix, as do `JournallingObjectRestoreTest` and `JournalBeginGuardTest`.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.** Not applicable - the
  verdict is FIXED, and the reverted-code run above is the evidence that it was not already fixed on this
  branch (`34b5e30a24`): with the product change reverted the test fails, with it applied the test passes.
