FIXED

5218: FIXED

# Cluster 5218: "Long timer periods overflow Qt's signed interval"

## Verdict

REAL, and already observable on this box. `PluginEditorHost::registerTimer()` takes a
`std::uint32_t` period and narrowed it to Qt's signed `int` interval with a plain cast. A
request of `INT_MAX + 1` ms or more therefore reached `QTimer` as a negative interval. Qt
does not run such a timer: before 6.10 it does not start it, and since 6.10 it warns and
resets the interval to 1 ms - so an editor asking for a 25-day repaint timer got a 1 ms
spin on the GUI thread while the host had answered `true` and handed out a timer id.
The host now refuses a period it cannot honour, and the VST3 adapter no longer shortens a
`uint64` SDK interval into that range.

## Round 2: the skip the external check refused

The external check sent round 1 back for one reason: the new VST3 test added a QtTest
platform skip for every build that is not Linux, which the check reads (rightly) as a
weakened test. The skip was unnecessary, and it is gone.

- The SDK this tree builds against (`build/vst3sdk`, v3.8.1) declares `namespace Linux`
  unconditionally - `pluginterfaces/gui/iplugview.h:222` through `:293`, with no
  preprocessor guard anywhere in that header (checked this session). Only the *iid
  definitions* are conditioned on the platform (`public.sdk/source/common/commoniids.cpp`).
  So `Linux::IRunLoop` and `Linux::ITimerHandler` exist on every platform, and the
  session's own `HostPlugFrame : public IPlugFrame, public Linux::IRunLoop`
  (`plugins/Vst3Effect/Vst3EditorSession.cpp:75`) is compiled everywhere.
- The test therefore needs no platform guard at all: it asks the frame for the run loop
  with the UID spelled inline, exactly as `Vst3EditorSession.cpp:46-49` does for the same
  reason, and asserts the same two refusals and the same accepted boundary. Both `#if`
  blocks and the skip are removed; the test runs and asserts on every platform.
- No other test line was removed or relaxed: the net test diff against the base adds 93
  lines and contains no skip call, expected-failure call or platform guard at all.

## Evidence (file:line, read this session)

- The bug, at exactly the finding's line:
  `git show HEAD:src/core/PluginEditorHost.cpp | sed -n '138p'` ->
  `entry->timer->setInterval(static_cast<int>(std::max<std::uint32_t>(periodMs, 1)));`
  `periodMs > INT_MAX` casts to a negative `int` (two's complement, all of
  `[2^31, 2^32-1]` map to `[-2^31, -1]`).
- The contract it broke: `include/PluginEditorHost.h:79-83` - "Run @a callback every
  @a periodMs ... The id goes to @a id". The bool is the failure signal, as
  `registerFd`'s is (`include/PluginEditorHost.h:72-74`), and both adapters already
  translate `false` to the plugin (`plugins/ClapEffect/ClapHostInternals.h:346-364`,
  `plugins/Vst3Effect/Vst3EditorSession.cpp:118-125`).
- Qt's own rule, quoted from the Qt 6 documentation (qtimer.html, property `interval`;
  qobject.html, `QObject::startTimer`): "Starting from Qt 6.10, setting a negative
  interval will result in a run-time warning and the value being reset to 1ms. Before Qt
  6.10 a Qt Timer would let you set a negative interval but behave in surprising ways (for
  example stop the timer if it was running or not start it at all)."
  URLs: https://doc.qt.io/qt-6/qtimer.html#interval-prop ,
  https://doc.qt.io/qt-6/qobject.html#startTimer
- Observed here, not inferred: the RED run on Qt 6.12.0 printed
  `QWARN : ... QTimer::setInterval: negative intervals aren't allowed; the interval will
  be set to 1ms.` and `registerTimer` had returned true
  (`logs/test-1-red-editorhost.log`, `logs/test-2-red-vst3host.log`).
