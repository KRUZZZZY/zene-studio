FIXED

# gui-1203-session-open-cpu-diagnostics-from-the-he-3b4bd1c257a9: "Playback misses its render deadline twice during diagnostics"

## Verdict (round 3)

The late periods are REAL. I attributed them by measurement to **major page faults on the render thread** that occur
after the process's pages have gone to swap.

The CPU diagnostics window plays no part in them. The sweep host had about 13.5 GB in swap (`free -m`) and a
memory-lock limit of 8 MB (`ulimit -l` printed `8192`, soft and hard).

The fix is a realtime memory-lock policy, applied at engine start:
- When RLIMIT_MEMLOCK is unlimited, or covers VmSize plus a 256 MiB margin, the engine calls
  `mlockall(MCL_CURRENT|MCL_FUTURE|MCL_ONFAULT)`.
- Otherwise it locks only the bounded render-critical regions that fit the limit. It never passes `MCL_FUTURE` under a
  limit.
- The result appears as a new "Memory locked" row in the audio-device table that the CPU diagnostics window already
  shows. So a late period on a host that could not lock memory is explained in that window.

**Caveat, stated plainly:** this host's limit is an 8 MB hard limit, so code pages, plugin data and sample data cannot
be locked here. The fault measurement after the fix (below) shows the render thread still takes about 600 major faults
after a forced pageout, and one cold run of three still logged a late period. **The sweep's "dropouts" check on the
Dummy backend can still fire on this host** until the sweep user's memlock limit is raised (for example
`@audio - memlock unlimited` in limits.conf, which then makes the policy choose "all"), or until the swap pressure is
removed. I do not claim that the sweep symptom is gone.

## 1. Attribution, with no product change

Every run below drove the real `build/zene` headless (Dummy backend) through the control socket. The project was a
TripleOscillator track with a 4-bar clip of 48 notes, plus a sample track (`data/samples/beats/break02 - 141 BPM.ogg`).

Each run read these counters every 100 ms while playing (500 ms while idle):
- `majflt` (field 12 of `/proc/<pid>/task/<tid>/stat`), `minflt` (field 10), and the voluntary and nonvoluntary
  context switches, for the render thread (comm `lmms::AudioDumm`, `include/AudioDummy.h:41`), the 19 workers
  (`lmms::AudioEngi`) and the main thread;
- `mixer.cpu_load`'s `late_periods` (the same table the CPU diagnostics window shows).

