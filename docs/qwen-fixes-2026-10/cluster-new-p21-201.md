FIXED

# Cluster new-p21-201 - `~JournallingObject()` frees id 0 when a journal is live

Finding (Luna patrol, `src/core/JournallingObject.cpp`, destructor): objects created without a live
engine get id 0, but the destructor only checked `Engine::projectJournal()` before calling
`freeID( id() )`; when such an object is destroyed while an engine is live, `freeID( 0 )` runs for an
id that was never allocated.

Round 1 fixed that by skipping `freeID` whenever the id is 0. That was too wide: id 0 is not only the
"never registered" sentinel, it is also a table key a live object can own. Round 1's guard therefore
left an owned slot 0 in the journal after the owner was destroyed (a dangling pointer that the next
`changeID` dereferenced). Round 2 - this report - replaces that with an ownership-aware release and
corrects the report's own stale claim that id 0 always means "unregistered".

## Verdict: REAL

`freeID` is `reallocID( _id, nullptr )` (`include/ProjectJournal.h:371-374`), and `reallocID` is a plain
`m_joIDs[_id] = _obj` (`src/core/ProjectJournal.cpp:342-349`). So `freeID( 0 )` is a write into the
journal's id table, never a no-op. Two different situations reach it with id 0:

1. **The object was never registered.** The constructor stores 0 when no journal exists
   (`src/core/JournallingObject.cpp:39-51`, `m_id` at `:51`), and `allocID()` can never return 0 because
   every id it hands out is masked with `EO_ID_MSB` (`src/core/ProjectJournal.cpp:43`, `:336`). Freeing
   that 0 writes an entry for an id the journal never allocated.
2. **The object owns slot 0.** id 0 is not only a sentinel: `changeID( 0 )` registers a LIVE object at
   0. It is reachable from project load - `AutomatableModel::loadSettings` calls
   `changeID( nodeElement.attribute( "id" ).toInt() )` (`src/core/AutomatableModel.cpp:429`), and a model
   node without an `id` attribute parses to 0; the snapshot path does the same with a `-jid` attribute of
   "0" (`:454`). `changeID` then frees the object's real id and stores `this` under key 0
   (`src/core/JournallingObject.cpp:183`, `m_joIDs[0] = this`) with `m_id` set to 0 (`:184`).

Skipping `freeID( 0 )` unconditionally (round 1) is wrong for case 2: the entry stays and keeps pointing
at the object after it is destroyed. The next `changeID` that looks the id up finds that pointer and
dereferences it (`jo->nodeName()`, `src/core/JournallingObject.cpp:165`) - a use-after-free. Measured
this session, with only round 1's product change built in: the destruction case fails and the next
`changeID` dies with `Received signal 11 (SIGSEGV), code SEGV_MAPERR` in frame
`lmms::JournallingObject::changeID(unsigned int)` (log `test-3-round1-overguard-red.log`). That is the
reviewer's `[crash-or-data-loss]` entry, reproduced.

So the correct rule is ownership, not the value: **release the id when the journal's table maps it to
the object being destroyed or reassigned, and skip it when the object owns no entry** - which is exactly
what both lifecycle paths now do.

## The fix (both `freeID` call sites; `freeID` has no others)

`src/core/JournallingObject.cpp:60-68`, destructor:

```cpp
	// Zero can mean unregistered, but changeID(0) can also register this object.
	if( Engine::projectJournal() &&
		( id() != 0 || Engine::projectJournal()->journallingObject( 0 ) == this ) )
	{
		Engine::projectJournal()->freeID( id() );
	}
```

`src/core/JournallingObject.cpp:178-183`, `changeID` (the id it is leaving):

```cpp
		// Release zero only when this object actually owns its registration.
		if( m_id != 0 || Engine::projectJournal()->journallingObject( 0 ) == this )
		{
			Engine::projectJournal()->freeID( m_id );
		}
		Engine::projectJournal()->reallocID( _id, this );
```

Product code: commit `3ece020e53` (the guard) plus commit `a87607e09f` (the ownership test); this round
changes no product code, it verifies that pair and rewrites this report.

## Callers and siblings checked

