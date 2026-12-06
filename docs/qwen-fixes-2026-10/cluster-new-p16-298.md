ALREADY-FIXED

# cluster new-p16-298 - "Adding an automation target publishes it before render capacity is grown"

**Verdict: ALREADY-FIXED** on branch `bugs/qwen-new-p16-298` (worktree base `8e48d6bd35`).

The finding describes the state of `AutomationClip::addObject()` **before** commit `37179b9c17`
(*fix(cluster new-p14-414-port): connect automation targets under the render-exclusion guard*),
which is an ancestor of this branch's HEAD. On this branch `addObject()` takes the engine's change
guard before it touches the target list, and the growth it reports runs **inside** that guard, so
a render period cannot start between the publication of the new target and the growth of the
render scratch. Nothing in this job changed product code; the evidence is the code and the
executed red/green run below.

## What the finding claims, and where it came from

> `addObject()` mutates the target list before calling `noteAutomationGrowth()`, and does not first
> acquire the engine change guard. The render can observe the new target while its scratch capacity
> still reflects the old target count.

That is an exact description of the pre-fix code, which is still reachable in this repository:

```
git show 37179b9c17^:src/core/AutomationClip.cpp   (EXIT 0, saved: logs/prefix-AutomationClip.cpp)
  140  bool AutomationClip::addObject( AutomatableModel * _obj, bool _search_dup )
  147      ~TellSong() { if( added ) { ... song->noteAutomationGrowth( 0, 1 ); } }
  149      QMutexLocker m(&m_clipMutex);          <-- no engine change guard anywhere in the function
  163      m_objects.push_back(_obj);             <-- publication, guarded only by the clip mutex
```

`removeObject()` in the same revision *did* take the guard (`engine->requestChangesGuard()` at
line 181 of that revision), which is why the finding says `addObject()` "does not first acquire"
it: the two changed the same list, with only one of them excluded from the render.

## Why the reported order cannot happen on this branch

| What makes the order atomic | Where |
|---|---|
| The engine change guard is acquired **first**, before the clip mutex and before any mutation | `src/core/AutomationClip.cpp:192-193` (`AudioEngine* const engine = Engine::audioEngine(); const auto changes = targetChangeGuard( engine );`), clip mutex at `:201` |
| `targetChangeGuard()` is the engine's own change guard (test builds route it through the probe-carrying constructor) | `src/core/AutomationClip.cpp:107-115` |
| The growth object is declared **before** the clip locker, so at scope exit the clip mutex is released first, then `noteAutomationGrowth(0, 1)` runs at `:199`, and only then is the guard (`:193`) destroyed | `src/core/AutomationClip.cpp:194-201` |
| The mutation/publication itself | `src/core/AutomationClip.cpp:215-216` (`m_objects.push_back(_obj); publishLiveTarget();`) |
| `noteAutomationGrowth` grows the scratch on the control thread as soon as the bound passes the reserve | `src/core/Song.cpp:967-975` |
| The growth takes the same engine change lock (recursively on the calling thread) and reserves `2 * need` | `src/core/Song.cpp:977-1000` |
| The render period holds that same lock for the whole period | `src/core/AudioEngine.cpp:1223-1226` (`renderNextPeriod()`, `const auto lock = std::lock_guard{m_changeMutex};`) |
| The change guard is that mutex, and it is recursive | `src/core/AudioEngine.cpp:1992-2005` (`requestChangeInModel()`), `include/AudioEngine.h:994` (`std::recursive_mutex m_changeMutex;`) |
| The contract the growth relies on ("reserves 2x under the engine change lock") | `include/Song.h:407-421` |

So the sequence on this branch is: *acquire the render's lock -> mutate and publish -> grow the
scratch (still under the lock) -> release the lock*. A render period can only begin after the
release, at which point the scratch already has room for the new target (or the fast path at
`src/core/Song.cpp:971` proved it had). The destructor order is the load-bearing part and is
already documented at `src/core/AutomationClip.cpp:194`.

## The commit that closed it (already on this branch)

```
git log --oneline -12 -- src/core/AutomationClip.cpp      (EXIT 0)
  37179b9c17 fix(cluster new-p14-414-port): connect automation targets under the render-exclusion guard
```

