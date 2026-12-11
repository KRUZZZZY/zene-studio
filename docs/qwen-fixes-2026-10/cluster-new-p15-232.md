FIXED

# cluster new-p15-232: Vestige retains MIDI events while no plugin is loaded

new-p15-232: FIXED

## Verdict: REAL, fixed (round 3: producer gate on top of round 1's discards)

Evidence on the base commit 3f0657056d:
- `plugins/Vestige/Vestige.cpp:448`: `handleMidiEvent()` pushed every event into `m_midiHandoff` (and recorded refusals in `m_midiOverflow`) whether or not `m_plugin` was set.
- `plugins/Vestige/Vestige.cpp:398-401`: `processImpl()` returned when `m_plugin == nullptr`, before the `drainMidi()` call, so the queue kept those events.
- `plugins/Vestige/Vestige.cpp:507-510`: `closePlugin()` deleted the plug-in but left the queue and the owed overflow cuts in place. `loadFile()` then assigned the new plug-in, and its first `processImpl()` drained the stale events into it.

### Why round 1 (da03cbc7bf) was not complete

Round 1 discarded the queue in `processImpl()` with no plug-in, in `closePlugin()` and in `loadFile()` before construction. Producers still pushed at any time, which left two holes:
1. **Load window.** `loadFile()` holds `m_pluginMutex` while `new VstInstrumentPlugin(...)` starts the remote plug-in, which takes a long time. `processImpl()` only runs after `processLock()` (`tryLock`) succeeds, so nothing drains during that time. MIDI from the input, GUI or audio thread queued after the discard reached the new plug-in on its first period. The red run of `aPublishedPluginReceivesOnlyMidiSentAfterPublication` shows this: 2 events were delivered where 1 was expected.
2. **Producer in flight.** A producer that reserved a slot before a discard but published it afterwards slipped past the drain, which stops at an unpublished slot.

## Fix (`plugins/Vestige/Vestige.h`, `plugins/Vestige/Vestige.cpp`; `include/MidiHandoffQueue.h` is unchanged)

- New members: `std::atomic<bool> m_midiAccepting{false}` and `std::atomic<std::uint32_t> m_midiProducersInFlight{0}` (`Vestige.h:140-143`). The gate starts closed, so MIDI sent before the first load is dropped where it is produced.
- `produceMidi()` (`Vestige.cpp:475`) is now the only producer entry. `handleMidiEvent()` (:467) and both pushes in the view's `noteOffAll()` (:917, :931) go through it. It increments the in-flight count (seq_cst), pushes with `pushOrRecord()` only if the gate is open (seq_cst load), then decrements (release). It takes no lock, allocates nothing and does not log.
- `closeMidiGate()` (:491) closes the gate (seq_cst store), yields until no producer is in flight (acquire), then runs `discardPendingMidi()`. `closePlugin()` calls it at the top of its locked section, before `delete m_plugin` (:559), and keeps round 1's discard after the delete. `loadFile()` calls it under `m_pluginMutex` before `new VstInstrumentPlugin` (:366), replacing round 1's bare discard there.
- `publishLoadedPlugin()` (:506) runs `discardPendingMidi()` as a backstop, then opens the gate (release). `loadFile()` calls it under `m_pluginMutex` only on the success path, after `failed()` was false and `createUI`/`showUI`/`setName` are done, right before the unlock (:389). A failed load goes through `closePlugin()` and leaves the gate closed.
- Round 1's discard in `processImpl()`'s no-plug-in branch stays as a backstop.

**Concurrency** (reasoned from the design; local TSan does not run on this box). The gate is a Dekker handshake with seq_cst on both sides: the producer does `fetch_add(inFlight)` then `load(accepting)`, and the closer does `store(accepting=false)` then `load(inFlight)`. Either the producer sees the closed gate and pushes nothing, or the closer sees the producer in flight and waits for its release decrement. Once the closer's acquire load reads 0, every push that passed the gate is visible, so the discard that follows empties the queue, and no later producer can pass the closed gate. The discards run under `m_pluginMutex`, so they never race the consumer `processImpl()`, which runs under `processLock()` on the same mutex.

**Deadlock and realtime.** Producers never take `m_pluginMutex`, so `closeMidiGate()` waiting while holding it cannot deadlock, and each wait lasts one bounded push. `closeMidiGate()` and `publishLoadedPlugin()` run only on the GUI/loader thread (`closePlugin()`, `loadFile()`). The audio-thread path gains two atomic RMWs and an atomic load, with no lock, allocation or logging. `produceMidi`, `closeMidiGate` and `publishLoadedPlugin` are declared in `tests/rt-safety-scope.txt`, and `RtSafetySweep` passes.

**Siblings and callers.** `m_plugin` is assigned only at `Vestige.cpp:367` (`loadFile`) and :561 (`closePlugin`). `closePlugin()` is called from the destructor, `reloadPlugin()`, `loadFile()`'s replace path and its failed-load path. Every producer (`handleMidiEvent`, `noteOffAll`) goes through `produceMidi()`; I searched for `pushOrRecord` in `plugins/Vestige/`.

**No collateral damage.** Save and load code, file formats, commands and undo are untouched. With a loaded plug-in, MIDI flows as before; all the existing hand-off tests still pass. The one behaviour change is that MIDI is dropped while no plug-in is published, which is the bug's requested fix.

## Regression tests (`tests/src/plugins/VestigeMidiHandoffTest.cpp`)

