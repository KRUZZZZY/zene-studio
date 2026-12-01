FALSE-POSITIVE

# cluster new-p23-29: `track.visibility_set_apply` redo does not emit `visibilityChanged`

Finding: `src/core/ControlCommandsTrackFolderSets.cpp` (historical 205-209), "the redo lambda calls
`song->applyVisibilitySet` but never emits `song->visibilityChanged()`, unlike the undo lambda", so a redo
allegedly leaves the track list stale. Claimed difficulty: easy, confidence: medium.

Verdict: FALSE-POSITIVE. The redo does not emit **in the lambda** because the function it calls emits for it:
`TrackContainer::applyVisibilitySet` ends with `emit visibilityChanged();` after every flag and the active name
are written. Nothing is stale after a redo.

## Evidence (read this session)

- `src/core/TrackContainerFolders.cpp:217-238` - `TrackContainer::applyVisibilitySet(const QString&, int*, int*)`
  writes every track's flag, sets `m_activeVisibilitySet`, then `emit visibilityChanged();` at
  **`src/core/TrackContainerFolders.cpp:236`** and returns true. The emit is unconditional on success and
  after `m_tracksMutex.unlock()` (`:231`), so it is not held under the container lock.
- `src/core/ControlCommandsTrackFolderSets.cpp:230-235` - the redo lambda's whole body is
  `song->applyVisibilitySet(name, &shown, &hidden);` (`:234`), with `song` being the `Song*` returned by
  `Engine::getSong()`, i.e. the same `TrackContainer` object the views listen to. `Song` does not shadow
  `applyVisibilitySet` (`include/TrackContainer.h:158` is its only declaration), so the call lands in the
  emitting function.
- `src/gui/editors/TrackContainerView.cpp:156` - `connect(m_tc, &TrackContainer::visibilityChanged, this,
  &TrackContainerView::realignTracks, Qt::QueuedConnection);` - that one signal is the whole refresh path the
  finding says is missing.
- The asymmetry with the undo lambda is deliberate: the undo writes the flags itself with
  `Track::setVisible`, which is a plain inline assignment (`include/Track.h:378-381`) that emits nothing, so
  `src/core/ControlCommandsTrackFolderSets.cpp:229` emits by hand. The redo delegates to a function that emits;
  a second emit there would queue `realignTracks` twice for one redo.
- `git blame -L 215,240 src/core/TrackContainerFolders.cpp` attributes `:236` to `ee26f23c3e` (2026-09-30),
  whose message states "TrackContainer emits visibilityChanged (apply, show-all, both undos) and the view
  re-lays out on it". The notification shipped with the feature; it is not missing on this branch.

The same shape was already settled for the sibling command: `TrackFolderTest::showAllRedoEmitsVisibilityChanged`
(`tests/src/core/TrackFolderTest.cpp:1558`) proves show-all's redo notifies through `showAllTracks`
(clusters new-p20-18 / new-p23-30, `tests/upstream-modifications.txt:5378`).

## Regression test added

`tests/src/core/TrackFolderTest.cpp:1520` - `TrackFolderTest::applyRedoEmitsVisibilityChanged` (plus one tiny
helper, `invokeCommand` at `:1618`). It drives the real commands through `ControlRegistry`: `track.visibility_set_save`,
`track.visibility_set_apply`, `control.undo`, then clears a `QSignalSpy` on
`TrackContainer::visibilityChanged` and runs `control.redo`. It asserts the redo emits **exactly one** signal and
leaves the applied state in force (member visible, non-member hidden, active name = the set), and that the undo
restored every captured flag and the previous active name.

Because the behaviour is already correct, the test passes on the unmodified product tree - that is the point of
the verdict. To show it can catch the defect the finding describes, the callee's emit was removed for one run
(the patch is saved at `logs/sensitivity-emit-removed.patch`, `git apply --check` against the committed tip
exits 0), and the test then failed on exactly the redo count.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-29.r1/logs)