All files are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-open-cpu-diagnostics-from-the-he-3b4bd1c257a9.r3/logs`:
`fault_probe.py`, `fault_probe2.py`, `pageout.c`, and `samples-<tag>.jsonl` / `summary-<tag>.json` for each run.

**Cold mode.** The checkpoint's `systemd-run --user --scope -p MemoryHigh=40M` cannot run in this sandbox. It
printed `Failed to connect to user scope bus via local transport: $DBUS_SESSION_BUS_ADDRESS and $XDG_RUNTIME_DIR not
defined` and exited with EXIT=1. I reproduced that myself, and it is also in `systemd-run-probe.txt`. `/run/user` and
`/sys/fs/cgroup` are not visible here.

As an equivalent that does not touch other sessions' RAM, a scratch `LD_PRELOAD` helper (`pageout.c`, built with
`gcc -shared -fPIC -O2 -o pageout.so pageout.c -lpthread`, EXIT=0) works like this:
- On a trigger file, it calls `madvise(MADV_PAGEOUT)` on every mapping of zene's own process (about 1,345 mappings,
  about 2.04 GB of address space).
- VmRSS fell from about 267 MB to about 82 MB, and VmSwap rose from 0 to about 137 MB (`summary-cold1.json`).
- It then idled 1 s and played.

Results. I re-derived the render-thread figures from the sample files with `python3 -I` in this session.

| run | mode | render-thread majflt, before → after the pageout window | late periods (serial, took_us, playing) |
|---|---|---|---|
| warm1, warm2, warm3 | no pageout | 0 → 0, through play too | none |
| warm4 | same sequence, no trigger | 0 → 0 | none |
| cold1 | pageout | 0 → 603 | (1, 8261, false) |
| cold2 | pageout | 0 → 613 | (1, 11954, false) |
| cold3 | pageout | 0 → 614 | (1, 7585, false) |
| coldstop1 | pageout, transport never started | 0 → 602 | (1, 7644, false) |

Findings:
- Every late period lands in the window where the render thread refaults its swapped-out working set, and only there.
- The warm control shows no faults and no late periods.
- A late period occurs whether or not the song plays (coldstop1). This matches the sweep's own marks:
  - #19 and #20 were late while *stopped*, at 5.82 ms and 6.58 ms;
  - #21 was 20.52 ms on the first playing period, which touches code and data that idle periods never touch;
  - #22 was 7.80 ms at 4.3.
  
  All of these come from the dialog's late-period table in the sweep's `shot-147.png`.
- In the cold runs, Play then added a further 75 to 98 render-thread faults (`summary-cold*.json`).

**Per-stage profiler times** were the checkpoint's fallback if faults did not match. They were not needed, and they are
not available per period anyway:
- `AudioEngineProfiler` keeps only a smoothed per-stage percentage (`include/AudioEngineProfiler.h:65-75`,
  `src/core/AudioEngineProfiler.cpp:60-66`). Its only reader is the CPU readout tooltip
  (`src/gui/widgets/CPULoadWidget.cpp:124-127`).
- `--profile` writes one total figure per period, and only during an export (`src/core/main.cpp:1626-1628`,
  `AudioEngineProfiler.cpp:104`).

The dialog is not involved:
- Its only engine contact is `mixer.cpu_load` on the GUI thread (`src/gui/shell/CpuDiagnosticsDialog.cpp:140`).
- In the sweep's own `perf.jsonl`, the late count was already 20 before the dialog use started. Two uses that never
  opened the dialog (`b-record-midi-takes-on`, `b-midi-take-lanes-comp`) each logged a late period while playing.

## 2. The fix

| file | change |
|---|---|
| `include/RealtimeMemory.h`, `src/core/RealtimeMemory.cpp` (new) | The policy: `decide()`, `apply()`, `addRegion()`, `lockCurrentThreadStack()`, `summaryText()`, `current()`, and a `System` seam (getrlimit, VmSize, mlockall, mlock) so tests inject the host. |
| `src/core/Engine.cpp:65-67` | `apply(defaultSystem())` is the first thing `Engine::init` does. The AudioEngine constructor starts the workers (`AudioEngine.cpp:556-560`), so the policy must already be known when each worker locks its stack. |
| `src/core/NotePlayHandle.cpp:817-820` | `NotePlayHandleManager::init()` registers the handle pool block and its pointer array. `extend()` adds nothing, because it can run on the render thread. |
| `src/core/AudioEngine.cpp:525` | The constructor registers the two engine input buffers. They are locked immediately, because the policy has already been applied. |
| `src/core/AudioEngineWorkerThread.cpp:450` | `run()` prefaults and locks a 256 KiB window of the worker's stack, once, before its loop. |
| `include/AudioDummy.h:107` | The Dummy backend's render thread does the same, once, at the start of `run()`. |
| `src/core/AudioDeviceDiagnostics.cpp:109-126, 148` | `audio_device.memory_lock` = {mode, unlimited, limit_bytes, locked_bytes, regions_locked, regions_skipped, summary}. |
| `src/gui/shell/CpuDiagnosticsDialog.cpp:196-197` | A "Memory locked" row, directly before "Engine late periods". It reads "all", "render buffers only (limit N MB)" or "none". |
| `src/core/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`, `tests/upstream-modifications.txt` | Build and registration entries. |

On this host, the live `mixer.cpu_load` reports `{"mode": "render_buffers", "limit_bytes": 8388608, "locked_bytes":
6760448, "regions_locked": 24, "regions_skipped": 0, "summary": "render buffers only (limit 8 MB)"}`
(`logs/shot/drive2.out`). The 24 regions are 2 input buffers, 2 pool blocks, 19 worker stacks and 1 render stack.
Before I moved `apply()` to the top of `Engine::init`, the workers reached `run()` before the policy existed, and their
stacks were not locked.

**Realtime.**
- Nothing runs per period.
- `apply()` and `addRegion()` run on the control thread.
- `lockCurrentThreadStack()` runs once, at a render or worker thread's start, before it renders. This mirrors the
  existing `crashreporter::installAlternateStackForCurrentThread()` at the same place.
- The policy's mutex is never taken by the period path.
- `extend()` on the render thread is deliberately untouched.

**Platforms.**
- The system calls are under `#ifdef __linux__`. On other platforms `defaultSystem()` reports limit 0, so the mode is
  "none" and nothing is locked.
- The new code includes no Windows- or macOS-specific headers. I did not build it on MSVC or macOS; that is unverified.

