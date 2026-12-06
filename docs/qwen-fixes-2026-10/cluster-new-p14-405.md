FIXED — cluster new-p14-405: zero-input routing left the previous block in a dynamic in-place processor's buffer

## Finding

`AudioPortsRouter::send()` (the planar overload) returned on `in().channelCount() == 0` **before** clearing
the processor buffer. For an in-place processor the buffer `send()` writes is the same buffer the processor
reads, and an in-place buffer is `max(inputs, outputs)` channels wide, so a dynamic port layout that drops the
runtime input count to zero while the outputs stay handed the processor the block routed last period instead
of silence.

## Evidence (before the fix, base 3436a808b)

| Location | Code / fact |
| --- | --- |
| `include/AudioPorts.h:431` (before) | `if (m_ap->in().channelCount() == 0) { return; }` — first statement after the assert |
| `include/AudioPorts.h:439-444` (before) | the only clear of the buffer: `std::fill_n(outPtr, out.frames(), SampleT{});`, executed inside the per-output-channel routing loop, i.e. only after the guard |
| `include/AudioPorts.h:840-843` | `processNormally()` calls `send(coreInOut, processorInOut)` for an in-place processor whenever `if constexpr (settings.inputs != 0)`; with `inputs == DynamicChannelCount` that is always true, so the runtime count is the only thing the guard can see |
| `include/PluginAudioPorts.h:154-156` | `inputOutput()` returns `{m_accessBuffer.data(), m_channels, m_frames}` — the same storage is the processor's input and output |
| `include/PluginAudioPorts.h:164-195` | `updateBuffers()` allocates `std::max(channelsIn, channelsOut)` channels (`:169`), `resize(totalSamples)` (`:173`), and sets `m_channels = channelsOut` (`:192`). Going 2 in → 0 in with 2 out keeps the allocation size, so the previous block's samples survive the update |
| `include/PluginAudioPorts.h:139-141` | the static_assert explicitly allows an in-place buffer with dynamic in/out counts |
| `src/core/AudioPortsModel.cpp:225-297` | `setChannelCounts()` → `setProcessorChannelCountsImpl()` → `bufferPropertiesChanging(inCount, outCount, frames)`: the runtime reconfiguration path the finding describes |
| `src/core/RemotePlugin.cpp:722`, `:1206` | product code that drives `setChannelCounts()` from a hosted plug-in's reported port layout |
| `src/core/AudioPortsModel.cpp:563`, `:604-606` | a fresh 2×2 model sets pins (0,0) and (1,1), which is what the regression exploits to route 0.5 into both processor channels |

Siblings checked:

- `include/AudioPorts.h:643` — the **interleaved** `send()` overload has the same-looking guard, but its
  runtime count cannot be zero on a reachable call: `Validate` (`include/AudioPortsSettings.h:190-195`) only
  allows interleaved settings with static 0 or 2 channel counts, and `processNormally()` never calls `send()`
  when `settings.inputs == 0`. Left untouched.
- `include/AudioPorts.h:504` — planar `receive()` returns on `out().channelCount() == 0`; that guard is the
  documented passthrough behaviour (the core bus keeps its own samples) and clears no processor buffer. Not
  part of this defect.
- `processWithDirectRouting()` — only reached for `sampleFrameCompatible()` (interleaved, static 0/2 counts)
  and guards its memcpy with the same compile-time check; no runtime zero-input case.

Verdict reasoning: the defect is in the shared routing helper, not in a caller. No in-tree processor today
combines `inplace = true` with `DynamicChannelCount` (CLAP is dynamic but non-in-place: `plugins/ClapEffect/ClapEffect.h:41-47`;
ClapInstrument likewise), so this is a latent-but-real contract violation of the public `PluginAudioPorts`
template: an in-place processor that loses its inputs must see silence, never the previous block. The
regression below proves it with a real `PluginAudioPorts`/`Router` instance.

## Fix

`include/AudioPorts.h:432-440` — the clear is hoisted above the zero-input guard and the duplicate inside the
routing loop is deleted:

```cpp
assert(m_ap->in().channelCount() != DynamicChannelCount);

// new-p14-405: clear the whole buffer before the zero-input guard below. ...
for (ch_cnt_t outChannel = 0; outChannel < out.channels(); ++outChannel)
{
    std::fill_n(out.bufferPtr(outChannel), out.frames(), SampleT{});
}

if (m_ap->in().channelCount() == 0) { return; }
```

