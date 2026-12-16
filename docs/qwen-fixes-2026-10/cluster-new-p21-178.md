FIXED

# Cluster new-p21-178: reclaim timer must be stopped before the destructor reclaims

## Verdict and evidence

REAL, fixed. The retired-buffer reclaim timer is created as a child of the effect and
started in the constructor:

- `plugins/GranularPitchShifter/GranularPitchShifterEffect.cpp:82-89` creates
  `m_reclaimTimer = new QTimer(this)`, names it `granularRetiredBufferReclaimTimer`,
  connects its `timeout` (with `this` as context) to `reclaimRetiredBuffersIfPending()`,
  and starts it.
- Before the fix the destructor at (pre-fix) `:93-97` began by deleting the prepared
  buffers and reclaiming the retired buffers, and never stopped the timer. The timer is
  a raw-pointer member (`plugins/GranularPitchShifter/GranularPitchShifterEffect.h:184`,
  initialised to `nullptr`), so nothing in class scope stopped it either.
- Child ownership and the context connection only clean the timer up in the `QObject`
  (base-class) destructor, which runs *after* the derived destructor body and member
  destructors. That leaves the whole derived-body window — exactly the window in which
  the destructor frees the prepared buffers and reclaims the retired ring buffers —
  with a live, running timer whose timeout lambda calls back into `this` and touches
  `m_retiredPending`/`m_retiredBuffers` (`GranularPitchShifterEffect.cpp:358-371`).
  A queued tick delivered in that window (for example by nested event processing)
  would therefore reach an object already inside its destructor.
- Sibling precedent: `src/core/ControllerScript.cpp:223-227` stops both of its timers
  at the top of its destructor (`m_drainTimer->stop(); m_watchTimer->stop();`) before
  releasing the port/Lua state.

The fix is one line at the top of the destructor
(`plugins/GranularPitchShifter/GranularPitchShifterEffect.cpp:95`):

```cpp
if (m_reclaimTimer != nullptr) { m_reclaimTimer->stop(); }
```

inserted before the prepared-buffer delete (`:96`) and `reclaimRetiredBuffers()`
(`:97`). The `nullptr` guard matches the member's initialiser
(`GranularPitchShifterEffect.h:184`) and the sibling style in
`src/core/LfoController.cpp:235`; `QTimer::stop()` on a stopped timer is a no-op and
the destructor runs once.

## Regression test

`GranularPitchShifterRealtimeTest::destructorStopsReclaimTimerFirst`
(`tests/src/core/GranularPitchShifterRealtimeTest.cpp:370-417`, declared at `:165`):

1. Builds an effect through the existing plugin-entry seam, renders one block, loads
   range `4` and renders again so the old 5 s ring buffer is retired (the exact state
   the finding describes: a retired buffer pending reclamation at destruction time).
2. Finds the named reclaim timer (`findChild<QTimer*>("granularRetiredBufferReclaimTimer")`,
   the same seam the older `retiredBuffersAreReclaimedWithoutAnotherUpdate` test uses)
   and asserts it is active, so the observation cannot pass vacuously.
