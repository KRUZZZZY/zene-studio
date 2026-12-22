FIXED

# Cluster new-p9-490: visibility updates write under a read lock

Verdict: **REAL, fixed.** `TrackContainer::applyVisibilitySet()` and
`TrackContainer::showAllTracks()` wrote `Track::m_visible` for every track while
holding `m_tracksMutex` for reading (`src/core/TrackContainerFolders.cpp` at base
`:223-231` and `:244-250`; `Track::setVisible` is the plain store to `m_visible`
at `include/Track.h:383-386`). Two readers could hold that lock at once, so two
concurrent visibility updates could interleave their flag writes.

## The fix

- `src/core/TrackContainerFolders.cpp:241` and `:266` — both named functions now
  take `QWriteLocker locker(&m_tracksMutex)` for the whole flag loop, and the
  `m_activeVisibilitySet` assignment moved inside the same lock so flags + active
  name stay one action. `setModified()`/`visibilityChanged()` still fire after
  the lock is released.
- Siblings writing/reading the same flags, checked and made consistent:
  - `src/core/TrackContainerFolders.cpp:283` `setTrackVisibleById()` (write lock)
    now backs `showTrack()` in `src/core/ControlCommandsTrackLooks.cpp:82`
    (`track.set_visible` and its undo/redo), which previously did an unlocked
    lookup-then-write.
  - `src/core/TrackContainerFolders.cpp:299` `restoreVisibleFlags()` (write lock)
    now backs both undo lambdas in
    `src/core/ControlCommandsTrackFolderSets.cpp:217` and `:262`, which previously
    wrote flags with no lock at all (and set the active name separately).
  - `src/core/TrackContainerFolders.cpp:319` `visibleFlags()` (read lock) now
    backs `captureVisibleFlags()` (`ControlCommandsTrackFolderSets.cpp:68`),
    which previously iterated `song->tracks()` unlocked.
  - Declarations at `include/TrackContainer.h:177,183,187` (header + definition
    changed together; `zene` and every test target rebuilt).
- No other `Track::setVisible` callers exist in product code (searched
  `src/gui/`: none; the remaining callers are the four above plus tests).
  `Track::loadTrack` assigns `m_visible` during load, single-threaded as before,
  untouched.

Test seam (LMMS_TESTING only, absent from shipping builds), following the
`noteStartHook()` / `seqMutexForTesting()` precedents:
`TrackContainer::setVisibilityLockProbeForTest()` + `tracksMutexForTest()`
(`include/TrackContainer.h:189-202`, defined `src/core/TrackContainerFolders.cpp:48-60`).
The probe runs inside the mutator's lock; from a second thread it calls
`tryLockForRead()`, which is admitted under a read lock and refused under a
write lock.

## Regression tests (`tests/src/core/TrackFolderTest.cpp`)

- `visibilityApplyHoldsTheWriteLock()` (`:1659`) — probe during
  `applyVisibilitySet`; also pins the failure path (unknown set returns false,
  unchanged) and the shown/hidden counts + resulting flags.
- `visibilityShowAllHoldsTheWriteLock()` — probe during `showAllTracks`.
- `visibilitySiblingsHoldTheWriteLock()` — probe during the undo restore of an
  apply (via `control.undo`) and during `track.set_visible`.

Deterministic: the probe is invoked at a fixed point inside the lock, the probe
thread signals only by finishing (joined), and the assertion reads state written
before the join. No sleeps, no wall-clock timeouts, no racing threads. Local
TSan does not run on this box; the lock-kind argument is by Qt semantics
(`QReadWriteLock::tryLockForRead` fails while a writer holds the lock).

## Commands run (logs in .../new-p9-490.r1/logs)

RED (seam + helpers present, named functions still on the read lock):
- `cmake --build build -j4 --target TrackFolderTest` → build-9.log **EXIT=0**
- `ctest -R '^TrackFolderTest$' --output-on-failure` (from build/tests) →
  test-7.log **EXIT=8** — exactly the two new slots fail
  ("applyVisibilitySet wrote the visible flags under a read lock",
  "showAllTracks wrote the visible flags under a read lock"); siblings slot and
  all 46 pre-existing slots pass.

GREEN:
- `cmake --build build -j4 --target TrackFolderTest` → build-10.log **EXIT=0**
- `ctest -R '^TrackFolderTest$' --output-on-failure` → test-8.log **EXIT=0**