- `midiSentWhileNoPluginIsPublishedIsDroppedWhereItIsProduced`: after `closePlugin()`, a note-on and a click on "Turn off all notes" must leave `enqueued() == consumed()` and nothing to drain.
- `aPublishedPluginReceivesOnlyMidiSentAfterPublication`: `closePlugin()`, then a note arrives during the "load" (key 50). The plug-in is published, then a note arrives after (key 51). Exactly one event (key 51) may be delivered.
- `acceptMidiAsIfLoaded(auto&)` publishes the instrument the way a successful `loadFile()` does. The existing slots that model a loaded plug-in call it first; no existing assertion was changed. It is a template with an `if constexpr (requires ...)` check, so the test file also builds against the reverted product for the 4b proof.

The tests are deterministic: no threads, sleeps or clocks. They call the producers, `closePlugin()` and `drain()` directly, and the engine's audio device is stopped in `initTestCase()`. No test can drive a real VST load: there is no VST binary in the test environment. The test models the load's close-then-publish sequence through the same helpers `loadFile()` calls. Waiting on a producer in flight would need a second thread, so that part of the handshake is argued from the design above rather than tested.

## Commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-232.r3/logs`, `L` below)

| Step | Command | EXIT |
|---|---|---|
| Build (fix) | `cmake --build build --target VestigeMidiHandoffTest -j4 > $L/build-1.log 2>&1` | 0 |
| Test (fix) | `cd build/tests && ctest -R VestigeMidiHandoff --output-on-failure > $L/test-1.log 2>&1` | 0 |
| 4b revert | `git diff -- plugins/Vestige/Vestige.cpp plugins/Vestige/Vestige.h > $L/fix.patch && git apply -R $L/fix.patch` | 0 |
| RED build | `cmake --build build --target VestigeMidiHandoffTest -j4 > $L/build-2-red.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R VestigeMidiHandoff --output-on-failure > $L/test-2-red.log 2>&1` | 8: `FAIL!` for `midiSentWhileNoPluginIsPublishedIsDroppedWhereItIsProduced` ("MIDI produced while no plug-in is published entered the queue") and `aPublishedPluginReceivesOnlyMidiSentAfterPublication` (`Actual (delivered.events.size()): 2`), `Totals: 9 passed, 2 failed, 0 skipped` |
| 4b re-apply | `git apply $L/fix.patch` | 0 |
| GREEN build | `cmake --build build --target VestigeMidiHandoffTest -j4 > $L/build-3-green.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R VestigeMidiHandoff --output-on-failure > $L/test-3-green.log 2>&1` | 0 (`100% tests passed out of 1`) |
| Header users | `cmake --build build --target zene vestige -j4 > $L/build-4-zene.log 2>&1` | 0 |
| Family | `cd build/tests && ctest -R "Vestige\|MidiHandoff\|RtSafety" --output-on-failure > $L/test-4-family.log 2>&1` | 8: `VestigeMidiHandoffTest`, `RtSafetySweep` and `RtSafetySelfTest` passed. `MidiHandoffQueueTest`, `CarlaMidiHandoffTest` and `Lv2MidiHandoffTest` are "Not Run" because their executables are not built in this tree. They do not include the changed files; `MidiHandoffQueue.h` is unchanged. |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-1.log 2>&1` | 0 |

Gate table (`gates-1.log`):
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

Registration: in `tests/upstream-modifications.txt`, the `plugins/Vestige/Vestige.cpp` and `Vestige.h` reasons now describe the gate. `tests/rt-safety-scope.txt` declares `produceMidi`, `closeMidiGate` and `publishLoadedPlugin`. The test file is already listed in `tests/fork-sources.txt`.

Delegation: Sonnet implemented my gate design in Vestige.h/.cpp, wrote the test changes and registrations I specified, and ran the first build and test. Haiku ran the 4b revert/red/re-apply/green builds and tests, the zene/vestige build, the family ctest and the gates. I re-diagnosed why round 1 was incomplete, designed the fix and the tests, reviewed every diff, checked the logs' FAIL!/Totals/RESULT lines myself, and wrote this report and the manifest. DeepSeek was not needed.

Earlier rounds: round 1 (r1 logs) committed `da03cbc7bf` with the discards and the tests `aNoteQueuedWithoutAPluginIsDiscarded` and `closingThePluginDiscardsPendingMidi`, which still pass. Round 2 re-verified that commit without code changes and was sent back for the load-window and in-flight holes described above.

## Self-check
- **Fails without the fix, passes with it:** with only `plugins/Vestige/Vestige.cpp` and `Vestige.h` reverted to round 1, the test gave EXIT 8 with the two new slots `FAIL!` (`test-2-red.log`, `Totals: 9 passed, 2 failed`). Re-applied, it gave EXIT 0 (`test-3-green.log`).
- **Deterministic:** no QSKIP, QEXPECT_FAIL, threads, sleeps or wall-clock time; the inputs are direct calls on the instrument.
- **Complete at the cause:** every producer goes through the gate, and every path that clears or sets `m_plugin` closes it first. Only a successful load opens it. See "Siblings and callers".
- **Realtime:** the audio-thread additions are atomics only. The waiting loop is on the GUI thread, and `RtSafetySweep` passes.
- **Complexity and length:** the gates report no new complexity or file-length item. The new functions are 3-6 statements each.
- **No collateral damage:** old projects and saved data load as before. `loadSettings()` and `saveSettings()` are untouched; `loadSettings()` reaches the gate only through `loadFile()`, which publishes a plug-in that loaded. No limit or check that could refuse other callers was added: the queue capacity and the overflow cuts are unchanged. No control command or undo step was added.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable. The verdict is FIXED, and the red run shows the bug on round 1's code.

## Other findings
- `MidiHandoffQueueTest`, `CarlaMidiHandoffTest` and `Lv2MidiHandoffTest` are registered in ctest but not built in this build tree ("Not Run").