**Not covered, said plainly:**
- `BufferManager` has no pool on this branch (`BufferManager::init` only stores `s_framesPerPeriod`), so there was
  nothing to lock there.
- The render thread of callback backends (JACK, PortAudio, SDL, PulseAudio and others) belongs to the library and is
  not locked. JACK locks its own memory when run with `-R`/memlock.
- The optional `madvise(WILLNEED)` at transport start was not done.

## 3. Tests

**Regression** (it compiles with and without the product change, and fails at runtime without it):
- `AudioDeviceDiagnosticsTest::reportsTheMemoryLockPolicy` (`tests/src/core/AudioDeviceDiagnosticsTest.cpp:234-266`):
  - `audio_device.memory_lock` exists;
  - its mode equals what this host's own RLIMIT_MEMLOCK and VmSize allow (read in the test with `getrlimit` and
    `/proc/self/status`);
  - its summary matches the mode;
  - in render-buffers mode, `locked_bytes > 0`, `regions_locked >= 2`, and the locked bytes are within the limit.
- `CpuDiagnosticsDialogTest::theDeviceTableShowsTheCommandsDeviceState` (extended at
  `tests/src/gui/CpuDiagnosticsDialogTest.cpp:478-492`): the window's "memory_lock" row text equals
  `audio_device.memory_lock.summary`, and the row sits before the late-period row.

**Unit (seam):** `RealtimeMemoryTest`, `tests/src/core/RealtimeMemoryTest.cpp`, 17 slots. A fake `System` records
calls. Deterministic, no clock. It covers:
- decide for unlimited, covered, 8 MiB and zero limits;
- all-mode calls `mlockall` once with `MCL_CURRENT|MCL_FUTURE|MCL_ONFAULT` and no `mlock`;
- render-buffers mode never calls `mlockall` (so never `MCL_FUTURE`) and locks the regions in order;
- exhaustion: a region over the remaining budget is skipped and later smaller ones still lock;
- a region the system refuses costs no budget;
- registrations beyond the fixed capacity are counted as skipped;
- a refused `mlockall` falls back to render buffers;
- a region added after `apply` is locked at once;
- `apply` runs once;
- the stack window is locked as one page-aligned range, obeys the budget, is only prefaulted in all mode, and is not
  locked in none mode or before `apply`.

**Round-2 test, corrected claim:** `CpuDiagnosticsDialogTest::anOpenWindowAddsNoAllocationToTheRenderThread`, renamed
from `...AddsNothingToTheRenderThread`.
- The reviewer was right: it shows only that refreshing the window between rendered periods adds no allocation or free
  to those periods.
- It is not a timing or deadline oracle, and it is not evidence about the late periods.
- Its comment now says exactly that. The attribution rests on the fault measurement above.

## 4. Proof that the regression test catches the bug (step 4b)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-open-cpu-diagnostics-from-the-he-3b4bd1c257a9.r3/logs`.
`PRODUCT` = the ten product files in the table above (`include/AudioDummy.h include/RealtimeMemory.h
src/core/AudioDeviceDiagnostics.cpp src/core/AudioEngine.cpp src/core/AudioEngineWorkerThread.cpp
src/core/CMakeLists.txt src/core/Engine.cpp src/core/NotePlayHandle.cpp src/core/RealtimeMemory.cpp
src/gui/shell/CpuDiagnosticsDialog.cpp`).

1. `cmake --build build --target zene RealtimeMemoryTest AudioDeviceDiagnosticsTest CpuDiagnosticsDialogTest NoteStartAllocationTest -j4 > logs/build-1b.log 2>&1`
   - EXIT=0.
   - `build-1.log` first gave EXIT=2, only because `ControlCommandsSnapshot` is not a build target; it is a script test.
2. `cd build/tests && ctest -R "RealtimeMemoryTest|AudioDeviceDiagnosticsTest|CpuDiagnosticsDialogTest|NoteStartAllocationTest|ControlCpuDiagnostics|ControlDeviceDiagnostics|ControlCommandsSnapshot" --output-on-failure > logs/test-1.log 2>&1`
   - EXIT=0, "100% tests passed out of 7".
3. `git diff -- $PRODUCT > logs/fix.patch && git apply -R logs/fix.patch`
   - EXIT=0 and EXIT=0. The patch is 575 lines.
   - The new files were made visible to `git diff` with `git add -N`.