That commit gave `addObject()` the guard `removeObject()` already had, routed both target-list
changes through `targetChangeGuard()`, and added the deterministic regression
`AutomationClipDisconnectTest::addObjectWaitsForRenderPublication`
(`tests/src/gui/AutomationClipDisconnectTest.cpp:201`), which holds the render's own lock from the
test thread and asserts that the connecting thread's acquisition of the guard was **contended**
(reported at the acquisition through `include/AutomationClip.h:87-109`).

## Executed evidence (this session)

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-298.r1/logs/`.
`ctest` was run from `build/tests`.

| # | Exact command | Exit | Result |
|---|---|---|---|
| 1 | `cmake --build build --target AutomationClipDisconnectTest -j4` (log `build-1.log`) | 0 | built |
| 2 | `ctest -R '^AutomationClipDisconnectTest$' --output-on-failure` (log `test-1.log`) | 0 | baseline: 1/1 passed |
| 3 | `git show 37179b9c17 -- src/core/AutomationClip.cpp > .../logs/fix-new-p14-414-AutomationClip.patch` | 0 | product hunk captured |
| 4 | `git apply -R --check <patch>` | 0 | reverse applies cleanly |
| 5 | `git apply -R <patch>` | 0 | `git diff --stat`: 1 file changed, 1 insertion, 56 deletions |
| 6 | `cmake --build build --target AutomationClipDisconnectTest -j4` (log `build-2.log`) | 0 | built the reverted tree |
| 7 | `ctest -R '^AutomationClipDisconnectTest$' --output-on-failure` (log `test-2-red.log`) | **8** | **RED**: `addObjectWaitsForRenderPublication() 'reached' returned FALSE` (the connecting thread never reached the target change) |
| 8 | `git checkout -- src/core/AutomationClip.cpp` | 0 | fix restored; `git status --porcelain` empty |
| 9 | `cmake --build build --target AutomationClipDisconnectTest -j4` (log `build-3.log`) | 0 | built the restored tree |
| 10 | `ctest -R '^AutomationClipDisconnectTest$' --output-on-failure` (log `test-3-green.log`) | **0** | **GREEN**: 1/1 passed |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (log `gates-1.log`) | 0 | `RESULT: PASS` (8/8 gates) |
| 12 | `ctest -R Automation -j2 --output-on-failure` (log `test-4-family.log`) | 8 | 22 of the 23 family tests were "Not Run": their binaries were not built in this tree. The one built (`#522`, this finding's test) passed |
| 13 | `cmake --build build --target <the 20 missing family *Test targets> -j4` (log `build-4-family.log`) | 2 | every binary target built (`Built target ...`); the 2 comes from the last name in the list, `AutomationDocsAgree`, which is a ctest script test, not a CMake target (`No rule to make target 'AutomationDocsAgree'`) |
| 14 | `ctest -R Automation -j2 --output-on-failure` (log `test-5-family.log`) | **0** | 23/23 family tests passed, 0 failed |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-298` (log `submit-1.log`) | **0** | `RESULT: PASS - submit`: 5 PASS, 0 FAIL, 5 ASK items (answered in *Self-check*). `submit-final.log` is the same check re-run on the final commit |

The RED run in row 7 is not a timing failure: with the guard removed, `addObject()` no longer
reports the target change at all, so `reached` is false and the test fails on its own assertion
(`tests/src/gui/AutomationClipDisconnectTest.cpp:240`).

## Test matrix

| Path | How it is exercised | Evidence |
|---|---|---|
| Normal path: connect a target with the render idle | guard acquired uncontended, list mutated, scratch grown, guard released | rows 2/10: after the test releases the lock the connection completes (`published` true, one object in `objects()`), and the family tests in row 14 that load, save and load-back clips with targets |
| Failure path of the finding: connect while a render period holds the change lock | the connecting thread is held off at the guard; the seam reports the contention at the acquisition | rows 7 (RED) and 10 (GREEN) |
| Exhaustion: growth past the reserve | `noteAutomationGrowth` -> `ensureAutomationScratchCapacity` recounts and reserves 2x under the same lock; a render that still overflows holds its tick (new-p16-231) | code at `src/core/Song.cpp:967-1000`, `:925-931`; tests `AutomationRenderAllocationTest` / `AutomationScratchWorkTest` (row 14) |
| Reconfiguration: clone/copy of a clip with targets | copy constructor reports its targets with no clip mutex held (`src/core/AutomationClip.cpp:168-170`); a copy is not yet in a track, so it is not render-visible | `AutomationClipDisconnectTest` and the duplicate/paste path, row 14 |
| Audio thread | no allocation on the render path: the growth returns after moving the bounds when it runs on the render thread or inside a `RealtimeScope` (`src/core/Song.cpp:972-973`), and the read holds its tick instead | `src/core/Song.cpp:915-923`, `tests/src/core/AutomationRenderAllocationTest.cpp` |
| Supported platforms | no product change in this job; the code involved is `std::recursive_mutex`/`std::lock_guard` (C++17) and QMutex/QMutexLocker, no platform-specific API | build rows 1/6/9 (Linux, Qt 6 in this tree) |

## Self-check

1. *The regression test FAILS with your product change reverted and PASSES with it (exit codes).*
   No product change was made in this job. Instead the already-landed product hunk was reverted
   (`git apply -R`, EXIT 0) and the existing regression re-run: **EXIT 8** (`test-2-red.log`), then
   restored (`git checkout --`, EXIT 0) and re-run: **EXIT 0** (`test-3-green.log`). The test was
   never modified or weakened.
2. *The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
   values it uses).*
   The assertion is on a report the seam makes **at the contended acquisition** on the acquiring
   thread (`include/AutomationClip.h:87-109`, `AudioEngine::requestChangeInModelForTest`,
   `src/core/AudioEngine.cpp:2017-2030`): the test thread holds `m_changeMutex` (the lock
   `renderNextPeriod()` holds), and the connecting thread reports `Holding` only if its acquisition
   really was contended. The 30 s window in `awaitBefore()`/`awaitContended()` is a deadlock guard,
   not the proof; a thread that never arrives fails the assertion.
3. *The fix is at the cause and complete: every caller and sibling of what you changed was checked
   and stays consistent.*
   Nothing was changed. The siblings of the target-list mutation were checked and are consistent
   with the guard: `removeObject()` takes the same guard (`src/core/AutomationClip.cpp:231-248`),
   `resolveAllIDs()` reaches the list only through `addObject()`, and the copy constructor reports
   its targets for a clip that is not yet track-visible (`src/core/AutomationClip.cpp:168-170`).
   Three observations outside this finding are listed under *Other findings*.
4. *No collateral damage: old projects and saved data still load as before, and any limit or check
   you added does not hit other callers that legitimately exceed it.*
   No product code, save format, undo record or control command changed in this job, so projects
   load and save byte-for-byte as before. The scratch reserve is a lower bound that only grows
   (`src/core/Song.cpp:967-1000`), so no caller is refused.
5. *If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it.*
   See the table in *Why the reported order cannot happen on this branch*: `AutomationClip.cpp:192-201`
   (guard first; growth in a destructor that runs before the guard's), `Song.cpp:967-1000` (growth
   under the same lock), `AudioEngine.cpp:1223-1226` and `include/AudioEngine.h:994` (the render
   holds that recursive mutex for a whole period). The fixing commit `37179b9c17` is an ancestor of
   this branch's HEAD.
6. *Sibling commands in the command files you changed ...* not applicable: no command file changed.

## Other findings

These are outside cluster new-p16-298 and were not changed here.

1. `Track::addClip()` pushes the clip into the track's list **before** it calls
   `noteAutomationGrowth(1, n)` (`src/core/Track.cpp:1114-1121`) and takes no guard of its own; some
   callers hold one (`Track::create` `src/core/Track.cpp:535`, `Track::restoreState`
   `src/core/Track.cpp:957`) and the `Clip` constructors that call it
   (`src/core/Clip.cpp:74`, `:131`) do not. That is the same shape as this finding for *clips*
   rather than *targets*; it is a separate finding, and fixing it here would widen this job.
2. `AutomationClip::clearObjects()` (`include/AutomationClip.h:406`) clears the target list and
   republishes the live target without the clip mutex or the engine change guard; its caller
   `loadSettings()` (`src/core/AutomationClip.cpp:1279`) holds the clip mutex but not the guard.
   It only shrinks the list, so no capacity question arises, but the `objects()` walk is worth a
   separate look.
3. The 23 family tests are not built by default in this build tree: a plain `ctest -R Automation`
   reports 22 of them as "Not Run" (exit 8). After building the 20 missing binary targets
   (`build-4-family.log`) all 23 passed (`test-5-family.log`).
