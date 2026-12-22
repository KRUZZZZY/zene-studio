FIXED

## Verdict: REAL, fixed at the lifetime cause

Evidence in the pre-fix tree:

- `plugins/VstEffect/VstEffect.cpp:142` constructs the VST2 host with the
  effect-owned ports: `new VstPlugin(plugin, audioPorts().controller())`.
- `plugins/VstEffect/VstEffectControlDialog.h:68` holds that plug-in in a
  `QSharedPointer<VstPlugin> m_plugin`, assigned from the effect in
  `plugins/VstEffect/VstEffectControlDialog.cpp:61`, so the dialog can keep
  the plug-in alive after the effect is destroyed.
- The ports live in the effect: `include/AudioPlugin.h:206` (instrument) and
  `:367` (effect) declare `AudioPortsT m_audioPorts;`, so destroying the
  effect destroys the `RemotePluginAudioPortsController` sub-object
  (`include/RemotePluginAudioPorts.h:45`, returned by `controller()` at
  `:107-110`).
- Pre-fix, `RemotePlugin` kept only a raw `RemotePluginAudioPortsController*
  const m_audioPorts` (pre-fix `include/RemotePlugin.h:476`) and its
  destructor unconditionally called `m_audioPorts->disconnectBuffers()`
  (pre-fix `src/core/RemotePlugin.cpp:218`); the same raw pointer was
  dereferenced for `activate()` and for channel-count resizes. A plug-in
  that outlives its controller therefore dereferences freed ports in its
  destructor and in any later plug-in/UI/settings operation.
- The ordinary rack removal order (`src/gui/EffectRackView.cpp:147-154`
  deletes the view, then `removeEffect(e)`, then `e->deleteLater()`) does not
  cover a dialog that remains alive, which is exactly the finding's case;
  the linear `Qt` ownership is not the contract the shared pointer breaks.

The GUI crash itself was not driven with a real VST2 binary (no legacy-host
plug-in is loaded in this environment); the lifetime inversion is reproduced
deterministically at the exact seam the finding names - a `RemotePlugin`
held in a `QSharedPointer` outliving its controller - by the regression test
below. That is the cause, and it is also shared by every `RemotePlugin`
subclass.

## Fix (lifetime-safe controller handle, the finding's second option)

- `include/RemotePluginAudioPorts.h:61`: `RemotePluginAudioPortsController`
  gains a virtual destructor.
- `src/core/RemotePlugin.cpp:210`: when the controller dies while a plug-in
  is still connected (`m_buffers != nullptr`), it severs that plug-in.
  `RemotePlugin::detachAudioPortsController()` at `:222` stores null into
  the now-atomic handle and fails the instance - atomic stores only, no
  allocation, lock or log.
- `include/RemotePlugin.h:300`: new nullable `audioPortsController()`
  handle; `m_audioPorts` is `std::atomic<...*>` (`:508`) because the
  control thread destroying the controller and the plug-in's message
  handling both touch it. The reference-returning `audioPorts()` keeps its
  contract for callers holding a live controller, with the precondition
  documented at `:283-292`.
- Every former dereference in `src/core/RemotePlugin.cpp` is guarded:
  destructor disconnect (`:246-249`; skipped when severed), `activate()`
  in `waitForInitDone()` (`:463`, severed => failed) and in
  `pumpBeforeBuffer()` (`:998`), channel-count resize in
  `applyDeferredClientRequests()` (`:771`) and in `processMessage()`
  (`:1304`, severed => refused and failed). Normal order is unchanged:
  when the plug-in dies first it clears `m_buffers` through
  `disconnectBuffers()`, and the controller destructor then has nothing to
  sever.
- `plugins/VstBase/VstPlugin.cpp:252,301`: `loadSettings`/`saveSettings`
  read the ports through the nullable handle and skip them when severed,
  instead of dereferencing a dead controller. A severed plug-in has no
  effect left to save into, so no saved data changes; the live round-trip
  is byte-for-byte the old code path.

Siblings checked: `Vestige`'s `VstInstrumentPlugin` (`plugins/Vestige/Vestige.cpp:363`,
a `VstPlugin`) and `ZynAddSubFxRemotePlugin` (`plugins/ZynAddSubFx/ZynAddSubFx.cpp:80,624`,
a direct `RemotePlugin`) use the same controller link and get the sever +
guards without changes; no other caller used `RemotePlugin::audioPorts()`
except the two migrated `VstPlugin` sites. No control command was added,
removed or changed, so the commands snapshot is untouched.

## Regression test and matrix

`tests/src/core/RemotePluginAudioPortsTest.cpp:638`
`pluginOutlivingItsControllerIsSeveredSafely()`: builds real ports, holds a
`RemotePlugin` in a `QSharedPointer`, marks the handshake state
(`m_failed = false`), then destroys the ports. It pins: nullable handle
non-null/non-equal before and null after, instance failed, `process()`
returns false, an `IdChangeInputOutputCount` report refused without ports,
`applyDeferredClientRequests()` a safe no-op, and final destruction of the
plug-in safe. No client process, clock, sleep or thread. The
`AudioPortsControllerHandle` seam (`:350` area) fails closed while both
objects are alive in the unfixed tree, so the red run is a clean test
failure, not a crash or a compile error.