| # | Command | Log | EXIT |
|---|---------|-----|------|
| 1 | `cmake --build build --target TrackFolderTest -j4` (first draft of the test) | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R TrackFolderTest --output-on-failure` | `test-1.log` | 8 |
| 3 | `cmake --build build --target TrackFolderTest -j4` (test asserts the prior active name) | `build-2.log` | 0 |
| 4 | `cd build/tests && ctest -R TrackFolderTest --output-on-failure` | `test-2.log` | 0 |
| 5 | `cmake --build build --target TrackFolderTest -j4` (test split for CCN, helper added) | `build-3.log` | 0 |
| 6 | `cd build/tests && ctest -R TrackFolderTest --output-on-failure` | `test-3.log` | 0 |
| 7 | `git diff -- src/core/TrackContainerFolders.cpp > logs/sensitivity-emit-removed.patch` | `sensitivity-emit-removed.patch` | 0 |
| 8 | `cmake --build build --target TrackFolderTest -j4` (emit removed) | `build-4-emit-removed.log` | 0 |
| 9 | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure` (emit removed) | `test-4-sensitivity-red.log` | **8** |
| 10 | `git apply -R logs/sensitivity-emit-removed.patch` (restores line 236) | - | 0 |
| 11 | `cmake --build build --target TrackFolderTest -j4` | `build-5-emit-restored.log` | 0 |
| 12 | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure` | `test-5-sensitivity-green.log` | 0 |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-2.log` | 0 |
| 14 | `cmake --build build --target TrackFolderTest -j4` (strengthened variant) | `build-6-three-transitions.log` | 0 |
| 15 | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure` (strengthened variant) | `test-6-three-transitions.log` | 0 |
| 16 | `git apply logs/sensitivity-emit-removed.patch` + build + test (strengthened variant) | `build-7-red.log`, `test-7-red.log` | 0, **8** |
| 17 | revert the strengthened variant, `git apply -R` the emit, build + test | `build-9-final.log`, `test-9-final.log` | 0, 0 |
| 18 | `git apply logs/sensitivity-emit-removed.patch` + build + test (final tree) | `build-10-red-final.log`, `test-10-red-final.log` | 0, **8** |
| 19 | `git apply -R logs/sensitivity-emit-removed.patch` (restore, `RESTORE_EXIT=0`) + build + test | `build-11-green-final.log`, `test-11-green-final.log` | 0, 0 |

Run 2 failed on my own first draft: I asserted `song->activeVisibilitySet().isEmpty()` after the undo, but an
earlier test in the class leaves `active="Shown"` behind, so the undo correctly restored that name instead. The
test now captures `priorActive` and compares against it; no assertion was loosened beyond dropping that wrong
assumption. The failure line was `tests/src/core/TrackFolderTest.cpp(1541)`.

The strengthened variant (rows 14-16) added counts for the apply and the undo as well. Its red run failed on the
**apply** count first, because the removed emit is shared by every caller of `applyVisibilitySet`, so it could not
show that the redo assertion is the one that catches this finding. It was reverted, the registration line was
corrected to claim only the redo, and the final tree is the redo-only version proven in rows 17-19.

Row 18, the sensitivity run against the final test, fails as:

```
FAIL!  : TrackFolderTest::applyRedoEmitsVisibilityChanged() Compared values are not the same
   Actual   (visibilitySpy.count()): 0
   Expected (1)                    : 1
   Loc: [../../tests/src/core/TrackFolderTest.cpp(1549)]
```

`tests/src/core/TrackFolderTest.cpp:1549` is the redo's `QCOMPARE(visibilitySpy.count(), 1)`, and the file has no
other `QCOMPARE`, so the failure is the redo assertion. ctest's summary for that run is
`0% tests passed, 1 tests failed out of 1` / `EXIT=8`. Row 19 is `100% tests passed out of 1` / `EXIT=0`, and
`git status --short` then shows only `tests/src/core/TrackFolderTest.cpp` and
`tests/upstream-modifications.txt` modified - `src/core/TrackContainerFolders.cpp` is byte-identical to the
branch tip.

`gate-2.log` (saved unpiped with `echo EXIT=$?`):

```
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