4. `cmake --build build --target zene AudioDeviceDiagnosticsTest CpuDiagnosticsDialogTest -j4 > logs/build-2.log 2>&1`
   - EXIT=0.
5. `cd build/tests && ctest -R "AudioDeviceDiagnosticsTest|CpuDiagnosticsDialogTest" --output-on-failure > logs/test-2.log 2>&1`
   - **EXIT=8 (RED)**: "0% tests passed, 2 tests failed out of 2".
   - `FAIL! : lmms::AudioDeviceDiagnosticsTest::reportsTheMemoryLockPolicy() '!memory.isEmpty()' returned FALSE. (audio_device has no memory_lock)`, at `AudioDeviceDiagnosticsTest.cpp(238)`.
   - `FAIL! : CpuDiagnosticsDialogTest::theDeviceTableShowsTheCommandsDeviceState() '!memorySummary.isEmpty()' returned FALSE. (audio_device has no memory_lock summary)`, at `CpuDiagnosticsDialogTest.cpp(480)`.
6. `git apply logs/fix.patch`
   - EXIT=0.
7. `cmake --build build --target zene RealtimeMemoryTest AudioDeviceDiagnosticsTest CpuDiagnosticsDialogTest NoteStartAllocationTest -j4 > logs/build-3.log 2>&1`
   - EXIT=0.
8. The same 7-test ctest as step 2 > `logs/test-3.log`
   - **EXIT=0 (GREEN)**: "100% tests passed out of 7".
9. After the slot rename, a wider family run:
   - `cmake --build build --target zene AllocationProbeTest AudioEngineTeardownTest AudioEngineNullRenderTest AudioEngineProfilerTest NoteStartAllocationTest RenderJobQueueTest TrackSynthesisLoadTest AudioDeviceDiagnosticsTest RealtimeMemoryTest SamplePlayHandleRetireTest CpuDiagnosticsDialogTest -j4` gave EXIT=0 (`logs/final-build.log`).
   - `ctest -R "RealtimeMemory|AudioDeviceDiagnostics|CpuDiagnostics|NoteStartAllocation|ControlCpuDiagnostics|ControlDeviceDiagnostics|ControlCommandsSnapshot|AudioEngine|NotePlayHandle|RenderJobQueue|TrackSynthesisLoad|SamplePlayHandleRetire|AllocationProbe" --output-on-failure -j4` gave EXIT=0, "100% tests passed out of 14" (`logs/final-test.log`).
   - DeepSeek ran this. The log folder was read-only in its sandbox, so it wrote the logs to `.../r3/delegate/01-deepseek/tmp/`, and I copied them into `logs/`.
10. `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-*.log 2>&1`
    - EXIT=0, every row PASS. See the Self-check section.

## 5. After the fix, on this host (the caveat, measured)

Same cold sequence with the fixed binary: `fault_probe2.py cold fixcold{1,2,3} 5 8`, each EXIT=0. I re-derived the
figures in this session.

| run | render-thread majflt across the pageout | late periods |
|---|---|---|
| fixcold1 | 0 → 596 | 0 |
| fixcold2 | 0 → 640 | 1, (1, 8309, false) |
| fixcold3 | 0 → 627 | 0 |

- The pageout helper's own failure count rose from 1 to 24 per run. These are the 24 locked regions refusing to be paged
  out, so the lock holds.
- The render thread's faults barely change, because its code and the other data it touches are not inside 8 MB.
- 1 of 3 cold runs is still late, against 3 of 3 before. That is too few runs to claim an improvement.
- On a host whose memlock limit covers the process, the policy chooses "all" (`mlockall` with `MCL_FUTURE`). That path
  is proven by the seam tests only, because this host cannot take it.

## 6. GUI evidence

- Driver: `cd logs/shot && QT_QPA_PLATFORM=offscreen python3 -I drive2.py > drive2.out 2>&1` gave EXIT=0. zene quit
  through `control.quit` with exit 0.
- What it did:
  - launched `build/zene` through `tests/control_socket_harness.py`;
  - added a TripleOscillator track, played 1.5 s and stopped;
  - triggered the real header CPU readout action `cpuDiagnosticsAction`.
- The control socket has no command to open the dialog, so a scratch Qt `LD_PRELOAD` shim (`logs/shot/trigger.cpp`)
  calls `QAction::trigger()` on the GUI thread. That is the same code path as the user's click. It then scrolled the
  device table to the row.
