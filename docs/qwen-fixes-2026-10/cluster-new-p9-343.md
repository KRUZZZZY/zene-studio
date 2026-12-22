FIXED

# cluster new-p9-343: `HostTracker::find` exposes an unprotected pointer into a mutable hash

## Verdict: REAL (dead unsafe helper; no reachable caller in the tree as shipped)

Pre-fix code, seen this session:

- `include/OutOfProcessHosting.h:207` declared the private `ClientRecord* find(const QString&);`
  and `src/core/OutOfProcessHosting.cpp:210-214` defined it reading `m_records.find(client)`
  with **no `QMutexLocker`** and returning `&it.value()` - a pointer into the `QHash`.
- An fff search for `HostTracker::find` before the fix returned only that definition:
  `find` had **no caller anywhere** (member functions of the class, `RemotePlugin.cpp`,
  the `oop.*` control files and the tests all use the locking public API instead), and it
  was private, so no shipped binary path could take the pointer today. The finding's
  "one thread calls `find()` while another calls `noteStarted()`" therefore needed a
  future/internal call site to become reachable. I am not claiming a live crash.
- It was still real: the class's own contract is one `QMutex` serialising every access
  (`include/OutOfProcessHosting.h:164-167` pre-fix, and the realtime note at :51-56 that
  notifications and reads are application/control-thread), and every other access in the
  file takes the lock. `find` was the sole unlocked access and the sole pointer handed
  toward the hash - exactly the landmine the finding names: any internal caller using it
  outside the lock, or holding the pointer across an insert, races a possible QHash
  rehash and dangles. Removing it is the finding's own suggested fix, because the safe
  form already exists and is public: `record()` returns a copy under the mutex
  (pre-fix `src/core/OutOfProcessHosting.cpp:290-295`).

## Fix (`fix.patch` in the log folder: `include/OutOfProcessHosting.h`, `src/core/OutOfProcessHosting.cpp`)

- Deleted the `find` declaration (`include/OutOfProcessHosting.h`, private section) and
  its definition (`src/core/OutOfProcessHosting.cpp:210-214` pre-fix).
- Header class comment now states the invariant: reads hand out copies (`record` /
  `records`); no pointer or iterator into `m_records` leaves a locked section, so a later
  insert cannot invalidate anything a caller holds.
- Completeness check of every sibling: after the fix the only `m_records` accesses in
  `src/core/OutOfProcessHosting.cpp` are `noteStarted` (:213-214), `noteExited` (:226-227),
  `noteShutdown` (:245-246), `noteRestart` (:258-259), `refusedByCrashLoop` (:266-267),
  `record` (:286-288, returns `*it` by value), `records` (:293-296, appends copies),
  `resetCrashes` (:302-303) and `resetAll` (:311-312) - each immediately under
  `QMutexLocker lock(&m_mutex)`, and none returns a pointer/iterator out of the section.
  Callers checked with fff (`noteStarted`/`noteExited`/`noteShutdown` in
  `src/core/RemotePlugin.cpp:380,1058,1062`; `record`/`records`/`refusedByCrashLoop`/
  `resetCrashes` through the `oop.*` control files) - all already use the copy-returning
  API and are unchanged. A post-fix fff search for `HostTracker::find` matches only the
  new test's comments.
- No format, saved-data, undo, command or limit change; nothing new was added on any
  audio path (the tracker has no audio-thread callers, header :51-56). Local TSan does
  not run on this box (per the brief), so the race argument is by inspection: the only
  unlocked escape from the hash no longer exists, and every remaining access is locked.

## Regression tests (`tests/src/core/OutOfProcessHostTest.cpp`, existing registered binary)

- Test seam (test file only, the repo's established white-box shape - cf.
  `AudioBusPlayHandleQueueTest.cpp:58`): `#define private public` around the
  `OutOfProcessHosting.h` include at :67-73, used **only** in an unevaluated
  `std::void_t` detection trait (`HasPointerReturningFind`, :100-111) - never to call
  `find`. The trait compiles in both trees (substitution failure when the member is
  absent, `is_pointer_v` on the return type when present), so the same test binary
  fails before the fix and passes after it; it is stronger than a compile-time absence
  check because a future by-value `find` would also pass it.
- `hostTrackerExposesNoPointerIntoTheHash` (:305): asserts no pointer-returning `find`
  exists, that `record()` still returns `ClientRecord` by value, and that an unknown
  client reads as a default record (failure path).
- `recordReturnsAnIndependentCopy` (:320): snapshot taken, then the same client mutated
  and 128 further clients inserted (hash growth); the held copy is unchanged while the
  live record shows the new values (normal + exhaustion paths).