- The sibling in the same family: `Linux::TimerInterval` is a `uint64`
  (`plugins/CarlaBase/carla/source/includes/vst3sdk/pluginterfaces/gui/iplugview.h:213`),
  and the adapter cast it straight to `uint32`
  (`plugins/Vst3Effect/Vst3EditorSession.cpp:114`, pre-fix). `2^32` ms truncated to `0`,
  which `std::max(periodMs, 1)` then ran at 1 ms: a 49-day timer became a spin.
  The CLAP adapter (`plugins/ClapEffect/ClapHostInternals.h:346-364`) takes the same
  `uint32` and propagates the host's answer, so it needed no change.

## The fix (3 product files)

- `src/core/PluginEditorHost.cpp:131-136`: `registerTimer()` returns `false` for a period
  past `MaxTimerPeriodMs`, before any timer, id or map entry exists.
  `src/core/PluginEditorHost.cpp:141` keeps the existing 0 -> 1 ms clamp, now provably in
  range of the cast.
- `include/PluginEditorHost.h:79-89`: the documented ceiling and the constant
  `MaxTimerPeriodMs = static_cast<std::uint32_t>(std::numeric_limits<int>::max())`, one
  source of truth for the host and its adapters.
- `plugins/Vst3Effect/Vst3EditorSession.cpp:109-115`: refuses a `Linux::TimerInterval` the
  run loop cannot carry (`kInvalidArgument`) instead of truncating it, before `addRef()`,
  so no handler is kept alive for a refused timer.

Why refuse and not clamp: a clamped 24.8-day timer is not the timer the plugin asked for,
and the host's return value is the only way to tell the plugin. Both adapters already have
an honest path for `false` (CLAP returns `false`, VST3 returns `kResultFalse` and releases
the handler).

## Test matrix

| Path | Case | Test |
| --- | --- | --- |
| normal | 20 ms timer fires at its interval, unregisters, ids not reused | existing `aTimerFiresAtItsIntervalAndStopsWhenUnregistered` (still passes) |
| boundary | `INT_MAX` ms registers, gets id 1, does not fire inside the case | new `aPeriodPastQtsSignedIntervalIsRefused` |
| failure | `INT_MAX+1` ms and `UINT32_MAX` ms refused: `false`, no id, `timerCount()==0`, no Qt warning | new `aPeriodPastQtsSignedIntervalIsRefused` |
| failure, VST3 path | `TimerInterval` `INT_MAX+1` and `2^32` refused with `kInvalidArgument`; `runLoopTimers()==0` | new `testEditorTimerPeriodPastQtsSignedIntervalIsRefused` |
| boundary, VST3 path | `INT_MAX` ms registers (`kResultOk`), `runLoopTimers()==1`, unregisters to 0 | same test |
| exhaustion | a refusal consumes no timer id (`m_nextTimerId` untouched: next id is 1) | assertion in the core test |
| reconfiguration | `0 ms` still clamps to 1 ms (unchanged, documented "at least 1"); an accepted timer still unregisters (`unregisterTimer` true, count back to 0) | unchanged code path + the new tests' `unregisterTimer` assertions |
| audio thread | none touched: `registerTimer` is GUI-thread only (`include/PluginEditorHost.h:38-46`); no allocation, lock, wait or log added to any render path | by inspection of the three hunks |
| platforms | no new Qt API; the ceiling is `std::numeric_limits<int>::max()`, true for Qt 5 and 6, MSVC and GCC; the VST3 hunk is plain C++ inside the adapter, and the new VST3 test runs on every platform - it names the run loop by UID, not by the Linux-only `::iid` (round 2, no platform skip) | build of `zene`, `vst3effect`, `clapeffect`, 6 test targets |

## Commands and exit codes

