FIXED

# cluster new-p15-232: Vestige retains MIDI events while no plugin is loaded

## Verdict: REAL, fixed

Evidence on the base commit 3f0657056d:
- `plugins/Vestige/Vestige.cpp:448` `handleMidiEvent()` pushes every event into `m_midiHandoff` (and records refusals in `m_midiOverflow`) whether or not `m_plugin` is set.
- `plugins/Vestige/Vestige.cpp:398-401` `processImpl()` returned `ProcessStatus::Continue` when `m_plugin == nullptr` before the `drainMidi()` call at :405, so the queue kept those events.
- `plugins/Vestige/Vestige.cpp:507-510` `closePlugin()` deleted the plug-in but left the queue and the owed overflow cuts in place; `loadFile()` (:362-363) then assigned the new plug-in, whose first `processImpl()` drained the stale events into it.
- The red run (below) shows it: after a period with no plug-in, and after `closePlugin()`, the queue still delivers the events/cuts.

## Fix

`VestigeInstrument::discardPendingMidi()` (new private helper, `plugins/Vestige/Vestige.h`, defined after `closePlugin()` in `Vestige.cpp`) drains the hand-off queue and its overflow cuts into no-op callbacks. It is called:
- in `processImpl()`'s no-plug-in branch (audio thread, under `processLock()`);
- in `closePlugin()` after `m_plugin` is cleared, under `m_pluginMutex` (covers destruction, reload and replacement);
- in `loadFile()` under `m_pluginMutex` just before the new plug-in is assigned (covers events queued between a close and the new load, e.g. while the engine is not processing).

Concurrency: the queue is multi-producer / single-consumer. Every caller holds `m_pluginMutex`, and `processImpl()` only runs after `processLock()` acquired the same mutex (`include/AudioPlugin.h:166`, `:266`), so the consumer role stays exclusive and the mutex orders consumer-private state between threads. Producers (`handleMidiEvent`) are unchanged and lock-free. Local TSan does not run on this box; this is reasoned from the design.
Realtime: the drain is the existing bounded, allocation-free `drainMidi()` with capture-less lambdas: no allocation, lock, wait or logging. The helper is declared in `tests/rt-safety-scope.txt` and `RtSafetySweep` passes.
No saved data, commands or undo are touched. Behaviour with a loaded plug-in is unchanged.

Siblings checked: ZynAddSubFx (`plugins/ZynAddSubFx/ZynAddSubFx.cpp:387`) and Carla (`plugins/CarlaBase/CarlaMidiHandoff.h:80`) always have a local/remote plug-in or host when they drain, so neither has a no-plug-in early return.

## Regression test

`tests/src/plugins/VestigeMidiHandoffTest.cpp`: `aNoteQueuedWithoutAPluginIsDiscarded` (a note queued with no plug-in, then one `processImpl()` period: nothing may remain) and `closingThePluginDiscardsPendingMidi` (a note plus an overflowed queue on channel 7, then `closePlugin()`: no events and no cuts may remain). Deterministic: there is no timing or threading; the test calls `processImpl()` directly.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-232.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target VestigeMidiHandoffTest -j4 > logs/01-build-red.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R '^VestigeMidiHandoffTest$' --output-on-failure > logs/02-test-red.log 2>&1` | 8 (7 passed, 2 failed: the two new tests) |
| GREEN build | `cmake --build build --target zene vestige VestigeMidiHandoffTest -j4 > logs/03-build-green.log 2>&1` | 0 |
| GREEN test | `ctest -R '^VestigeMidiHandoffTest$' --output-on-failure > logs/04-test-green.log 2>&1` | 0 |
| Family | `ctest -R 'Vestige\|MidiHandoff\|RtSafety\|rtsafety\|RealtimeSafety' --output-on-failure > logs/05-test-family.log 2>&1` | 8: VestigeMidiHandoffTest, RtSafetySweep and RtSafetySelfTest passed; MidiHandoffQueueTest, CarlaMidiHandoffTest and Lv2MidiHandoffTest were "Not Run" because their executables are not built in this tree. They do not include the changed files. |
| 4b revert | `git diff -- plugins/Vestige/Vestige.cpp plugins/Vestige/Vestige.h > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build | `cmake --build build --target VestigeMidiHandoffTest -j4 > logs/06-build-reverted.log 2>&1` | 0 |
| 4b test (no fix) | `ctest -R '^VestigeMidiHandoffTest$' --output-on-failure > logs/07-test-reverted.log 2>&1` | 8 (the 2 new tests FAIL) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene VestigeMidiHandoffTest vestige -j4 > logs/08-build-reapplied.log 2>&1` | 0 |
| 4b test (fix) | `ctest -R '^VestigeMidiHandoffTest$' --output-on-failure > logs/09-test-reapplied.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/10-feature-check.log 2>&1` | 0 |

Gate table (from `10-feature-check.log`):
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
```

Registration: `tests/upstream-modifications.txt` has new lines for `plugins/Vestige/Vestige.cpp`, `plugins/Vestige/Vestige.h` and `tests/rt-safety-scope.txt`. The test file is already listed in `tests/fork-sources.txt:3572`.

Delegation: Sonnet wrote the two regression tests and ran the RED build and test. Haiku ran the GREEN build, the family ctest, the 4b revert/re-apply builds and tests, and the gate. I diagnosed the bug, designed and wrote the fix, the registration and the rt-scope line, and reviewed every diff and log.

## Other findings
- `MidiHandoffQueueTest`, `CarlaMidiHandoffTest` and `Lv2MidiHandoffTest` are registered in ctest but not built in this build tree ("Not Run").