- The control socket's `window.screenshot {"window": "active"}` returned the 900x1300 dialog:
  `logs/shot/cpu-diagnostics-memory-locked.png`, sha256
  `6059fdc7f5d63565352354581e4418d26043ed6cc1b03acab27fac1cb3dd3b72`.
- I viewed it. The audio-device table reads "Memory locked | render buffers only (limit 8 MB)", directly above "Engine
  late periods | 0".

## State sequence (AudioEngine.cpp changed)

`RealtimeMemoryTest::aRegionAddedAfterApplyIsLockedAtOnce` drives these states:
1. Policy applied with an 8 MiB limit on a 2 GiB process: mode render_buffers, nothing locked.
2. A 1 MiB region added: it is locked at once (1 range, 1 MiB).
3. A 16 MiB region added: it is skipped (over the budget) and not locked.
4. `current()` reports `lockedBytes` 1 MiB, `regionsLocked` 1, `regionsSkipped` 1, and `lockAll` called 0 times.

The live engine follows the same sequence: the input buffers registered in `AudioEngine::AudioEngine` after
`Engine::init` applied the policy are the "added after apply" regions (`regions_locked: 24` in `drive2.out`).

## Other findings

- The control socket cannot open the CPU diagnostics window, or trigger a QAction by objectName. GUI evidence for
  windows like this one needs an in-process trigger.
- `new SamplePlayHandle` (`src/tracks/SampleTrack.cpp:222`) still allocates on the render thread at each sample clip's
  start. This is upstream behaviour, recorded as needing an engine pool (`docs/m0-blocker-fixes-2026-10-08/B-realtime.md`,
  items 5414 and 5127). It is not changed here.
- A sweep use, `b-drum-pad-effects-chain`, logged 17 late periods while stopped in the same run. That fits the same
  swap mechanism, but I did not measure it.
- Each engine created after `apply()` registers and locks its input buffers again. In a test process that creates
  engines repeatedly, the budget slowly fills, and later regions are counted as skipped. This is harmless, and the
  product creates one engine.

Delegation:
- Sonnet (4 starts):
  - the warm fault measurement and the profiler code survey;
  - the cold pageout measurement;
  - the memory-lock implementation and its tests, to my design. I reviewed the diff, found the worker-start ordering
    race, and moved `apply()` myself;
  - the GUI screenshot through the trigger shim.
- Haiku (2 starts): the green/red/green proof run, and the after-fix cold measurement.
- DeepSeek (1 call): the wider rebuild and the 14-test family run.
- I verified every figure quoted above against the logs or sample files myself.
- Earlier rounds: round 1 used one Sonnet investigation; round 2 used Sonnet for the allocation test and Haiku for its
  mutation check.

## Round 4 re-verification (this session, r4 logs)

The product fix above was already on this branch. This round re-ran its proof in the r4 log folder
(`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-open-cpu-diagnostics-from-the-he-3b4bd1c257a9.r4/logs`)
so every claim below was seen in this session:

- Fault attribution re-derived from the round-3 sample summaries into
  `fault-attribution-rederived.json` (r4 logs, EXIT=0): warm1-warm4 render-thread majflt 0 with no late
  periods; cold1/cold2/cold3/coldstop1 render-thread majflt 603, 613, 614, 602 in their late-period
  intervals (8261, 11954, 7585, 7644 us, all stopped); fixcold1-3 render majflt 596, 640, 627 with late
  periods 0, 1 (8309 us), 0. The 8 MB limit caveat in section 1 still applies.
- `cmake --build build --target zene RealtimeMemoryTest AudioDeviceDiagnosticsTest CpuDiagnosticsDialogTest
  NoteStartAllocationTest -j4` EXIT=0 (`build-1.log`); the 7-test family ctest EXIT=0 (`test-1.log`).
- Red: `git diff 8e48d6bd35 HEAD -- <product files> > logs/fix.patch` EXIT=0 (575 lines);
  `git apply -R logs/fix.patch` EXIT=0; rebuild EXIT=0 (`build-3-red.log`); ctest EXIT=8
  (`test-2-red.log`): `reportsTheMemoryLockPolicy` FAILED with "audio_device has no memory_lock" and
  `theDeviceTableShowsTheCommandsDeviceState` FAILED with "audio_device has no memory_lock summary".