3. Connects to the effect's `QObject::destroyed()` signal and records, through a
   `QPointer<QTimer>` guard, whether the timer was alive and active at that point.
   Qt's documentation for `destroyed()` states the signal is emitted immediately
   before the object is destroyed and "All the object's children are destroyed
   immediately after this signal is emitted"
   (https://doc.qt.io/qt-6.12.0/qobject.html, verified in-session with the Qt
   documentation tools; the same wording is on the Qt 5.15 page,
   https://doc.qt.io/qt-5/qobject.html, fetched in-session). The handler therefore
   runs after the derived destructor body and member destructors — the frees are done —
   while the child timer still exists: if the body never stopped it, it is still
   active. The test asserts the guard is non-null there (otherwise the observation
   point would be invalid) and that the timer is **inactive**.

Determinism: no sleeps, no wall-clock waits, no event-loop pumping and no racing
thread are involved — the tick delivery is replaced by the documented
`destroyed()`-before-children ordering, the buffer state is produced with two
hand-rendered 128-frame blocks, and destruction is a synchronous `unique_ptr::reset()`
on the test thread. The only timer API relied on is `QTimer::isActive()`/`stop()`
(Qt 6.12 docs `qtimer.html`, member `stop`: "Stops the timer", verified in-session).

Test matrix covered by the new case plus the existing suite in the same binary:

- Normal path: timer running before destruction (`:389-390` asserts `isActive()`),
  destroyed with a retired buffer pending.
- Failure/ordering path: timer must be inactive once the destructor has freed the
  prepared buffers and reclaimed the retired ones (`:414-416`; this is the assertion
  that fails without the fix).
- Reconfiguration path: the retired buffer exists because of a range reconfiguration
  (5 s -> 120 s) rendered before destruction; the pre-existing
  `sampleRateHandoff*` and `retiredBuffersAreReclaimedWithoutAnotherUpdate` cases in
  the same binary still pass with the fix (see family run below), so reclamation other
  than in the destructor is unchanged.
- Exhaustion/partial construction: no limit is added; the `nullptr` guard covers a
  timer pointer that was never assigned. A constructor that throws before assignment
  never runs this destructor body, so no new behaviour is claimed for that path.
- Audio thread: unchanged. `processImpl()` and `applyPreparedBuffers()` are not
  touched; `stop()` runs in the destructor on the deleting (control) thread, next to
  the frees the destructor already performed there. The existing allocation-probe
  render case still asserts zero allocations/frees on the audio thread.
- Platforms: the ordering the test relies on is documented identically in Qt 6.12 and
  Qt 5.15 (URLs above), so the test does not depend on one major version's internals.

## Commands and exit codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-178.r1/logs`.
Builds used `-j4`; `ctest` was run from `build/tests`.

RED (test added, product unchanged):

| Command | Exit | Log |
|---------|------|-----|
| `cmake --build build --target granularpitchshifter GranularPitchShifterRealtimeTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | 0 | `build-1.log` |
| `ctest -R GranularPitchShifterRealtimeTest --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$?` (in `build/tests`) | 8 | `test-1-red.log` — `FAIL! ...::destructorStopsReclaimTimerFirst() '!reclaimTimerActiveAtDestroyed' returned FALSE ... Loc: [../../tests/src/core/GranularPitchShifterRealtimeTest.cpp(414)]`, 6 passed / 1 failed |

GREEN (fix applied):

| Command | Exit | Log |
|---------|------|-----|
| `cmake --build build --target granularpitchshifter GranularPitchShifterRealtimeTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` | 0 | `build-2.log` |
| `ctest -R GranularPitchShifterRealtimeTest --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$?` (in `build/tests`) | 0 | `test-2-green.log` — 1/1 passed |
| `ctest -R Granular --output-on-failure > .../logs/test-3-family.log 2>&1; echo EXIT=$?` (in `build/tests`) | 0 | `test-3-family.log` — 1/1 passed (the only Granular test registered in this build tree) |

Proof the test catches the bug (product patch reversed and restored):

| Command | Exit | Log |
|---------|------|-----|
| `git diff -- plugins/GranularPitchShifter/GranularPitchShifterEffect.cpp > .../logs/fix.patch; echo EXIT=$?` | 0 | `fix.patch` |
| `git apply -R .../logs/fix.patch; echo EXIT=$?` | 0 | — |
| `cmake --build build --target granularpitchshifter GranularPitchShifterRealtimeTest -j4 > .../logs/build-3-red.log 2>&1; echo EXIT=$?` | 0 | `build-3-red.log` |
| `ctest -R GranularPitchShifterRealtimeTest --output-on-failure > .../logs/test-4-red-without-fix.log 2>&1; echo EXIT=$?` (in `build/tests`) | 8 | `test-4-red-without-fix.log` — same FAIL at `GranularPitchShifterRealtimeTest.cpp(414)`, 6 passed / 1 failed |
| `git apply .../logs/fix.patch; echo EXIT=$?` | 0 | — |
| `cmake --build build --target granularpitchshifter GranularPitchShifterRealtimeTest -j4 > .../logs/build-4-green.log 2>&1; echo EXIT=$?` | 0 | `build-4-green.log` |
| `ctest -R GranularPitchShifterRealtimeTest --output-on-failure > .../logs/test-5-green-restored.log 2>&1; echo EXIT=$?` (in `build/tests`) | 0 | `test-5-green-restored.log` — 1/1 passed |

Gates and main binary:

| Command | Exit | Log |
|---------|------|-----|
| `cmake --build build --target zene -j4 > .../logs/build-5-zene.log 2>&1; echo EXIT=$?` | 0 | `build-5-zene.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-178 > .../logs/gate-1.log 2>&1; echo EXIT=$?` | 0 | `gate-1.log` — `PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology / doc-figures / complexity / file-length`, `RESULT: PASS` |

## Completeness, siblings and collateral damage

- The class has exactly one `QTimer` member (`GranularPitchShifterEffect.h:184`) and
  exactly one place that creates/starts it (`GranularPitchShifterEffect.cpp:82-89`);
  the fix covers that timer. The other two callers of `reclaimRetiredBuffers()`
  (`sampleRateNeedsUpdate()` at `:296` and the timer tick via
  `reclaimRetiredBuffersIfPending()` at `:358-363`) run only while the effect is
  alive and are unchanged.
- No header is changed, so no other target's ABI/layout is affected; the plugin
  target and the test target were rebuilt, and `zene` was rebuilt (exit 0 above).
- No save format, project loading, undo or command surface changes: no control
  command was added (the ControlCommandsSnapshot canary is untouched), no serialised
  field changes, and behaviour while the effect is alive is identical — the timer
  still starts in the constructor, still fires every 1 s, and still reclaims. The
  only new behaviour is that the timer no longer runs during the destructor's frees.
- Registration: an entry for the changed inherited file was appended to
  `tests/upstream-modifications.txt` (same commit; file verified to end with a
  newline). The test file was already registered in `tests/CMakeLists.txt`
  (target/test at `:6938-6939`) and `tests/fork-sources.txt`; no new product or test
  file was created, so no new registration entries are needed. `feature_check.py`
  passes `fork-sources` and `all-sources-reproduce` (gate log above).
- Realtime: nothing new executes on the audio thread. `processImpl()` is untouched;
  the destructor already freed buffers off the audio thread before this change, and
  the added `stop()` is on that same deleting thread. Local TSan does not run on this
  box, so no TSan result is claimed; the race argument here is the ordering argument
  above, exercised deterministically by the `destroyed()` observation.

## Files committed

- `plugins/GranularPitchShifter/GranularPitchShifterEffect.cpp` (fix)
- `tests/src/core/GranularPitchShifterRealtimeTest.cpp` (regression test)
- `tests/upstream-modifications.txt` (registration reason for the inherited file)
- `docs/qwen-fixes-2026-10/cluster-new-p21-178.md` (this report)

## Self-check

- Red/green: the new test fails without the product change (ctest exit 8, assertion at
  `GranularPitchShifterRealtimeTest.cpp:414`) both when first written and when the
  product patch is reversed via `git apply -R .../logs/fix.patch`, and passes with it
  (ctest exit 0) in `test-2-green.log` and `test-5-green-restored.log`. Evidence is in
  the logs named in the tables above.
- Determinism: the test injects no sleeps and pumps no event loop; it renders fixed
  128-frame blocks through the existing `renderOneBlock` helper, destroys the effect
  synchronously, and reads the timer state at the documented
  `destroyed()`-before-children point through a `QPointer` guard
  (`GranularPitchShifterRealtimeTest.cpp:391-416`). No `QSKIP`/`QEXPECT_FAIL` or any
  other skip was added.
- Cause and completeness: the fix is at the cause (the timer is stopped before any
  buffer is freed in the destructor), covers the class's only timer, and leaves the
  other reclaim callers (`sampleRateNeedsUpdate()`, timer tick) consistent because
  they only run while the effect is alive. The sibling pattern
  (`src/core/ControllerScript.cpp:223-227`) was checked and matches.
- Collateral damage: no header, save-format, undo, GUI or command-surface change;
  old projects load and render exactly as before (the existing handoff/reclamation
  cases in the same binary pass, family run exit 0). No `src/gui` file changed, so
  no GUI screenshot applies; no `src/core/Song*`/`*Record*`/`*Undo*`/`*Transport*`/
  `Take*`/`AudioEngine*` file changed, so no state-sequence artifact applies.
- Realtime/undo/commands: no allocation, free, lock, wait or log was added to any
  audio-thread path; no control command was added.
- Gates: `feature_check.py` exit 0 with an all-PASS table (`gate-1.log`); the
  `zene` binary builds (exit 0, `build-5-zene.log`). The completion
  (`submit_check.py`) result is recorded in the session log for this run; any `?`
  items it raises are answered by the evidence in the sections above.

Explicit answers to the completion check's ASK items:

1. Red/green: with the product patch reverted (`git apply -R .../logs/fix.patch`,
   exit 0, then rebuild exit 0) the test fails, `ctest` exit 8, failing assertion
   `!reclaimTimerActiveAtDestroyed` at
   `tests/src/core/GranularPitchShifterRealtimeTest.cpp:414`
   (`test-4-red-without-fix.log`, and identically `test-1-red.log` before the fix);
   with the patch restored the same `ctest` exits 0 (`test-5-green-restored.log`,
   `test-2-green.log`). The proof manifest's `red_exit` is 8 and `green_exit` is 0.
2. Determinism: no wall-clock timing, sleeps, event-loop pumping or racing threads.
   The seam is Qt's documented ordering that `QObject::destroyed()` is emitted before
   child objects are destroyed (Qt 6.12 and Qt 5.15 `qobject.html`, URLs in the
   regression-test section), read through a `QPointer<QTimer>` guard at
   `GranularPitchShifterRealtimeTest.cpp:391-416`; the retired-buffer state is built
   with two hand-rendered blocks and a synchronous `unique_ptr::reset()`.
3. Cause/completeness: the one-line `stop()` sits at the top of the destructor,
   before the prepared-buffer delete and retired-buffer reclaim it must precede
   (`GranularPitchShifterEffect.cpp:95-97`). The class's only timer (created/started
   at `:82-89`, member at `GranularPitchShifterEffect.h:184`) is the one stopped;
   the other reclaim callers (`sampleRateNeedsUpdate()` `:296`, timer tick
   `:358-363`) run only while the effect is alive and are unchanged. The sibling
   destructor pattern in `src/core/ControllerScript.cpp:223-227` was checked.
4. Collateral damage: no header, save format, project-loading, undo, GUI or command
   change, and no limit or check was added (the `nullptr` guard only covers a timer
   pointer that was never assigned), so no legitimate caller can be rejected and no
   saved-data path changes. The pre-existing handoff/reclamation cases in the same
   binary pass with the fix (family run `ctest -R Granular` exit 0,
   `test-3-family.log`); old projects therefore load and render as before.
5. ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable — the verdict is FIXED
   (REAL). The defect shown by the red run is that the timer was still active after
   the destructor body freed the buffers (`GranularPitchShifterEffect.cpp:93-97`
   pre-fix, versus the stopped timer at `:95` post-fix).

## Other findings

None noticed in the touched paths.