The clear is bounded by the buffer's own `out.channels()`/`out.frames()`, never by the runtime input count,
so the in-place view (`max(in, out)` channels) is covered completely. Behaviour with a non-zero input count is
unchanged: the same samples are cleared exactly once, then the already-existing routing adds into them. No new
allocation, lock, log or Qt call on the audio path — the fill is a `std::fill_n` over pre-sized storage that
the function already performed. The interleaved overload and `receive()` are untouched.

## Regression test

`tests/src/core/PluginAudioPortsTest.cpp`:

- `:96-104` `DynamicInplacePlanar` = `{F32, interleaved=false, inputs=DynamicChannelCount, outputs=DynamicChannelCount, inplace=true, buffered=true}`, with `static_assert(Validate<...>{}(), ...)` at `:108`.
- `:394-460` `dynamicInplaceZeroInputClearsProcessorInput()`:
  `setChannelCounts(2, 2)`, `init()`, pins (0→0) and (1→1), route a 0.5 bus and assert the processor sees
  0.5 on both channels (normal path); then `setChannelCounts(0, 2)`, route a different bus and assert every
  sample of the 2-channel in-place view is `0.0` (`QVERIFY(allSilent)` at `:450`). Deterministic: one
  `Router::process()` call per phase, no timing, no threads.

Test matrix:

| Path | Covered by |
| --- | --- |
| normal routing (2 in, 2 out) | first phase of the new test asserts 0.5; `sendRoutesAllPinCombinations`, `receiveRoutesAllPinCombinations`, `planarInplaceBufferLifecycle` still pass |
| reconfiguration to zero inputs | second phase of the new test |
| allocation/exhaustion | untouched — `oversizedBufferRequestIsRejectedWithoutMutation` still passes |
| audio-thread constraints | clear is `std::fill_n` over already-allocated storage; no allocation, lock, wait, log or Qt call added |
| platforms | header-only body change, no new includes or API; built here with GCC/C++20; MSVC/Qt5 unaffected by construction |

## Proof that the test catches the bug (step 4b)

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-405.r7/logs/`.

RED before the fix (test present, product unchanged):

```
cmake --build build --target PluginAudioPortsTest -j4 > logs/build-red-1.log 2>&1      EXIT=0
cd build/tests && ctest -R '^PluginAudioPortsTest$' --output-on-failure > logs/test-red-1.log 2>&1   EXIT=8
  FAIL!  : PluginAudioPortsTest::dynamicInplaceZeroInputClearsProcessorInput() 'allSilent' returned FALSE. ()
  Loc: [../../tests/src/core/PluginAudioPortsTest.cpp(450)]
```

GREEN with the fix:

```
cmake --build build --target zene clapeffect clapinstrument lv2effect vst3effect ladspaeffect \
    PluginAudioPortsTest AudioPortsTest AudioPortsModelTest RemotePluginAudioPortsTest -j4 \
    > logs/build-green-1.log 2>&1                                                       EXIT=0
cd build/tests && ctest -R 'AudioPorts' --output-on-failure > logs/test-green-1.log 2>&1  EXIT=0
  100% tests passed, 0 tests failed out of 4  (AudioPortsModelTest, AudioPortsTest,
  PluginAudioPortsTest, RemotePluginAudioPortsTest; 32.92 s)
```

Mechanical proof (product diff only, test left in place):

```
cd <worktree> && git diff -- include/AudioPorts.h > logs/fix.patch                        EXIT=0
git apply -R logs/fix.patch                                                              EXIT=0
git diff --stat -- include/AudioPorts.h                                                  EXIT=0 (empty)
cmake --build build --target PluginAudioPortsTest -j4 > logs/build-red-2.log 2>&1         EXIT=0
cd build/tests && ctest -R '^PluginAudioPortsTest$' --output-on-failure > logs/test-red-2.log 2>&1  EXIT=8
  FAIL!  : PluginAudioPortsTest::dynamicInplaceZeroInputClearsProcessorInput() 'allSilent' returned FALSE. ()
  Loc: [../../tests/src/core/PluginAudioPortsTest.cpp(450)]
git apply logs/fix.patch                                                                 EXIT=0
git diff --stat -- include/AudioPorts.h        include/AudioPorts.h | 14 +++++++++++---  EXIT=0
cmake --build build --target PluginAudioPortsTest -j4 > logs/build-green-2.log 2>&1       EXIT=0
cd build/tests && ctest -R '^PluginAudioPortsTest$' --output-on-failure > logs/test-green-2.log 2>&1  EXIT=0
  100% tests passed, 0 tests failed out of 1
