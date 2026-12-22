FIXED

new-p15-272: FIXED

Decision: REAL, now fixed. On the base commit (8e48d6bd3) `src/core/AutomationClip.cpp:144` copied the source's
target list in the member initializer (`m_objects( _clip_to_copy.m_objects )`), while the source's clip mutex was
first taken in the constructor body at `src/core/AutomationClip.cpp:157` — member initializers run before the first
body statement, so the vector was copied with `m_clipMutex` free. The writers of that vector take the mutex:
`addObject()` at `src/core/AutomationClip.cpp:215` (`m_objects.push_back`) and `removeObject()` at `:244`
(`m_objects.erase`), both under `QMutexLocker m(&m_clipMutex)`. A clone that ran while another thread connected or
disconnected a target read the vector while `push_back` could reallocate and free the buffer it was reading, or
while `erase` moved the elements it was copying. `long`-form evidence: the failing assertion in
`logs/test-1.log` (the copy reached its target-list read with the source's mutex free).

Fix: the copy constructor's target-list read is now `AutomationClip::targetListForCopy()`
(`src/core/AutomationClip.cpp:147`), which takes `QMutexLocker m( &source.m_clipMutex )` before copying
`source.m_objects` and is used from the initializer at `src/core/AutomationClip.cpp:161`. The copy also publishes
its own live target from the list it took (`src/core/AutomationClip.cpp:188`, `publishLiveTarget()`), instead of
reading the source's atomic afterwards, so the class invariant "`liveTarget()` is the first target of
`m_objects`" also holds for a copy taken during a concurrent change. Nothing else in the constructor changed: the
time-map copy, the node `setClip(this)` retargeting, the growth report to the song (still sent after the lock is
released) and the id allocation are as before. The mutex is recursive, so the body's existing locked block still
enters as its owner.

Test matrix (all rows exercised by `AutomationRenderLockTest`, logs `test-4.log` / `test-5.log`):

| Path | Test | What it proves |
| --- | --- | --- |
| Normal | `theCopyReadsItsTargetsUnderTheSourceLock` | a clone of a one-target clip carries that target (`objectsSnapshot()`), and its `liveTarget()` is one of its own targets |
| Failure (the bug) | same case | the probe fires once, on the copying thread, naming the source clip; a second thread's `tryLock` at that instant must fail — it succeeds without the fix |
| Reconfiguration | `theCopyCarriesTheTargetsItTookUnderTheLock` | after `removeObject(first)` the clone carries only `second` and its `liveTarget()` is `second`, not the removed target |
| Exhaustion (empty) | same case | a clip with no targets clones to no targets and `liveTarget() == nullptr` |
| Audio thread | whole family | the copy constructor is reached only from control-thread callers (`src/core/ArrangementEdits.cpp:76`, `src/core/ControlCommandsClip.cpp:494`, `src/core/ControlCommandsClipArrange.cpp:80`, `src/gui/clips/ClipView.cpp:1628`); no render path calls `clone()`. The render thread's own hold on this mutex is `RenderLock` (public, `tryLock`, never waits; `include/AutomationClip.h:135`) and is unchanged — `AutomationRenderLockTest`'s five render-wait cases still pass |
| Platform | build | configured C++20 / Qt 6.12 Linux build only; the seam is behind `LMMS_TESTING` (`tests/CMakeLists.txt:13` compiles `lmmsobjs` with it, `:2944` the test targets) and compiles out of a product build. The fix is plain `QMutexLocker` + `std::vector` copy, no platform branch, no Qt-6-only API. No other platform builder was available here |

Determinism: the seam `AutomationClip::setCopyTargetsProbeForTest` (`include/AutomationClip.h:158`) fires inside the
protected read. Its handler asks a second thread to `tryLock` the source's mutex through the public
`AutomationClip::RenderLock` and joins it, so the answer arrives before the copy continues: it is a handshake, not
a race, and it depends only on who owns the mutex at that instant. `QRecursiveMutex::tryLock`'s default
`QDeadlineTimer` is already expired, so that attempt cannot wait (Qt 6 docs, `qrecursivemutex.html#tryLock` and
`qdeadlinetimer.html#QDeadlineTimer`). No sleep, no wall clock, no timeout in the new code — the file's older
10 s escape hatch is not used by these cases.

RED / GREEN / reverse-patch proof (commands and exit codes copied from the logs):

- RED (test first, seam in place, defect present): `cmake --build build --target zene AutomationRenderLockTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-272.r1/logs/build-1.log 2>&1; result=$?; echo EXIT=$result >> .../build-1.log; echo EXIT=$result` — EXIT=0. From `build/tests`: `ctest -R '^AutomationRenderLockTest$' --output-on-failure > .../test-1.log 2>&1; result=$?; echo EXIT=$result >> .../test-1.log; echo EXIT=$result` — EXIT=8, `FAIL! : theCopyReadsItsTargetsUnderTheSourceLock '!report.secondThreadTookTheLock' returned FALSE`, 8 passed / 1 failed.
- GREEN: `cmake --build ... > .../build-2.log` — EXIT=0; `ctest ... > .../test-2.log` — EXIT=0.
- 4b RED (the product change reversed, the seam kept — commit 7acdcedde0 carries the seam): `git diff -- src/core/AutomationClip.cpp include/AutomationClip.h > .../fix.patch && git apply -R .../fix.patch; echo REVERSE_EXIT=$?` — EXIT=0. `cmake --build ... > .../build-3.log` — EXIT=0; `ctest ... > .../test-3.log` — EXIT=8, the same assertion failed (the test builds and runs against the unfixed copy: the seam is committed separately, so the reverse patch reverts only the locker and the live-target publication).
- 4b GREEN: `git apply .../fix.patch; echo RESTORE_EXIT=$?` — EXIT=0. `cmake --build ... > .../build-4.log` — EXIT=0; `ctest ... > .../test-4.log` — EXIT=0; `100% tests passed out of 1`.
- Header rebuild (every test target that includes `include/AutomationClip.h`, 28 of them): `cmake --build build --target AutomationRenderLockTest AutomationScratchWorkTest AutomationRenderAllocationTest AutomationPreFirstValueTest AutomationLanesTest AutomationModesTest AutomationThinTest AutomationWriteToEndTest AutomationLaneChildrenTest ControlAutomationModesTest ControlAutomationScriptTest ControllerConversionTest EngineRenderBenchmarkTest HybridTrackInstrumentRoleTest InstrumentLatencyPdcTest MixerStripTest MixingRoutingTest NoteCurvesAcrossTest SampleAccurateAutomationTest UndoHistoryPersistenceTest W3EngineTest AuHostingTest AutomationClipDisconnectTest AutomationEditorEditingTest AutomationLaneChildGuiTest AutomationModeMenuTest LegacyVst2ProjectTest PanelShortcutsTest -j4 > .../build-5.log 2>&1` — EXIT=0 (one pre-existing `-Wunused-result` warning in `plugins/VstBase/VstPlugin.cpp:77`, untouched). From `build/tests`: `ctest -R '^(...same 28...)$' --output-on-failure > .../test-5.log 2>&1` — EXIT=0, `100% tests passed out of 28` (105 s).
- Command-path callers of `clone()` (split / duplicate of linked clips): `cmake --build build --target LinkedClipEditsTest LinkedClipGroupEditsTest ArrangingCatchUpTest ControlEditCommandsTest -j4 > .../build-6.log 2>&1` — EXIT=0; from `build/tests`: `ctest -R '^(LinkedClipEditsTest|LinkedClipGroupEditsTest|ArrangingCatchUpTest|ControlEditCommandsTest)$' --output-on-failure > .../test-6.log 2>&1` — EXIT=8, three of four passed and the only failure was `ArrangingCatchUpTest::newDocumentsCarryTheirTypesTemplate` with "the mastering template could not be written to /home/kruzzzzy/.cache/ArrangingCatchUpTest/document-templates/mastering.mpt". That is this session's read-only `$HOME/.cache` (`touch /home/kruzzzzy/.cache/.writetest` — `Read-only file system`), not the fix: the same target passes with a writable cache, `XDG_CACHE_HOME=$TMPDIR/cache-check-15272 ctest -R '^ArrangingCatchUpTest$' --output-on-failure > .../test-7.log 2>&1` — EXIT=0, `100% tests passed out of 1` (scratch removed afterwards).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-272 > .../gate-1.log 2>&1` — EXIT=0, `RESULT: PASS`: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS. No gate limit, baseline or test was changed.

Files: commit `7acdcedde0` (seam + test + ledger) — `include/AutomationClip.h`, `src/core/AutomationClip.cpp`, `tests/src/core/AutomationRenderLockTest.cpp`, `tests/upstream-modifications.txt`; the fix commit — `src/core/AutomationClip.cpp` and this report. No new test file, so `tests/fork-sources.txt`, `tests/all-sources.txt` and `tests/CMakeLists.txt` are unchanged (`tests/src/core/AutomationRenderLockTest.cpp` was already registered and listed).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** With the fix reversed
   (`git apply -R fix.patch`, EXIT=0) the rebuilt test failed: `test-3.log` EXIT=8 at
   `theCopyReadsItsTargetsUnderTheSourceLock` ("the copy constructor copied the target list with the source's clip
   mutex free"). Restored (`git apply fix.patch`, EXIT=0) and rebuilt: `test-4.log` EXIT=0. The earlier RED run
   (`test-1.log`, EXIT=8) is the same failure at the same line against the untouched copy constructor.
2. **The test is deterministic — no wall clock, no sleep, no race.** It uses one seam,
   `AutomationClip::setCopyTargetsProbeForTest` (`include/AutomationClip.h:158`), which reports the target-list read
   from inside the protected region; the probe handler runs a single `tryLock` on a second thread and joins it
   before returning, so the observed fact is "the source's mutex was held at the read". The `tryLock` cannot wait
   (default `QDeadlineTimer` is expired; Qt 6 docs). There is no `qWait`, no `std::this_thread::sleep`, no
   `wait_for`, and the case never depends on which thread runs first. The second case is sequential.
3. **The fix is at the cause and complete.** Callers of the copy constructor: `AutomationClip::clone()`
   (`include/AutomationClip.h:409`) is the only entry, reached from `src/core/ArrangementEdits.cpp:76`,
   `src/core/ControlCommandsClip.cpp:494`, `src/core/ControlCommandsClipArrange.cpp:80`,
   `src/gui/clips/ClipView.cpp:1628` and `tests/.../AutomationRenderAllocationTest.cpp:167` — all control thread,
   all keep working (`test-5.log`, 28/28). Siblings of the target-list read stay consistent: `objectsSnapshot()`
   (`src/core/AutomationClip.cpp:365`) and `firstObject()` / `hasObjects()` take the same mutex; `objects()` (`:349`)
   is the documented legacy reference whose consumers were fixed in cluster new-p16-299 (`src/core/AutomationLatency.cpp:285`),
   and it is not a copy. The copy's live target now comes from the copied list, keeping `publishLiveTarget()`'s
   invariant (`include/AutomationClip.h:495`). Two neighbouring unlocked accesses to the same state are recorded
   under Other findings rather than changed here, because they are outside this finding and would need their own
   regression (see item 3 of Other findings for why each is not the defect fixed here).
4. **No collateral damage.** No serialization, project schema, command id, undo step, limit or check was touched;
   the constructor still copies the same time map, retargets the same nodes, allocates its own clip id
   (`src/core/Clip.cpp:97`) and reports the same growth to the song after releasing the lock, so saved projects and
   old data load and render exactly as before. Nothing added can reject a caller: the only new code is one
   `QMutexLocker` in a path that already took that same recursive mutex later in the same constructor. The 28-target
   family run includes load/save and undo coverage (`UndoHistoryPersistenceTest`, `W3EngineTest`,
   `SampleAccurateAutomationTest`, `AutomationEditorEditingTest`) and passed.
5. **Realtime, undo, commands.** The copy constructor is control-thread only (callers above; the render thread
   reaches the clip through `RenderLock`, which never waits, and through the atomically published `liveTarget()`).
   Nothing new allocates, frees, locks, waits or logs on the audio thread: the added lock is taken by the cloning
   control thread, and the render thread's `tryLock` path was not touched. No control command was added and no undo
   behaviour changed (it is not in this diff).
6. **Verdict evidence.** Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE: the unlocked copy was present at the
   base commit (`src/core/AutomationClip.cpp:144` vs `:157`) and the RED runs above show it. The seam commit
   `7acdcedde0` holds the reproducing state.

## Other findings

1. `include/AutomationClip.h:414` — `clearObjects()` clears `m_objects` and republishes the live target without
   taking `m_clipMutex`, so it mutates the same vector that `addObject()`/`removeObject()` and the render read
   change under the lock. Callers: `AutomationClip::loadSettings` (`src/core/AutomationClip.cpp:1279`) and
   `InlineAutomation`'s copy of a fresh clone (`include/InlineAutomation.h:49`, where the clip is not shared yet).
   Not changed here: it is not the copy constructor, and closing it needs its own decision about load-time locking
   plus its own regression.
2. `src/gui/clips/AutomationClipView.cpp:198-202` reads `m_clip->m_objects` directly through the friend declaration
   without the clip mutex. GUI-thread only, same vector, same follow-up class as (1).
3. `src/core/AutomationClip.cpp:165` — the copy constructor still reads `m_tension` outside the lock while
   `setTension` writes it under the lock (`:300`). It is a scalar read, not the container copy that can corrupt the
   copy (no invariant spans two members), and it is outside this finding's cause; it could be folded into
   `targetListForCopy()` in a follow-up with its own test.
5. Environment, not code: `$HOME/.cache` is mounted read-only in this session, so any test that writes its cache location fails here (`ArrangingCatchUpTest::newDocumentsCarryTheirTypesTemplate`). Evidence: `test-6.log` versus `test-7.log` (same binary, writable `XDG_CACHE_HOME`) — EXIT=8 then EXIT=0. Unrelated to this unit and untouched by it.
4. Local TSan does not run on this box, so the race analysis above is by design (mutex ownership), not by
   ThreadSanitizer; the regression proves the lock is held at the copy instead.