## Test matrix

- **Normal path** - save a set, apply it, undo, redo: the test asserts the redo emits exactly one
  `visibilityChanged` and that the applied flags and active name are in force (rows 4, 6, 17 and 19, EXIT 0).
- **Failure path** - a redo whose set no longer exists: `applyVisibilitySet` returns false before touching any
  flag (`src/core/TrackContainerFolders.cpp:219-220`), so nothing changes and no notification is owed; the test
  does not exercise it because no state can go stale. Removing a set (`removeVisibilitySet`) does not touch the
  visible flags either.
- **Exhaustion** - no queue, buffer or count is involved: the redo emits one signal per invocation, which the
  test pins with `QCOMPARE(..., 1)` so a double emit also fails. No cap or limit is added or relaxed.
- **Reconfiguration** - the test creates its own two tracks and its own named set and removes both again, so it
  does not depend on the sets other tests in the class leave behind (that defect in my first draft is listed
  above).
- **Audio-thread constraints** - no product file changes; nothing added here runs on the render path. The emit
  under discussion is `TrackContainer::applyVisibilitySet`, called from command handlers and the Views menu on
  the control/UI thread, as before.
- **Supported platforms** - `QSignalSpy` and the command registry are Qt 5.15/6 and MSVC/macOS portable; no new
  Qt-6-only API, no POSIX-only path, no `windows.h` name.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** There is no
  product change to revert: the verdict is FALSE-POSITIVE. The equivalent experiment was run against the defect
  the finding describes - the callee's emit removed for one run - and the test failed on its redo assertion
  (`test-10-red-final.log`, `visibilitySpy.count()` 0 vs 1, `TrackFolderTest.cpp(1549)`, EXIT=8); with line 236
  restored it passes (`test-11-green-final.log`, EXIT=0). See the table rows 17-19.
- **The test is deterministic: no wall-clock timing, sleeps or races.** `control.undo` and `control.redo` are
  invoked synchronously from the test thread, and `visibilityChanged` is connected with the default
  `Qt::AutoConnection`, which is a direct call in-thread, so the `QSignalSpy` sees every emission before the
  invoke returns. No `QTest::qWait`, `processEvents`, timer, thread or file is used.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked.** No product
  code is changed. Every caller of `applyVisibilitySet` was read: the command handler at
  `src/core/ControlCommandsTrackFolderSets.cpp:234` (redo), the handler's own first apply at `:238`, and the
  tests. Its siblings in the same file - `showAllTracks` (`:241-254`, emits at `:254`) and
  `removeVisibilitySet`/`saveVisibilitySet` (definition-only, they change no visible flag) - are consistent: the
  two functions that change flags emit, the two that do not, do not. `track.visibility_show_all` already has its
  redo-signal test.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers.** The only changes are a new test method, one assertion helper, and an entry in
  `tests/upstream-modifications.txt`; no serialisation, no command, no schema, no snapshot, no GUI code. Saved
  projects carry the same `<visibilityset>` data as before (`tests/src/core/TrackFolderTest.cpp` round-trip tests
  still pass in the same run).
- **If your verdict is FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
  `src/core/TrackContainerFolders.cpp:236` (`emit visibilityChanged();` in `applyVisibilitySet`) reached by the
  redo lambda at `src/core/ControlCommandsTrackFolderSets.cpp:234`; consumed at
  `src/gui/editors/TrackContainerView.cpp:156`. The blame of `:236` is `ee26f23c3e`, the commit that introduced
  the feature and states that "TrackContainer emits visibilityChanged (apply, show-all, both undos)".

## Other findings

- `TrackFolderTest::showAllReportsAnInverseThatRestoresEveryFlag` leaves `activeVisibilitySet()` pointing at the
  set `Shown` after `removeAll(name)`: the recorded inverse restores the active name, but the set itself is never
  removed and the tracks are deleted. It is test hygiene, not product behaviour, so it is left alone here; the
  next test that assumed an empty active name (my first draft) is the thing it tripped.
