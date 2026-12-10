FIXED

## Verdict

REAL (latent): the base destructor was defaulted and left stopping the drain timer
and releasing the MIDI port entirely to each derived class remembering `close()`.

## Evidence

- Before the fix, `~MidiSurfaceInput() override = default;` at
  `include/MidiSurfaceInput.h:54`. The header's own contract put the duty on the
  derived surface (`include/MidiSurfaceInput.h:47-49` pre-fix; `close()` comment
  pre-fix `:78-79`): "A derived surface calls it first in its destructor".
- `close()` is the only thing that stops the 15 ms drain timer and releases the
  port (`include/MidiSurfaceInput.h:81-85` post-fix: `m_timer.stop()` then
  `m_port.reset()`). Without it, both were left to base-member destruction order,
  in which `m_port` (declared first, `:125`) is destroyed last — after `m_inbox`,
  `m_timer` and the port-name strings are already gone.
- Siblings checked: every derived surface in the tree does call `close()` first
  in its destructor today — `LaunchBindings::~LaunchBindings`
  (`src/core/LaunchBindings.cpp:237-240`) and `RemoteControls::~RemoteControls`
  (`src/core/RemoteControls.cpp:78-81`), plus the test surface
  (`tests/src/core/MidiSurfaceInputTest.cpp:51`). So no current subclass
  manifests the bug; a future or test derived surface that forgets would. The
  derived `close()` calls stay: a base destructor runs after derived members,
  so it is a backstop for the base resources, not a substitute for releasing
  the port before derived members die (now said in the class comment,
  `include/MidiSurfaceInput.h:47-49` post-fix).

## Fix

`include/MidiSurfaceInput.h:55`: `~MidiSurfaceInput() override { close(); }`
(was `= default`). `close()` is idempotent — `QTimer::stop()` on a stopped
timer and `unique_ptr::reset()` on a null port are no-ops — so complying
derived surfaces (which already closed) are unaffected. Destructor runs on
the owning (UI/control) thread, never the audio thread; no allocation, lock
or logging is added to any realtime path and no control command is added.
No saved data or project format is touched: no settings, names or
subscriptions change, only the point in destruction at which the existing
`close()` runs for a forgetful derived surface.

## Regression test

`tests/src/core/MidiSurfaceInputTest.cpp`: `ForgetfulSurface` (`:58-66`, no
destructor override, no `close()`) and
`baseDestructorReleasesPortWhenDerivedForgetsToClose` (`:110-148`).

Deterministic seam, no wall-clock, sleep or race: the test opens the surface
on a real engine, finds its `MidiPort*` by diffing
`MidiClient::reconnect().assignments()` (`include/MidiReconnect.h:159`)
before/after `open()`, connects to the port's `modeChanged` signal, then
synchronously `delete`s the surface on the test thread. `~MidiPort`
(`src/core/midi/MidiPort.cpp:132-144`) sets its models false, which runs
`updateMidiPortMode` and emits `modeChanged` (`src/core/midi/MidiPort.cpp:484-486`)
while the port is dying; the slot records `surface->isOpen()` at that moment.
Closed by the base destructor, the surface already reports closed; left to
member destruction, it still reports open while its port dies. The surface
is deleted before `Engine::destroy()`, so no port outlives its client.

## Commands and EXIT codes

