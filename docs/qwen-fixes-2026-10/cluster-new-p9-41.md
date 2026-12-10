FIXED

# Cluster new-p9-41: marker jump kept a pointer into the marker list across the seek

## The defect and its evidence

`marker.jump` took the marker to jump to as a raw pointer (`ProjectMarkers::find/next/previous`
return `&*it` into `QVector<Marker> m_markers`, [include/ProjectMarkers.h:66](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-41/include/ProjectMarkers.h:66), [src/core/ProjectMarkers.cpp:128](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-41/src/core/ProjectMarkers.cpp:128)), then dispatched `transport.seek` and only afterwards serialized the target. The seek is not a leaf: `Song::setPlayPos` reaches `Timeline::setTicks`, which emits `positionJumped` **synchronously** (and `positionChanged` after it) on the calling thread, [include/Timeline.h:54-61](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-41/include/Timeline.h:54). Any listener of that signal can edit the marker list, and a non-const edit of a shared `QVector` detaches it, so the pointer then names storage that no longer backs the list - stale data at best, freed storage when no undo copy holds it. The codebase already treats this exact hazard as real: `MarkerActions::advance` copies the crossed markers first, with the comment "an action may edit the markers themselves" ([src/core/MarkerActions.cpp:213-223](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-41/src/core/MarkerActions.cpp:213)). `jumpMarker` was the only handler in the file holding a `Marker*` across a call.

Confirmed this session: with the edit driven through the synchronous seek signal, the unfixed code replied `"Edited"` (the marker at the old address) instead of `"Chosen"` (the marker the jump chose).

## The fix

[src/core/ControlCommandsMarkers.cpp:204-219](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-41/src/core/ControlCommandsMarkers.cpp:204): copy the chosen marker by value before invoking the seek:

```cpp
const Marker target = *found;
const ControlResult sought = ControlRegistry::instance()->invoke(QStringLiteral("transport.seek"), {{QStringLiteral("ticks"), target.tick}});
if (!sought.ok) { return sought; }
return ControlResult::success(markerJson(target));
```

One line of state, no behaviour outside the bug: the reply still has the same shape and the seek still runs. Nothing was added to the audio thread (this is a control command on the command/UI thread; the copy is two `QString`s there).

## Regression test

[tests/src/core/ProjectMarkersTest.cpp:441-485](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-41/tests/src/core/ProjectMarkersTest.cpp:441), `jumpReportsTheMarkerItChoseWhenSeekingEditsTheList()`.

It adds a marker directly (`ProjectMarkers::add`, so no undo step holds a copy of the vector alive), connects to the `Timeline::positionJumped` signal of the `None` and `Song` timelines - the signal the seek emits synchronously - and on the first emission renames the marker to `"Edited"` through `ProjectMarkers::replace`. It then asserts the `marker.jump` reply is `"Chosen"` and that the stored marker is `"Edited"` (the edit stands).

Determinism: no wall-clock timing, sleeps or threads. The seam is the synchronous `positionJumped` emission; the injected value is the marker name; `QVERIFY2(edited, ...)` guarantees the edit was actually reached, so the test cannot pass by not exercising the path.