Builds and tests ran with `-j4`; ctest from `build/tests`. Logs:
`/home/kruzzzzy/.config/kads/zene/state/runs/5218.r1/logs/`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (tests added, product unchanged) | `cmake --build build --target PluginEditorHostTest Vst3HostTest -j 4` | 0 | `build-1-red.log` |
| RED run, core | `ctest -R '^PluginEditorHostTest$' --output-on-failure` | 8 | `test-1-red-editorhost.log` |
| RED run, VST3 adapter | `ctest -R '^Vst3HostTest$' --output-on-failure` | 8 | `test-2-red-vst3host.log` |
| GREEN build | `cmake --build build --target zene PluginEditorHostTest Vst3HostTest Vst3ChunkProbeTest ClapHostTest -j 4` | 0 | `build-2-green.log` |
| GREEN run, family | `ctest -R '^(PluginEditorHostTest\|Vst3HostTest\|Vst3ChunkProbeTest\|ClapHostTest)$' --output-on-failure` | 0 | `test-3-green-family.log` |
| plugin modules rebuilt (header changed) | `cmake --build build --target vst3effect clapeffect -j 4` | 0 | `build-3-plugins.log` |
| 4b: product patch saved | `git diff -- include/PluginEditorHost.h src/core/PluginEditorHost.cpp plugins/Vst3Effect/Vst3EditorSession.cpp > .../fix.patch` | 0 | 64 lines |
| 4b: product patch reversed | `git apply -R .../fix.patch` | 0 | - |
| 4b: rebuild without the fix | `cmake --build build --target PluginEditorHostTest Vst3HostTest -j 4` | 0 | `build-4-red-reverted.log` |
| 4b: tests must fail | `ctest -R '^(PluginEditorHostTest\|Vst3HostTest)$' --output-on-failure` | 8 | `test-4-red-reverted.log` |
| 4b: patch restored | `git apply .../fix.patch` | 0 | - |
| 4b: rebuild with the fix | `cmake --build build --target PluginEditorHostTest Vst3HostTest -j 4` | 0 | `build-5-green-reapplied.log` |
| 4b: tests must pass | `ctest -R '^(PluginEditorHostTest\|Vst3HostTest)$' --output-on-failure` | 0 | `test-5-green-reapplied.log` |
| neighbours | `cmake --build build --target Vst3EditorTest PluginNativeEditorTest -j 4`, then `ctest -R '^(Vst3EditorTest\|PluginNativeEditorTest\|ClapHostTest\|PluginEditorHostTest\|Vst3HostTest\|Vst3ChunkProbeTest)$'` | 0, 0 | `build-6-neighbours.log`, `test-6-neighbours.log` (6/6 passed) |
| gate (composite) | `python3 .../qwen/feature_check.py <worktree>` | 1 | `gate-feature-check.log` - BLOCKED, see Self-check |
| gate 1 fork-sources / 2 all-sources / 3 no-upstream-regression | `bash tests/fork-sources-gate.sh`, `bash tests/all-sources-reproduce.sh`, `bash tests/no-upstream-regression-gate.sh` | 0 / 0 / 0 | `gate-simple.log` |
| gate check-namespace / no-tautology / doc-figures | `tests/scripted/check-namespace`, `bash tests/no-tautology-gate.sh`, `python3 tests/doc-figures-gate.py` | 0 / 0 / 0 | `gate-simple.log` |
| gate 4 complexity | `bash tests/complexity-gate.sh --check` (with `lizard` 1.26.1 from a scratch venv on PATH) | 0 | `gate-complexity-2.log` (0 REGRESSION lines) |
| gate 7 file-length | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log` (0 REGRESSION lines) |
| committed state | `cmake --build build --target zene PluginEditorHostTest Vst3HostTest -j 4`, then `ctest -R '^(PluginEditorHostTest\|Vst3HostTest)$'` | 0, 0 | `build-7-head.log`, `test-7-head.log` (2/2 passed at commit `5d43134e41`) |

Round 2 (the reworked test, `.../runs/5218.r2/logs/`):

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| rework build | `cmake --build build --target Vst3HostTest -j 4` | 0 | `build-1-rework.log` |
| rework run (test passes with the fix, no skip) | `ctest -R '^Vst3HostTest$' --output-on-failure` | 0 | `test-1-rework.log` |
| 4b: product patch saved | `git diff $(git merge-base HEAD $(cat .../qwen/FIX-BASE)) -- include/PluginEditorHost.h src/core/PluginEditorHost.cpp plugins/Vst3Effect/Vst3EditorSession.cpp > .../fix.patch` | 0 | 64 lines |
| 4b: patch reversed | `git apply -R .../fix.patch` | 0 | - |
| 4b: rebuild without the fix, then run (must fail) | `cmake --build build --target PluginEditorHostTest Vst3HostTest -j 4`; `ctest -R '^(PluginEditorHostTest\|Vst3HostTest)$'` | 0; 8 | `build-2-red-reverted.log`, `test-2-red-reverted.log` (0 skipped) |
| 4b: patch restored | `git apply .../fix.patch` | 0 | - |
| 4b: rebuild with the fix, then run (must pass) | `cmake --build build --target PluginEditorHostTest Vst3HostTest -j 4`; `ctest -R '^(PluginEditorHostTest\|Vst3HostTest\|Vst3ChunkProbeTest\|ClapHostTest)$'` | 0; 0 | `build-3-green.log`, `test-3-green.log` (4/4) |
| gate (composite) | `python3 .../qwen/feature_check.py <worktree>` | 1 | `gate-feature-check.log` - still the guard-blocked baseline step, see Self-check 6 |
| gates 1-7 run individually | the same eight scripts as above, with `lizard` in a scratch venv on `PATH` | 0 each | `gate-simple.log`, `gate-*.log` (0 REGRESSION lines in both ratchets) |

The failing runs, quoted from the logs:

```
FAIL!  : PluginEditorHostTest::aPeriodPastQtsSignedIntervalIsRefused()
         '!host.registerTimer(widest + 1u, ...)' returned FALSE. (a period past Qt's signed interval was accepted)
   Loc: [../../tests/src/core/PluginEditorHostTest.cpp(146)]
FAIL!  : lmms::vst3::Vst3HostTest::testEditorTimerPeriodPastQtsSignedIntervalIsRefused() Compared values are not the same
   Loc: [../../tests/src/plugins/Vst3HostTest.cpp(767)]
```

## Determinism

No sleeps, wall-clock reads or event-loop waits in either new test. Both assert the
return value of a synchronous call plus the host's own bookkeeping
(`timerCount()`, the ids handed out, `runLoopTimers()`, `timerDeliveries()`), so the
outcome does not depend on when a timer fires. The boundary case registers a ~24.8-day
timer and asserts it delivered nothing inside the case - a fact that holds by
construction, not by timing.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Round 2, on the final test (the one without the skip): reverted (`git apply -R
   fix.patch`, EXIT 0; rebuild EXIT 0) `ctest -R '^(PluginEditorHostTest|Vst3HostTest)$'`
   EXIT 8 - both tests fail, `Totals: 5 passed, 1 failed` and `25 passed, 1 failed`, 0
   skipped (`test-2-red-reverted.log`). Restored (`git apply fix.patch`, EXIT 0; rebuild
   EXIT 0) the same run EXIT 0, 4/4 passed (`test-3-green.log`). Round 1 produced the same
   two directions before the rework (`test-1-red-editorhost.log`, `test-2-red-vst3host.log`,
   `test-4-red-reverted.log`, `test-5-green-reapplied.log`).
2. **The test is deterministic.** No injected timestamps are needed: the seam is the
   host's own contract - the bool it returns, the id it writes, and `timerCount()`. The
   tests call `registerTimer`/`unregisterTimer` and inspect that state; no timer is waited
   for or raced against (`tests/src/core/PluginEditorHostTest.cpp:140-158`,
   `tests/src/plugins/Vst3HostTest.cpp:746-786`).
3. **The fix is at the cause and complete.** Cause: the narrowing cast at
   `src/core/PluginEditorHost.cpp:141`. Checked every caller of
   `PluginEditorHost::registerTimer` (only two exist: `plugins/Vst3Effect/Vst3EditorSession.cpp:118`
   and `plugins/ClapEffect/ClapHostInternals.h:351`), both adapters, and the wider type
   they bring (`Linux::TimerInterval` is `uint64`): the VST3 adapter now refuses what it
   cannot carry instead of truncating; the CLAP adapter forwards the same `uint32` and
   propagates `false`, so it stays consistent without a change. `include/PluginEditorHost.h`
   and its `.cpp` changed together, and every target that includes it was rebuilt
   (`zene`, `vst3effect`, `clapeffect`, `PluginEditorHostTest`, `Vst3HostTest`,
   `Vst3ChunkProbeTest`, `ClapHostTest`, `Vst3EditorTest`, `PluginNativeEditorTest`).
4. **No collateral damage.** No saved format, project file or setting changed - the
   change is a rejection of an input that never produced a working timer. `0 ms` still
   clamps to 1 ms, every period up to `INT_MAX` behaves exactly as before (the existing
   timer test and `ClapHostTest`'s 10 ms timer both still pass), and the new limit cannot
   reach a caller that legitimately exceeds it: `INT_MAX` ms is 24.8 days, the widest
   period `QTimer` can run at all.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence** - not applicable; the verdict is FIXED and
   the pre-fix line is quoted above.
6. **Gates: the composite `feature_check.py` is BLOCKED by the session guard, not by this
   repo.** It prints
   `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...' is not
   allowed in a Bunny lane` and exits 1 before printing its table
   (`gate-feature-check.log`), because its baseline cache for this base commit does not
   exist yet and computing it needs a `git checkout`. Not worked around. The eight gates
   it wraps were run individually in this worktree instead: all EXIT 0, with zero
   REGRESSION lines from the complexity and file-length ratchets
   (`.../runs/5218.r2/logs/gate-simple.log`, `gate-complexity.log`, `gate-file-length.log`;
   the round-1 run is `.../runs/5218.r1/logs/`). `lizard`, the complexity gate's
   documented tool, is not installed on this box (`complexity-gate: lizard is not
   installed`, EXIT 2); I installed it into a throwaway venv inside the run's log folder
   and put it on `PATH` for that one run - the system Python was not modified, and the
   venv is deleted.
7. **Realtime / undo / commands**: the changed functions are GUI-thread run-loop code, not
   audio-path code; nothing allocates, frees, locks, waits or logs on the render path, and
   no control command, snapshot or undo class changed.
8. **The round-2 send-back (a skip added by my new test) is answered.** The platform skip
   and its two preprocessor blocks are removed from `tests/src/plugins/Vst3HostTest.cpp`;
   the test asserts the same two refusals and the same accepted boundary on every platform,
   obtaining the run loop by its UID (as `plugins/Vst3Effect/Vst3EditorSession.cpp:46-49`
   does, because only the SDK's iid definitions are Linux-only). The base-to-HEAD test diff
   adds 93 lines and contains no skip call, expected-failure call or platform-conditional
   line - checked in this session by filtering the diff. The RED run of the final test
   reports `0 skipped`.

## Completion check

Round 2 (`.../runs/5218.r2/logs/submit-check-1.log`, EXIT 1) - identical to round 1 apart
from the rework, which the check does not flag:

```
PASS  commits on the branch
PASS  working tree clean
PASS  report docs/qwen-fixes-2026-10/cluster-5218.md
PASS  tests added or changed - tests/src/core/PluginEditorHostTest.cpp, tests/src/plugins/Vst3HostTest.cpp
FAIL  gates (feature_check.py)
RESULT: FAIL - 1 item(s) to fix before submitting
```

The one FAIL is the item answered in Self-check 6: `feature_check.py` itself is refused by
the session guard and crashes before printing its table, so `submit_check.py` has no table
to read. Its eight gates were run individually and all pass. Nothing in the repo is left
red by this change.

The external check that sent round 1 back (a platform skip added by the new VST3 test) no longer
has anything to match: the skip is gone and the net test diff carries no skip, expected
failure or platform guard (Self-check 8).

## Other findings

- The vendored Carla/JUCE VST3 run loop has the same narrowing -
  `plugins/CarlaBase/carla/source/modules/juce_audio_processors/format_types/juce_VST3PluginFormat.cpp:1241`:
  `timerCallers.emplace_back (handler, (int) milliseconds);`. Vendored upstream code, not
  touched here.
- `tests/src/core/PluginEditorHostTest.cpp`'s older timer case
  (`aTimerFiresAtItsIntervalAndStopsWhenUnregistered`) measures ticks against a wall clock
  and tolerates a loaded runner. It is not mine to change, but it is the kind of timing
  test the written rules ask to avoid.
- Environment, not code: `feature_check.py` cannot compute a baseline for a new base
  commit in this session (guard refuses its `git checkout`), and `lizard` is missing from
  the interpreter it runs. Both affect every lane cut from base `23cd3568d9`.