| Site | Verdict |
| --- | --- |
| `src/core/JournallingObject.cpp:63-67` (destructor) | ownership-aware release; case 1 skipped, case 2 released |
| `src/core/JournallingObject.cpp:178-182` (`changeID`, leaving id) | same rule; an object that owns no entry does not write one, an owner releases it before taking the new id |
| `src/core/JournallingObject.cpp:183` (`reallocID( _id, this )`) | unchanged: `_id` comes only from `restoreState`'s `if( new_id )` path (`:140-144`) and the `AutomatableModel` parse, so a live object can still take slot 0 (documented fallback, see Other findings) |
| `include/ProjectJournal.h:371-374` (`freeID`) | unchanged; its only callers are the two above, so the rule lives at the call sites |
| `ProjectJournal::journallingObject(0)` | safe: `contains()` is checked first (`include/ProjectJournal.h:399-403`), so the lookup does not insert a default value |
| `clearJournal` (`ProjectJournal.cpp:453-458`), `stopAllJournalling` (`:466-476`), `Song::discardPendingAutomationWrites` (`src/core/Song.cpp:275`), `Song::applyPendingAutomationWrites` (`:303`) | unchanged and still tolerate a null entry; none of them depends on an id-0 entry existing |
| teardown (`Engine::destroy()` deletes the journal, `src/core/Engine.cpp:129`) | unchanged: the destructor still checks the journal first, so an object destroyed after the journal is gone does nothing |
| `AutomatableModel.cpp:429`, `:454` (`changeID` callers) | unchanged; their ability to register a model at id 0 is what makes the ownership test necessary |

No allocation, lock, wait or log is added on any thread: the change adds one dictionary lookup where a
write used to happen for unregistered objects and *removes* a write for them, and for owners it performs
the write the original code performed.

## Regression test