4b whole-patch revert (the brief's literal commands):
- `git diff -- include/TrackContainer.h src/core/TrackContainerFolders.cpp src/core/ControlCommandsTrackFolderSets.cpp src/core/ControlCommandsTrackLooks.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` → **EXIT=0**
- rebuild → build-11.log **EXIT=2** (compile fails: reverting also removes the
  seam the test needs, so this is not the meaningful red — same caveat recorded
  by cluster new-p15-260-port)
- `git apply .../logs/fix.patch` → **EXIT=0**; rebuild → build-12.log **EXIT=0**

4b lock-only revert (QWriteLocker→QReadLocker in just the two named functions):
- rebuild → build-13.log **EXIT=0**
- `ctest -R '^TrackFolderTest$' --output-on-failure` → test-9.log **EXIT=8**
  (the same two slots fail; everything else passes)
- write lock restored; `cmake --build build -j4 --target TrackFolderTest zene`
  → build-14.log **EXIT=0**; `ctest -R '^TrackFolderTest$'` → test-10.log **EXIT=0**

Related collateral:
- `cmake --build build -j4 --target AutomationLaneChildGuiTest` → build-15.log **EXIT=0**
- `ctest -R '^AutomationLaneChildGuiTest$' --output-on-failure` → test-11.log **EXIT=0**
  (drives `track.set_visible` through the changed `showTrack` path)

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  → gates-3.log **EXIT=0**, RESULT: PASS (all 8 gates; complexity and
  file-length PASS — no new item).

Registration: `include/TrackContainer.h` and `tests/src/core/TrackFolderTest.cpp`
lines appended to `tests/upstream-modifications.txt:6552-6553` (file still ends
with a newline). `src/core/TrackContainerFolders.cpp`,
`src/core/ControlCommandsTrackFolderSets.cpp` and
`src/core/ControlCommandsTrackLooks.cpp` are fork-NEW
(`tests/fork-sources.txt`), already registered — no list change needed there.

## Self-check

- **The regression FAILS with the product change reverted and PASSES with it.**
  Lock-only revert: test-9.log EXIT=8 (two slots fail) vs test-10.log EXIT=0.
  Whole-patch revert: build-11.log EXIT=2 (seam gone, see above); reapplied
  EXIT=0 (build-12.log).
- **The test is deterministic.** The LMMS_TESTING probe seam runs inside each
  mutator's lock; a second thread's `tryLockForRead` plus a thread join is the
  only synchronisation. No timestamps, sleeps or timing races anywhere in the
  three slots.
- **The fix is at the cause and complete.** The named functions, the undo
  restores, the single-track setter and the flag snapshot all take the tracks
  lock at the right strength now; every caller was checked (control commands,
  undo/redo lambdas, GUI — none write the flag directly). Nothing outside the
  visibility setters changed shape.
- **No collateral damage.** No save/load, schema or command changes (no command
  added — ControlCommandsSnapshot untouched), no new limits, no behaviour change
  outside lock strength and the flags+active-name atomicity. The pre-existing
  TrackFolderTest save/reopen and legacy-project slots pass unchanged
  (test-7/8/10.log), as does AutomationLaneChildGuiTest (test-11.log).
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED.
- **Realtime/undo:** the write lock is taken on the control thread in code that
  already took the read lock there; nothing was added to any audio-thread path.
  Undo stays one recorded step per command — the helpers replace the in-lambda
  loops without touching `addUndoStep` structure.

## Other findings

- A prior attempt at this cluster left logs in this run folder
  (build-1..8, test-1..6, submit-1.log): its `test-6-related.log` shows
  ControlSuccessPathsTest failing on environment paths (could not write under
  `~/Documents/Zene Studio/...`, `mkpath` failures) — unrelated to visibility
  code and not reproduced here; its submit check failed only for want of a
  commit/report. The worktree had been reset clean, so the fix was reimplemented
  and re-verified this session; log numbering continues from build-9/test-7.
- `track.set_visible`'s before-value read (`ControlCommandsTrackLooks.cpp:152`)
  still reads `isVisible()` without the lock. It is a single control-thread read
  whose result is a snapshot for the undo step; left as is to keep the change
  scoped to writers.