- `concurrentNotesAreCountedExactly` (:343, worker `hammerHostTracker` :115): four
  `std::thread` workers, fixed 100 iterations each against one shared and one owned
  client, joined before asserting exact counts (4x100 shared, 100 each owned).
  Deterministic: no sleeps, clocks, timeouts or timing assertions anywhere in the
  three cases; interleaving cannot change the asserted totals because the tracker's
  mutex counts them.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-343.r1/logs)

- RED (test written, product untouched): `cmake --build build --target OutOfProcessHostTest -j4 > build-2.log` EXIT=0
  (an earlier `build-1.log` EXIT=2 was my test's own compile error - a comma inside the
  template argument split the `QVERIFY2` macro invocation; fixed by parenthesing).
  `cd build/tests && ctest -R OutOfProcessHostTest --output-on-failure > test-1.log` EXIT=8 -
  13 passed, 1 failed, the failure being `hostTrackerExposesNoPointerIntoTheHash`
  ("'!HasPointerReturningFind<HostTracker>::value' returned FALSE"); the two new
  characterisation cases passed pre-fix, as expected.
- GREEN (fix applied): `cmake --build build --target zene OutOfProcessHostTest OutOfProcessHostClientLoopTest RemotePluginAudioPortsTest -j4 > build-3.log` EXIT=0
  (every includer of the changed header rebuilt: `lmmsobjs` incl.
  `OutOfProcessHosting.cpp`/`RemotePlugin.cpp`/the three `ControlCommandsOutOfProcess*`
  files, plus all three test binaries - see build-3.log).
  `ctest -R "OutOfProcessHostTest|OutOfProcessHostClientLoopTest|RemotePluginAudioPortsTest" --output-on-failure > test-2.log` EXIT=0, 100% tests passed out of 3.
- 4b proof: `git diff -- include/OutOfProcessHosting.h src/core/OutOfProcessHosting.cpp > fix.patch` EXIT=0;
  `git apply -R fix.patch` EXIT=0; rebuild `> build-4-red.log` EXIT=0;
  `ctest -R OutOfProcessHostTest --output-on-failure > test-3-red.log` EXIT=8 (same single
  trait failure, 13 passed / 1 failed);
  `git apply fix.patch` EXIT=0; rebuild (`zene OutOfProcessHostTest`) `> build-5-green.log` EXIT=0;
  `ctest -R OutOfProcessHostTest --output-on-failure > test-4-green.log` EXIT=0, 100% passed.
  A fresh `git diff` of the product files afterwards is byte-identical to `fix.patch` (diff EXIT=0).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log` EXIT=0 - RESULT: PASS (8/8; complexity and file-length report "no new item in your files").

## Self-check

- Red/green: the regression test FAILS with the product change reverted and PASSES with
  it - initial RED `test-1.log` EXIT=8, 4b RED `test-3-red.log` EXIT=8, GREEN
  `test-2.log` and `test-4-green.log` EXIT=0, all from the commands above.
- Deterministic: no wall-clock timing, sleeps or asserted races. The discriminating case
  is an unevaluated type trait (the `#define private public` seam at
  `OutOfProcessHostTest.cpp:67-73` only names the member); the concurrency case asserts
  exact mutex-counted totals after joining fixed-count workers, an outcome no
  interleaving can change.
- Complete: every caller and sibling was checked - no caller of the deleted `find`
  existed, every other `m_records` access is under `QMutexLocker` (post-fix line list in
  "Fix" above, each verified by reading `src/core/OutOfProcessHosting.cpp:210-319`), and
  every public caller (`RemotePlugin.cpp:380,1058,1062` and the `oop.*` control files)
  already uses the copy-returning API, unchanged.
- No collateral damage: the change only deletes a dead private helper and adds a comment;
  project/save formats, the crash-loop bound, `resetCrashes` semantics and the `oop.*`
  surface are untouched, and the full pre-existing `OutOfProcessHostTest` /
  `OutOfProcessHostClientLoopTest` / `RemotePluginAudioPortsTest` family passes
  (`test-2.log` EXIT=0). No limit or check was added.
- ALREADY-FIXED / FALSE-POSITIVE evidence: n/a - verdict is FIXED (REAL, in the qualified
  sense stated: private, caller-less, but the one access breaking the class's
  mutex-and-copies invariant). The pre-fix code is at
  `include/OutOfProcessHosting.h:207` and `src/core/OutOfProcessHosting.cpp:210-214`;
  the intended contract is the header's mutex/threading note (pre-fix :51-56, :164-167).
- Realtime/undo/commands: nothing added on the audio thread, no new command (the
  ControlCommandsSnapshot canary is untouched), no undo involvement; the deletion removes
  code from a control/application-thread-only tracker.

## Other findings

- None. (`resetCrashes` uses `QHash::find` at post-fix `OutOfProcessHosting.cpp:303`, but
  under the lock and without letting the iterator escape, so it is not the same pattern.)