`tests/src/core/JournallingObjectIdReleaseTest.cpp` (registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`; the reason line for `src/core/JournallingObject.cpp`
is in `tests/upstream-modifications.txt`). Five slots, one engine brought up in `initTestCase`:

| Slot (line) | Row of the matrix | RED against |
| --- | --- | --- |
| `destroyingARegisteredObjectStillFreesItsId` (`:121`) | normal path, negative control: an id the journal allocated is released on destruction, and the test still fails if the destructor stops releasing ids | nothing - it passes in every state on purpose, so the other cases cannot pass by the destructor doing nothing |
| `destroyingAnUnregisteredObjectDoesNotClaimIdZero` (`:139`) | failure path, never registered: id 0 is not written into the table | unfixed base code (`test-2-reverted-red.log`) |
| `reassigningAnUnregisteredObjectDoesNotClaimIdZero` (`:159`) | sibling path, never registered: `changeID` on a 0-id object writes no entry for 0 and still registers the claimed id | unfixed base code (`test-2-reverted-red.log`) |
| `registeredZeroIdIsReleasedOnDestruction` (`:186`) | failure path, OWNED slot 0: destroying an object that `changeID(0)` registered releases the entry, so no stale pointer remains | round-1 code (`test-3-round1-overguard-red.log`, assertion at `:193`) |
| `registeredZeroIdIsReleasedOnReassignment` (`:196`) | sibling path, OWNED slot 0: reassigning away from 0 releases the entry | round-1 code (`test-3-round1-overguard-red.log`, SIGSEGV in `changeID`) |

Exhaustion: not applicable and deliberately not faked - the rule touches no cap and no id range
(`allocID()`'s masked space is unchanged, `ProjectJournal.cpp:43`, `:336`). Reconfiguration: the engine
boundary is the binary's own shape - the two 0-id objects are built before `Engine::init( true )` and
destroyed after it, and `cleanupTestCase()` runs `Engine::destroy()` on a table that also holds live
objects. Audio thread: none of this runs there; the change adds no allocation, lock, wait or log.
Platforms: no platform-specific code; the binary is a plain `QTEST_GUILESS_MAIN` target in `LMMS_TESTS`,
the same shape `tests/src/core/JournalBeginGuardTest.cpp:144` uses everywhere.

Deterministic: no clock, no sleep, no thread, no timeout, no retry. The seams are the engine lifecycle
(`Engine::init`/`Engine::destroy`) and the journal's public map (`journallingObjects()`,
`include/ProjectJournal.h:414`); the id a case claims is allocated by the journal at run time, never a
constant. Each case that needs a clean table calls `clearJournal()`, which drops freed-id entries
(`src/core/ProjectJournal.cpp:453-458`), so no case inherits another's state.

## RED / GREEN - both directions, re-run this session

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-201.r2/logs/` (this folder was written to
successfully this session; the earlier read-only external folder is not used).

The product change under test is committed (`3ece020e53`, `a87607e09f`), so a plain `git diff` is empty.
The reversal therefore takes the branch's own product diff for the file - base `34b5e30a24` to `HEAD` -
which is the same patch content and reverses cleanly:

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Baseline build, fixed code | `cmake --build build --target zene JournallingObjectIdReleaseTest -j4` | 0 | `build-1-baseline.log` |
| Baseline GREEN | `cd build/tests && ctest -R '^(JournallingObjectIdReleaseTest\|JournallingObjectRestoreTest\|JournalBeginGuardTest)$' --output-on-failure` | **0** | `test-1-baseline-green.log` (3/3) |
| Save the fix | `git diff 34b5e30a24 -- src/core/JournallingObject.cpp > .../logs/fix.patch` | 0 | `step4b-1-diff.log` |
| Revert the product change | `git apply -R .../logs/fix.patch` | 0 | `step4b-2-unapply.log` (`git diff --stat`: 1 file, 2 insertions, 8 deletions) |
| Rebuild, unfixed code | `cmake --build build --target zene JournallingObjectIdReleaseTest -j4` | 0 | `build-2-reverted.log` |
| **4b RED (base)** | `cd build/tests && ctest -R '^JournallingObjectIdReleaseTest$' --output-on-failure` | **8** | `test-2-reverted-red.log` |
| Reapply the fix | `git apply .../logs/fix.patch` | 0 | `step4b-3-reapply.log` (`git diff` empty afterwards) |
| Round-1-only product state | `git show 3ece020e53:src/core/JournallingObject.cpp > src/core/JournallingObject.cpp` (working-tree edit, no history rewrite) | 0 | `step4b-4-round1-state.log` |
| Rebuild, round-1 code | `cmake --build build --target zene JournallingObjectIdReleaseTest -j4` | 0 | `build-3-round1-overguard.log` |
| **RED (round-1 over-guard)** | `cd build/tests && ctest -R '^JournallingObjectIdReleaseTest$' --output-on-failure` | **8** | `test-3-round1-overguard-red.log` |
| Restore the fixed file | `git show HEAD:src/core/JournallingObject.cpp > src/core/JournallingObject.cpp` (`git diff` empty afterwards) | 0 | `step4b-5-restore.log` |
| Rebuild, fixed code | `cmake --build build --target zene JournallingObjectIdReleaseTest -j4` | 0 | `build-4-reapplied.log` |
| **4b GREEN** | `cd build/tests && ctest -R '^(JournallingObjectIdReleaseTest\|JournallingObjectRestoreTest\|JournalBeginGuardTest\|UndoBoundsTest)$' --output-on-failure` | **0** | `test-4-reapplied-green.log` (4/4) |

RED output against the unfixed base code (`test-2-reverted-red.log`) - the two phantom-entry cases fail,
the two ownership cases pass because the original code frees 0 unconditionally:

```
FAIL!  : JournallingObjectIdReleaseTest::destroyingAnUnregisteredObjectDoesNotClaimIdZero() '!journalClaimsIdZero( journal )' returned FALSE. (~JournallingObject() called freeID( 0 ) for an id the journal never allocated, so the journal's id table now holds an entry for id 0)
   Loc: [../../tests/src/core/JournallingObjectIdReleaseTest.cpp(152)]
FAIL!  : JournallingObjectIdReleaseTest::reassigningAnUnregisteredObjectDoesNotClaimIdZero() '!journalClaimsIdZero( journal )' returned FALSE. (changeID() called freeID( 0 ) for the id the object held before it was ever registered, so the journal's id table now holds an entry for id 0)
   Loc: [../../tests/src/core/JournallingObjectIdReleaseTest.cpp(181)]
PASS   : JournallingObjectIdReleaseTest::registeredZeroIdIsReleasedOnDestruction()
PASS   : JournallingObjectIdReleaseTest::registeredZeroIdIsReleasedOnReassignment()
Totals: 5 passed, 2 failed, 0 skipped, 0 blacklisted, 511ms
```

RED output against round 1's over-guard (`test-3-round1-overguard-red.log`) - the ownership case fails
and the next `changeID` dereferences the stale entry:

```
PASS   : JournallingObjectIdReleaseTest::destroyingAnUnregisteredObjectDoesNotClaimIdZero()
PASS   : JournallingObjectIdReleaseTest::reassigningAnUnregisteredObjectDoesNotClaimIdZero()
FAIL!  : JournallingObjectIdReleaseTest::registeredZeroIdIsReleasedOnDestruction() 'journal->journallingObject( 0 ) == nullptr' returned FALSE. ()
   Loc: [../../tests/src/core/JournallingObjectIdReleaseTest.cpp(193)]
Received signal 11 (SIGSEGV), code SEGV_MAPERR, at instruction address 0x000055c51e39816b, accessing address 0x000055c01d6d0b43
#5  0x000055c51e39816b in lmms::JournallingObject::changeID(unsigned int) ()
1/1 Test #260: JournallingObjectIdReleaseTest ...***Exception: SegFault  1.19 sec
```

GREEN with the fix (`test-4-reapplied-green.log`):

```
1/4 Test #259: JournallingObjectRestoreTest .....   Passed    0.28 sec
2/4 Test #260: JournallingObjectIdReleaseTest ...   Passed    0.60 sec
3/4 Test #261: UndoBoundsTest ...................   Passed    1.38 sec
4/4 Test #783: JournalBeginGuardTest ............   Passed    0.59 sec

100% tests passed out of 4
```

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - EXIT 0,
`gates-1.log`:

```
feature-check kads-new-p21-201 (base 34b5e30a2, 7 changed files; logs in .../build/feature-check)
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

## Corrections to the round-1 report

- Round 1 wrote that id 0 "cannot be mistaken for a registered one" and that "no reader of the table is
  corrupted by the phantom entry today". The first sentence is false: `changeID( 0 )` registers a live
  object at 0 (`AutomatableModel.cpp:429`), and round 1's unconditional guard then kept that registration
  after the owner died - the dangling pointer this round fixes. Both statements are withdrawn.
- Round 1 called `changeID( 0 )` "a separate contract question ... left alone" while also claiming the
  destructor could not leave a stale entry. That is the error above; the release is now ownership-aware
  on both paths.

## Worktree housekeeping

`git status` on the branch is clean apart from this report's own commit. The untracked `Testing/`
directory mentioned in the review is not in the worktree: `build/tests/Testing/` exists inside the build
tree and is ignored by `.gitignore:1:/build*/`, and nothing in it was touched this session.

## Other findings (not fixed here)

- Two objects still cannot hold slot 0 at once: `changeID( 0 )` on a second object finds the first one at
  0 and refuses with `JO-ID 0 already in use` (`src/core/JournallingObject.cpp:161-176`). A model whose
  node carries no `id` therefore keeps its existing id; that refusal is pre-existing behaviour and is
  unchanged by this fix.
- A model that does take slot 0 writes `id="0"` (`ProjectJournal::idToWrite(0)`), and on the next load
  `restoreState`'s `if( new_id )` (`src/core/JournallingObject.cpp:140-144`) refuses it and the object
  gets a fresh session id. That fallback is the contract recorded in
  `docs/qwen-fixes-2026-10/cluster-2266.md`; it is not changed here.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Reverted to base: `git apply -R` EXIT 0, build EXIT 0, `ctest` **EXIT 8** (`test-2-reverted-red.log`,
  output quoted above). Reapplied: `git apply` EXIT 0, build EXIT 0, `ctest` **EXIT 0**
  (`test-4-reapplied-green.log`, 4/4). The round-1 over-guard state is a third, separately measured
  state: `ctest` **EXIT 8** with the ownership case failing and `changeID` segfaulting
  (`test-3-round1-overguard-red.log`), which is what the two ownership slots are there to catch.
- **The test is deterministic.** No wall-clock read, no sleep, no thread, no timeout, no retry. Seams:
  the engine lifecycle (`Engine::init( true )` / `Engine::destroy()`), the journal's public
  `journallingObjects()` map, and ids allocated by the journal at run time (never constants). Cases that
  need a clean table call `clearJournal()`, and each failure is a plain `QCOMPARE`/`QVERIFY2`.
- **The fix is at the cause and complete.** The rule is applied at `freeID`'s only two call sites
  (`src/core/JournallingObject.cpp:63-67` and `:178-182`); `freeID` gains no other caller; a registered
  id is still released on destruction (negative control) and the lookup used for the ownership test does
  not insert anything (`include/ProjectJournal.h:399-403`). See the callers table.
- **No collateral damage.** The release happens exactly when the journal maps the id to the object being
  destroyed or reassigned; an object that owns no entry still writes nothing, so no other object's
  registration can be clobbered. No cap, limit or check was added. `UndoBoundsTest` (depth caps, the drag
  rule, the byte budget), `JournallingObjectRestoreTest` and `JournalBeginGuardTest` pass with the fix,
  and `JournallingObjectRestoreTest` pins the no-engine direction of the same code.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.** Not applicable - the
  verdict is FIXED, and both RED runs above show it was not already fixed on this branch.