- Green: `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0 (`build-4-green.log`); the same 7-test
  family ctest EXIT=0 (`test-3-green.log`).
- Fresh GUI screenshot: `QT_QPA_PLATFORM=offscreen python3 -I drive2.py` in `logs/shot/` EXIT=0; the
  live `memory_lock` is render_buffers, limit 8388608, locked 6760448, regions_locked 24
  (`shot/memory_lock.json`), and `shot/cpu-diagnostics-memory-locked.png` (sha256
  `f7994bd308d99bf7bb7be5df7914caea192ef002c3608b55060af6f470acf366`) shows "Memory locked | render
  buffers only (limit 8 MB)" directly above "Engine late periods | 0". I opened the image this session.
- `feature_check.py` EXIT=0 before this report edit (`gates-1.log`); rerun after the edit is recorded
  in the same folder.

## Self-check
- **Round 2 bounce ("test-proves-nothing"):** addressed.
  - The misses are now attributed by measurement: render-thread major faults after a pageout, against a warm control
    with zero faults and zero late periods (section 1).
  - The fix is at that cause (section 2), with a red/green regression (section 4).
  - The round-2 test's claim is narrowed in its name and comment to what it shows: no allocation or free per rendered
    period.
- **ASK "regression test fails with the product change reverted and passes with it":**
  - `git apply -R logs/fix.patch` (EXIT=0), then `cmake --build ...` (EXIT=0), then ctest (EXIT=8):
    `reportsTheMemoryLockPolicy` and `theDeviceTableShowsTheCommandsDeviceState` both FAILED, with
    "audio_device has no memory_lock" (`test-2.log`).
  - `git apply logs/fix.patch` (EXIT=0), then rebuild (EXIT=0), then ctest (EXIT=0, 7 of 7 passed, `test-3.log`).
- **ASK "test is deterministic":**
  - The regression slot reads the policy result that `Engine::init` computed synchronously, and compares it with the
    host's own getrlimit and VmSize.
  - `regions_locked >= 2` counts the input buffers, which are locked synchronously in the AudioEngine constructor, not
    the asynchronously started threads.
  - RealtimeMemoryTest injects the limit, VmSize and lock results through the `System` seam.
  - There is no clock, sleep or second thread. One theoretical edge: the test reads VmSize later than the product did.
    That only matters on a host whose limit sits within a few MB of VmSize plus 256 MiB.
- **ASK "fix at the cause and complete; callers and siblings checked":**
  - Every path that starts render work is covered:
    - `Engine::init` is the only caller of `startProcessing` at engine start;
    - the workers are started in the `AudioEngine` constructor (`AudioEngine.cpp:556`), and `apply()` now precedes
      it;
    - the render thread of the in-tree Dummy backend is covered.
  - The `NotePlayHandleManager` sibling `extend()` is deliberately excluded, because it runs on the render thread.
  - The callback backends' library-owned threads, and the absent BufferManager pool, are listed as not covered.
  - The report's consumers both show the row: the `mixer.cpu_load` reply and the CPU diagnostics window.
  - The command description text is unchanged; ControlCommandsSnapshot passed (`final-test.log`).
- **ASK "no collateral damage":**
  - No project or saved data format changed. The reply only gained a key, and ControlCpuDiagnostics and
    ControlDeviceDiagnostics passed.
  - The policy cannot make an allocation fail: `MCL_FUTURE` is used only when the limit is unlimited or covers the
    process plus 256 MiB.
  - Under a limit, a region that does not fit is skipped and counted, never forced.
  - Off Linux nothing is locked.
  - The 14-test engine family passed (`final-test.log`), including AudioEngineTeardownTest, RenderJobQueueTest and
    NoteStartAllocationTest.
- **ASK "ALREADY-FIXED / FALSE-POSITIVE evidence":** not this verdict.
- **Realtime:** nothing new runs per period. Stack locking happens once at thread start, and the rest on the control
  thread (section 2).
- **No skips:** RealtimeMemoryTest has no QSKIP, QEXPECT_FAIL or sleeps (fff search: 0 matches).
- **Gates:** `feature_check.py` gave EXIT=0 (`logs/gates-2.log`). Every row PASSed: fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item
  in your files") and file-length ("no new item in your files").
- **Proof manifest:** `logs/proof.json` holds:
  - a regression-test artifact;
  - a test artifact (RealtimeMemoryTest);
  - a screenshot artifact with its sha256;
  - a state-sequence artifact;
  - log artifacts for the fault measurements.
- **Scratch:** the `work/` directories under the log folder were removed. The probe scripts, shims and sample files stay
  in the log folder as evidence. Nothing was written under /tmp.