All build/test logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-246.r1/logs/`.
Tests run from `build/tests` with `QT_QPA_PLATFORM=offscreen`.

| Step | Command | EXIT | Log |
|------|---------|------|-----|
| RED build | `cmake --build build --target MidiSurfaceInputTest -j4` | 0 | `build-1-red.log` |
| RED test | `ctest -R MidiSurfaceInputTest --output-on-failure` | 8 | `test-1-red.log` — `FAIL! : MidiSurfaceInputTest::baseDestructorReleasesPortWhenDerivedForgetsToClose() '!openWhilePortDied' returned FALSE` at `MidiSurfaceInputTest.cpp(146)`; other 6 checks pass |
| GREEN build | `cmake --build build --target zene MidiSurfaceInputTest MidiCommandBindingsTest MidiWorkflowBindingsTest -j4` | 0 | `build-2-green.log` |
| GREEN test | `ctest -R MidiSurfaceInputTest --output-on-failure` | 0 | `test-2-green.log` |
| Family | `ctest -R 'MidiCommandBindingsTest\|MidiWorkflowBindingsTest' --output-on-failure` | 0 | `test-3-family.log` |
| 4b revert patch | `git diff -- include/MidiSurfaceInput.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `fix.patch` |
| 4b rebuild reverted | `cmake --build build --target MidiSurfaceInputTest -j4` | 0 | `build-3-reverted.log` |
| 4b test reverted | `ctest -R MidiSurfaceInputTest --output-on-failure` | 8 | `test-4-reverted.log` — same FAIL at `:146`, `Totals: 6 passed, 1 failed` |
| 4b reapply patch | `git apply .../logs/fix.patch` | 0 | — |
| 4b rebuild restored | `cmake --build build --target zene MidiSurfaceInputTest -j4` | 0 | `build-4-restored.log` |
| 4b test restored | `ctest -R MidiSurfaceInputTest --output-on-failure` | 0 | `test-5-restored.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` — all 8 gates PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`) |

Header-only template change; both changed files were already registered in
`tests/fork-sources.txt` (`include/MidiSurfaceInput.h` line 1294,
`tests/src/core/MidiSurfaceInputTest.cpp` line 2986), so no registration
change was needed — confirmed by the `fork-sources` gate PASS.

## Self-check

- **Regression test fails without the fix and passes with it.** RED
  `test-1-red.log` EXIT=8 and the 4b revert `test-4-reverted.log` EXIT=8
  (same FAIL at `MidiSurfaceInputTest.cpp:146`); GREEN `test-2-green.log`
  and 4b restored `test-5-restored.log` EXIT=0.
- **Deterministic test.** No sleeps, no wall-clock, no threads: synchronous
  `delete` on the test thread plus the synchronous `modeChanged` emission
  from `~MidiPort` as the seam (see Regression test above). The probe's
  `QVERIFY(probed)` guards against a vacuous pass.
- **Fix at the cause, siblings checked.** The cause is in the base class, so
  the fix is in the base destructor (`include/MidiSurfaceInput.h:55`).
  Both production derived surfaces (`LaunchBindings`,
  `src/core/LaunchBindings.cpp:237-240`; `RemoteControls`,
  `src/core/RemoteControls.cpp:78-81`) already call `close()` and keep doing
  so; the second `close()` from the base is a no-op. `MidiCommandBindingsTest`
  and `MidiWorkflowBindingsTest` pass (EXIT=0, `test-3-family.log`), as does
  the pre-existing leaked-after-teardown case in the same test file.
- **No collateral damage.** No project/save format, setting or limit is
  touched; subscriptions and port names are unchanged. The only behaviour
  change is for a derived surface that forgets `close()`: its timer stops
  and its port is released at the start of base destruction instead of
  during base-member destruction. Old projects load identically (nothing
  persisted changes).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — verdict is
  FIXED. For the record, the pre-fix contract and the complying derived
  destructors are cited above (`include/MidiSurfaceInput.h:54` pre-fix,
  `src/core/LaunchBindings.cpp:237-240`, `src/core/RemoteControls.cpp:78-81`).

## Other findings

- None fixed here. Note (unchanged by this fix): even with a derived
  `close()`, a MIDI-thread dispatch already in flight when the port is
  released is a client-side synchronisation question (`MidiAlsaSeq` releases
  its sequence mutex before dispatch, per `docs/MIDI-RETRO-CAPTURE.md:163-165`);
  that is the client's contract, not the surface destructor's, and was not
  exercised or changed in this job.
