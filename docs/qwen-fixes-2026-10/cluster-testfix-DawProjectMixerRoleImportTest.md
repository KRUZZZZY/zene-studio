BLOCKED

The original bar's `DawProjectMixerRoleImportTest` died with SIGSEGV after both role cases, QtTest cleanup, and the final totals had printed (`/home/kruzzzzy/.config/kads/zene/state/runs/train/20261222T112614387Z/bar.log:5552`). The log has no stack, and `coredumpctl --no-pager list DawProjectMixerRoleImportTest` exits 1 with `No journal files were found. No coredumps found.` The crashing thread and instruction remain unknown. A core dump or a controlled reproduction with a stack is needed to connect a specific repair to that crash. This report does not treat an isolated green run as proof that the bar crash is fixed.

The investigation did find and repair fixture lifetime hazards. The original test started a render-only engine and left it running after QtTest finished; it also wrote the plain bus flag directly while the dummy render thread was active. `include/AudioDummy.h:94` starts that thread and line 138 renders periods. `src/core/Mixer.cpp:1919` documents that the bus flag is read by render and normally changed under the model-change guard. The test now stops the dummy device before the direct write and destroys the engine in `cleanupTestCase` (`tests/src/core/DawProjectMixerRoleImportTest.cpp:51`). `AudioDevice::stopProcessing` joins the dummy thread before returning (`src/core/audio/AudioDevice.cpp:137`, `include/AudioDummy.h:108`), so test-thread mutations cannot overlap it. Engine shutdown happens before the Qt application goes away. All original role assertions remain in place. The round-trip and deflate sibling fixtures already call `Engine::destroy()` (`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:318`, `tests/src/core/DawProjectDeflateImportTest.cpp:348`). No product code or audio-thread code changed.

Evidence from this session, in `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-DawProjectMixerRoleImportTest.r2/logs`:

- Baseline `cmake --build build --target zene DawProjectMixerRoleImportTest` exit 0 (`build-1.log`); focused `cd build/tests && ctest -R '^DawProjectMixerRoleImportTest$' --no-tests=error --output-on-failure` exit 0 (`test-1.log`).
- With the new stopped-device assertion and cleanup in place but before adding the stop, `cmake --build build --target DawProjectMixerRoleImportTest` exited 0 (`build-2.log`), and the same focused `ctest` command exited 8 at the stopped-device assertion (`test-2.log`). Cleanup succeeded in that run.
- After adding `Engine::stopAudioEngine()` to the fixture, `cmake --build build --target zene DawProjectMixerRoleImportTest DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest` exited 0 (`build-3.log`); focused `ctest` exited 0 (`test-4.log`). A single run selecting the three DAWproject tests exited 0, with all three passing (`test-3.log`).

The red/green pair demonstrates the fixture precondition only. It changes test fixture code between runs and does not satisfy the requested product-reversal proof or establish that either hazard caused the historical SIGSEGV. No ThreadSanitizer, controlled crash reproduction, load-matched full suite, or cross-platform build was performed.

## Other findings

The original crash still needs a stack or a controlled interleaving. Both the unpaired engine lifetime and the unguarded direct flag write were present in the failed fixture, but the available bar output cannot distinguish them from other shutdown faults.

## Self-check

- Regression red/green: the stopped-renderer assertion failed with exit 8 before the fixture stop and passed with exit 0 after it. Both commands selected the same test, but the changed fixture and assertion are in the same test file; there is no product reversal proving the reported SIGSEGV.
- Determinism: the precondition checks the device's running flag and the stop joins its thread; no sleep, injected clock, or probabilistic interleaving is used. This does not deterministically reproduce the old crash.
- Cause and completeness: the concrete fixture hazards are addressed; the SIGSEGV's cause and all possible shutdown paths remain unproven. Both neighboring DAWproject fixtures already destroy their engines and passed in this run.
- Collateral damage: all role assertions are unchanged; no product code, data format, limit, command, or audio path changed. Project compatibility was not independently remeasured.
- Already-fixed / false-positive evidence: not applicable; the original bar reported a real segfault.

The post-commit `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` exited 0 (`feature-1.log`); all eight gate rows passed.

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> testfix-DawProjectMixerRoleImportTest` exited 0 (`submit-1.log`); all mechanical checks passed. Its judgement questions are answered above; the passing check does not resolve the missing crash proof.