```

## Gates

```
cd /tmp && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1
EXIT=0
feature-check kads-new-p14-405 (base 3436a808b, 2 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace        exit 0
  PASS  no-tautology           exit 0
  PASS  doc-figures            exit 0
  PASS  complexity             no new item in your files
  PASS  file-length            no new item in your files
RESULT: PASS
```

## Registration

No registration change was needed: `include/AudioPorts.h` is already listed at
`tests/fork-sources.txt:1033` and `tests/src/core/PluginAudioPortsTest.cpp` at `tests/fork-sources.txt:3138`.
No new files, no control commands, no undo changes, no `src/core/Song*`/`/Record`/`/Undo`/`/Transport`/
`/Take`/`AudioEngine*` change.

## Self-check

Answers to the completion check's five ASK items (`submit_check.py`, `logs/submit-1.log`: 5/5 checks PASS,
`RESULT: PASS - submit`):

1. **The regression test fails with the product change reverted and passes with it.**
   Reverted: `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0, `ctest -R '^PluginAudioPortsTest$'`
   **EXIT=8** — `FAIL! : PluginAudioPortsTest::dynamicInplaceZeroInputClearsProcessorInput() 'allSilent'
   returned FALSE. ()`, `Loc: [../../tests/src/core/PluginAudioPortsTest.cpp(450)]` (`logs/test-red-2.log`).
   Restored: `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0, same ctest **EXIT=0** — `100% tests passed,
   0 tests failed out of 1` (`logs/test-green-2.log`). The first RED run against the untouched base is the
   same failure (`logs/test-red-1.log`, EXIT=8).
2. **The test is deterministic.** No wall-clock timing, sleeps, threads, sockets or file I/O: one synchronous
   `Router::process()` call per phase with injected values — channel counts `(2,2)` then `(0,2)`, pins
   `(0→0)` and `(1→1)`, constant bus samples 0.5 (phase 1) and 0.25/−0.25 (phase 2), and the frame count read
   once from `Engine::audioEngine()->framesPerPeriod()`. Assertions read `inOut.sample(c, f)` and
   `inOut.channels()`; the only seam is the router's own `process()` entry point. Four runs this session
   (RED twice at EXIT=8, GREEN twice at EXIT=0, the family run included) gave identical results.
3. **The fix is at the cause and complete.** `send()` has exactly one caller, `processNormally()`
   (`include/AudioPorts.h:842`); `processWithDirectRouting()` never calls it. Siblings checked and left as
   they are: the interleaved `send()` guard (`:643`) cannot see a zero runtime input count because
   interleaved settings require static 0/2 counts (`include/AudioPortsSettings.h:190-195`) and
   `processNormally()` skips `send()` entirely when `settings.inputs == 0`; the planar `receive()` zero-output
   guard (`:504`) is the documented passthrough and clears no processor buffer. Test coverage spans planar
   static (1×1, 4×4), interleaved in-place (2×2), dynamic non-in-place and dynamic in-place.
4. **No collateral damage.** With a non-zero input count the same samples are cleared exactly once and then
   routed, so the output is bit-identical to before; only the zero-input case changes, from stale to silence.
   No file format, XML node, saved value, command or limit was touched, so old projects and saved data load
   exactly as before, and no new check can reject a caller. The whole ctest family passes
   (`logs/test-green-1.log`, EXIT=0: AudioPortsModelTest, AudioPortsTest, PluginAudioPortsTest,
   RemotePluginAudioPortsTest).
5. **ALREADY-FIXED / FALSE-POSITIVE do not apply.** The verdict is FIXED: before the change the guard at
   `include/AudioPorts.h:431` returned before the function's only clear (then at `:443-444`), and the RED run
   above reproduced the stale samples.

- **Realtime / undo / commands** — the clear is the same `std::fill_n` moved earlier; no allocation, lock,
  wait or log added; no undo or control-command change.
- **Gates** — feature_check `RESULT: PASS`, EXIT=0, all 8 gates PASS (`logs/gate-2.log`, 3 changed files).

## Other findings

- A processor with `settings.inputs == 0` known at compile time never calls `send()` at all
  (`include/AudioPorts.h:840`), so its in-place view (`max(0, outputs)` channels) can still hold the previous
  block. That is a different path from this finding (no runtime change, no in-tree processor uses it) and was
  left alone.
- `include/PluginAudioPorts.h:55` describes the `PluginAudioPortsBuffer<settings, false, false>` specialization
  (non-interleaved, **non**-in-place) as "dynamically in-place". Comment only; not changed.