## Verification evidence

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-41.r1/logs`.

| Check | Exact command and working directory | Exit / result |
|---|---|---|
| Build before fix | `cmake --build build --target ProjectMarkersTest -j4` (cwd worktree; `build-3.log`) | EXIT=0 |
| Regression before fix | `ctest -R '^ProjectMarkersTest$' --output-on-failure` (cwd `build/tests`; `test-2.log`) | EXIT=8; 1 failed. `Actual ...: "Edited"`, `Expected ...: "Chosen"` |
| Build after fix | `cmake --build build --target ProjectMarkersTest -j4` (cwd worktree; `build-4.log`) | EXIT=0; rebuilt `ControlCommandsMarkers.cpp.o` and relinked |
| Regression after fix | `ctest -R '^ProjectMarkersTest$' --output-on-failure` (cwd `build/tests`; `test-3.log`) | EXIT=0; 1/1 passed |
| Reverse-patch proof | `git diff -- src/core/ControlCommandsMarkers.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` (cwd worktree) | EXIT=0 (both) |
| Build with fix reverted | `cmake --build build --target ProjectMarkersTest -j4` (cwd worktree; `build-6.log`) | EXIT=0 |
| Regression with fix reverted | `ctest -R '^ProjectMarkersTest$' --output-on-failure` (cwd `build/tests`; `test-6.log`) | EXIT=8; 1 failed. `Actual ...: "Edited"`, `Expected ...: "Chosen"` |
| Restore patch | `git apply .../logs/fix.patch` (cwd worktree) | EXIT=0 |
| Build after restore | `cmake --build build --target ProjectMarkersTest -j4` (cwd worktree; `build-7.log`) | EXIT=0 |
| Regression after restore | `ctest -R '^ProjectMarkersTest$' --output-on-failure` (cwd `build/tests`; `test-7.log`) | EXIT=0; 1/1 passed |
| Related test family | `ctest -R '^(ProjectMarkersTest|SessionPerformTest)$' --output-on-failure` (cwd `build/tests`; `test-5.log`) | EXIT=0; 2/2 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (cwd worktree; `gates-1.log`) | EXIT=0; all PASS |

`SessionPerformTest` had to be built first (`cmake --build build --target SessionPerformTest -j4`, `build-5.log`, EXIT=0); the earlier `test-4.log` "Not Run" was only the missing executable, not a failure.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted: `ctest -R '^ProjectMarkersTest$'` -> EXIT=8 (`test-6.log`, `Actual: "Edited"`, `Expected: "Chosen"`). Restored: same command -> EXIT=0 (`test-7.log`). The same failure was seen before the first fix (`test-2.log`, EXIT=8).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses the synchronous `Timeline::positionJumped` emission from the seek as its seam, injects the marker name `"Edited"` through `ProjectMarkers::replace`, and asserts the edit was reached (`QVERIFY2(edited, ...)`). No timer, sleep, thread or sanitizer is involved.
- **The fix is at the cause and complete.** Every sibling in the file was checked: `setMarker` already copies (`Marker changed = *found;`, `ControlCommandsMarkers.cpp:174`), `addMarker` serializes `find(id)` immediately after `add` with no dispatch between (`:129`), `removeMarker` works on the id (`:193-201`), `listJson` iterates (`:80`). `jumpMarker` was the only pointer held across a call. Callers of `marker.jump` (`MenuBarExtras.cpp:95-96`, `ArrangerRulerLanes.cpp:388`, `CommandLists.cpp:282`) are unchanged: the reply shape and the seek are the same. No header changed.
- **No collateral damage.** `ProjectMarkers` save/load code is untouched, so old projects load exactly as before; no limit or check was added. The only change is that the reply describes the marker chosen instead of whatever the list holds at that address after the seek. `ProjectMarkersTest` and `SessionPerformTest` both pass (`test-5.log`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED.
- **Sibling commands are consistent.** In `ControlCommandsMarkers.cpp`: `marker.add` serializes `find(id)` immediately after `add` with no dispatch between (`:129`); `marker.list` only iterates `markers()` (`:80`); `marker.remove` addresses by id (`:193-201`); `marker.set` already copies `Marker changed = *found` before editing and re-finds after `replace` (`:174`, `:185-188`); `marker.jump` is the fixed one. The `transport.*` commands were not changed: `marker.jump` only calls `transport.seek`, whose behaviour (move the play head, record one undo step) is untouched, and the other transport commands do not touch markers.

## Other findings

- `ProjectMarkers::changed` has a GUI listener (`ArrangerRulerLanes.cpp:139`), and the undo stack keeps copies of `QVector<Marker>`; any later non-const access can therefore detach and invalidate pointers into it. Other code that takes `find()/next()/previous()` pointers must not hold them across edits either - worth a narrow follow-up audit, not part of this unit.
- Fontconfig prints "No writable cache directories" noise into every test log; it is unrelated to this change.

## Files in the fix commit

- `src/core/ControlCommandsMarkers.cpp`
- `tests/src/core/ProjectMarkersTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p9-41.md`