| Path | Coverage |
| --- | --- |
| Normal | Existing `ConnectAndDisconnectBuffers` (plug-in dies first, controller disconnects) still passes in the same binary. |
| Failure (the bug) | New test: controller dies first, plug-in severed and failed, safe destruction. |
| Reconfiguration after sever | `IdChangeInputOutputCount` after sever is refused (failed, no ports touched); deferred pump stands down because the instance is failed. |
| Exhaustion/limits | No limit added; oversized/malformed counts keep their existing refusal paths (existing tests in the same binary pass). |
| Realtime | Nothing new allocates, locks, waits or logs on the audio thread: detach is two atomic stores on the control thread under the existing model-change exclusion that governs ports teardown; message handling only adds an atomic load. Local TSan does not run on this box (per brief), so the race argument is by inspection: handle and `m_failed` are atomic, and the sever happens where rendering through the removed effect is already excluded. |
| Platforms | Standard C++ atomics and a virtual destructor; no Qt-6-only API in product code. Test uses `std::make_unique`/`QSharedPointer` (C++14/Qt5-safe). |

Registered in `tests/upstream-modifications.txt` (5 entries, cluster
new-p15-239) in the same commit; the file ends with a newline.

## Commands and EXIT codes (logs in the run log folder)

- RED build: `cmake --build build --target RemotePluginAudioPortsTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`
- RED test: `ctest -R '^RemotePluginAudioPortsTest$' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) -> `EXIT=8`; `FAIL! ... pluginOutlivingItsControllerIsSeveredSafely() 'AudioPortsControllerHandle<RemotePlugin>::hasHandle(*plugin)' returned FALSE`, `Totals: 41 passed, 1 failed, 0 skipped`.
- GREEN build: `cmake --build build --target zene RemotePluginAudioPortsTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?` -> `EXIT=0` (header changed; `zene` rebuilt too)
- GREEN test: same ctest to `logs/test-2.log` -> `EXIT=0`
- Siblings build: `cmake --build build --target VstEffectControlsTest RemotePluginClientE2ETest -j4 > logs/build-3.log 2>&1; echo EXIT=$?` -> `EXIT=0`
- Siblings test: `ctest -R '^(RemotePluginAudioPortsTest|VstEffectControlsTest|RemotePluginClientE2ETest)$' --output-on-failure > logs/test-3.log 2>&1; echo EXIT=$?` -> `EXIT=0` (`100% tests passed out of 3`)
- Negative control (4b), revert: `git diff -- include/RemotePlugin.h include/RemotePluginAudioPorts.h src/core/RemotePlugin.cpp plugins/VstBase/VstPlugin.cpp > logs/fix.patch` -> `EXIT=0`; `git apply -R logs/fix.patch` -> `APPLY_R_EXIT=0`; rebuild to `logs/build-4.log` -> `EXIT=0`; ctest to `logs/test-4.log` -> `EXIT=8` (same single FAIL, `Totals: 41 passed, 1 failed`).
- Negative control, restore: `git apply logs/fix.patch` -> `APPLY_EXIT=0`; rebuild `zene RemotePluginAudioPortsTest VstEffectControlsTest RemotePluginClientE2ETest` to `logs/build-5.log` -> `EXIT=0`; ctest to `logs/test-5.log` -> `EXIT=0` (`100% tests passed out of 3`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-239 > logs/gates-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`, all PASS (`RESULT: PASS`); rerun after the ledger entries to `logs/gates-2.log` -> `EXIT=0`, all PASS.

## Self-check

- Verdict evidence: REAL with file:line above (pre-fix lines cited as pre-fix, post-fix lines for the fix).
- Regression test fails without the fix and passes with it: `test-1.log`/`test-4.log` EXIT=8 vs `test-2.log`/`test-5.log` EXIT=0, same test name quoted above; no skip macros anywhere in the new test.
- Completeness: all six `m_audioPorts` dereferences in `src/core/RemotePlugin.cpp` guarded; both `VstPlugin` settings sites migrated; `Vestige`/`ZynAddSubFx` siblings covered by the base-class sever; normal-order disconnect unchanged and covered by `ConnectAndDisconnectBuffers`.
- Collateral: no saved-format, protocol or command change; severed save/load skips ports only when there is no owning effect left; no new limit rejects any legitimate caller.
- Realtime/undo/commands: no audio-thread allocation/lock/log/wait added (atomic load/store only); no undo step or control command touched.
- Registration/gates: `tests/upstream-modifications.txt` entries added for all five changed files; `feature_check.py` EXIT=0 (`gates-2.log`, all PASS); `zene` rebuilt with the header change.
- Determinism: the test uses no wall-clock timing, sleeps or threads and no client process; its seam is the explicit destruction order (`ports.reset()` while the plug-in is held in a `QSharedPointer`, declaration order ports-then-plug-in) plus the fails-closed `AudioPortsControllerHandle` detection, and the handshake state is injected directly (`m_failed = false`).
- ALREADY-FIXED/FALSE-POSITIVE evidence item: not applicable - the verdict is FIXED, with the pre-fix dangling-pointer evidence cited at the top of this report.
- GUI harness/screenshot: no file under `src/gui/` changed (the dialog file itself is untouched; the fix is in the remote-plug-in lifetime layer), so no GUI screenshot entry point applies. State-sequence manifest: no file matching `Song*`, `*Record*`, `*Undo*`, `*Transport*`, `Take*` or `AudioEngine*` changed.

## Other findings

- None fixed here. By inspection only (not fixed, not claimed): a dialog that outlives its effect still holds other effect-owned references besides the plug-in's controller link (e.g. `EffectControlDialog::m_effectControls`); closing/removing that dialog with its effect is a separate GUI-lifetime question outside this finding's controller claim.
