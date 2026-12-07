IMPLEMENTED

# Q050-267.2 - Zene Rack plug-in module and state bridge, stage 2/3: VST3 Rack host-state recall

Stage 1 (Q050-267.1) shipped `ZeneRack.vst3` with one documented chain
(Amplifier > BassBooster > WaveShaper) and wrote its settings into the VST3 component
state, but nothing read that state back - `SingleComponentEffect::setState` returned
`kNotImplemented`, so a fresh instance always came up at the defaults. This stage adds
the recall half: `setState` (and the editor controller's `setComponentState` / editor
`setState` entries that hosts drive with the rewound stream) parses the saved state
text, refuses anything that does not name the one supported chain exactly, and applies
the stage values to both the parameter objects a host reads back and the atomic shadows
the audio thread uses.

Product code: `plugins/ZeneRack/ZeneRack.cpp` (`readState`, `applyRestoredPlain`,
`setState`, `setComponentState`, `setEditorState`), with the state-text grammar in the
new `plugins/ZeneRack/ZeneRackState.h`. Tests: `tests/src/plugins/ZeneRackTest.cpp` plus
the new recall cases in `tests/src/plugins/ZeneRackRecallTestParts.h` (included at its
foot, the RackMacrosTestParts pattern, so both files stay under the file-length ratchet).

## Acceptance

| Criterion | Test and command | What it proves | Exit code |
| --- | --- | --- | --- |
| A fresh module instance restores the saved device identities, order, and settings from VST3 state | `ctest -R ZeneRackTest` (`testRestoresSavedChainFromHostState`, in `ZeneRackRecallTestParts.h`) | A saved instance at gain 2.5 / bass 1.5 / drive 3.0 writes its state; a fresh instance receives those exact bytes through the host recall sequence (`IComponent::setState`, then rewound `setComponentState` and editor `setState`) before bus/processing setup. It then reports the same `Chain` string (`Amplifier > BassBooster > WaveShaper`), the same three plain values via `getParamNormalized`/`normalizedParamToPlain` (not the 1/1/1 defaults), and re-saving it reproduces the saved state byte for byte | **0** |
| The restored instance produces the same deterministic render as the saved instance | `ctest -R ZeneRackTest` (`testRestoresSavedChainFromHostState`) | Both instances render the same deterministic 256-frame stereo input from a clean activation; restored vs saved max abs difference is exactly 0.0 on both channels, and the restored render also matches an independent model of the documented chain at the restored settings within 1e-6 | **0** |

Supporting case in the same suite (`testRejectsUnsupportedHostStateWithoutChangingSettings`,
exit **0**): state naming the chain in reverse order, garbage bytes, and state truncated
before the drive line are refused with the sentinel settings untouched; out-of-range
values (`gain=99`, `bass=-5`) clamp to the documented ends; stage-1 state text written
with six-decimal `%f` values still parses to the same settings.

Commands run (builds with the run's pinned environment, `-j4`;
logs in the run log dir, `build-9-final.log` / `test-9-final.log`):

```
cmake --build build --target zenerack ZeneRackTest -- -j4     BUILD_EXIT=0
cd build/tests && ctest -R ZeneRackTest --output-on-failure   GREEN_EXIT=0
```

## Negative control (definition of done 1)

With the product change reverted in final form (stage-1 `ZeneRack.cpp` restored over the
committed source, test kept), rebuilt and rerun:

```
cmake --build build --target zenerack ZeneRackTest -- -j4     BUILD_EXIT=0
ctest -R ZeneRackTest --output-on-failure                     RED_EXIT=8
FAIL! testRestoresSavedChainFromHostState  'restored.openWithState(...)' returned FALSE.
      (IComponent::setState refused the saved state)
FAIL! testRejectsUnsupportedHostStateWithoutChangingSettings
      'fresh.setStateFromBytes (outOfRange) == kResultOk' returned FALSE.
PASS  testExternalHostDiscoversTheRack / testModuleReportsTheSupportedChainInOrder /
      testProcessesTheDocumentedChainInThatOrder (stage-1 cases unaffected)
```

Restored byte-identically (verified with `diff` against the backup), rebuilt and rerun:
`ctest -R ZeneRackTest` exited **0** (`test-9-final.log`). The earlier pre-implementation
run of the same test additions against the unmodified stage-1 bundle also exited 8
(`test-1-red.log`).

## Other commands run

| Command | Exit |
| --- | --- |
| `ctest -R ZeneRackTest --output-on-failure` (from `build/tests`) | 0 |
| `ctest -R ProjectOpenIntegrityTest --output-on-failure` (old projects load; target built first in this tree) | 0 |
| `bash tests/file-length-gate.sh --check` | 0 (both split files under 500 code lines; over-limit set is the pre-existing grandfathered four) |
| `bash tests/all-sources-reproduce.sh` | 0 (`REPRODUCES`) |
| `python3 .../feature_check.py <worktree>` (all gates) | 0 (8/8 PASS) |
| `python3 .../submit_check.py <worktree> Q050-267.2` | see below |

## Format

No project-file change. The Rack's own state text keeps `ZENERACK-STATE 1`; stage values
are now written `%.9g` instead of `%f` so a saved plain value round-trips exactly, and
the reader accepts both spellings, so stage-1 host-saved state restores identically.
Details: `docs/050-features/Q050-267.2.md`; user manual updated (`data/manual/index.html`,
"Zene Rack inside another DAW").

## Self-check

**1. Each new test FAILS with the product change reverted, then PASSES restored.**
`testRestoresSavedChainFromHostState` and
`testRejectsUnsupportedHostStateWithoutChangingSettings` were first run against the
unmodified stage-1 bundle: `ctest -R ZeneRackTest` exited **8** (both new cases failed;
the three stage-1 cases passed). With the final product reverted to the stage-1 source
and rebuilt, the same command exited **8** again (`test-8-final-reverted.log`). Restored
byte-identically, rebuilt: exit **0** (`test-9-final.log`). No test was weakened; the
stage-1 register entries/checks are untouched.

**2. Every acceptance criterion is proven by a test I ran.** Criterion 1 (fresh instance
restores identities/order/settings): `testRestoresSavedChainFromHostState` asserts the
Chain string, the three plain values through the host parameter surface, and byte-equal
re-saved state. Criterion 2 (same deterministic render): the same case asserts exact
sample equality (max abs diff 0.0, both channels) against the saved instance's render
and <=1e-6 against an independent documented-chain model. Command:
`ctest -R ZeneRackTest --output-on-failure` from `build/tests`, exit **0**. The
rejection/clamp/stage-1-format edges are proven by
`testRejectsUnsupportedHostStateWithoutChangingSettings`, exit **0** in the same run.

**3. One undo step per edit; reversibility classes.** No `ControlRegistry` command is
added or changed (this stage is a plug-in loaded by another DAW; recall is the VST3
state surface, not a Zene command), so there is no undo step and no reversibility class
to declare, no command snapshot to regenerate, and no A16 histogram line to update.
That is the same position stage 1 recorded and the `feature_check.py` doc-figures /
no-tautology gates pass on it.

**4. Realtime.** `readState`/`copyStateText`/`parseStateText`/`applyRestoredPlain` run
only from `setState`/`setComponentState`/`setEditorState` - host loading calls off the
audio thread. They allocate nothing on any thread (fixed 512-byte stack buffer, no
containers), and `process()` is unchanged: it still only reads the three lock-free
atomic shadows and walks the caller's buffers. The recall's store to each atomic is a
single relaxed store. `submit_check.py`'s audio-path scan flagged nothing in this diff.
Local TSan does not run on this box; the cross-thread values are the atomics above and
the filter state is instance-owned and only reset by recall/`setActive`.

**5. Old projects load and render exactly as before; new data round-trips.** No project
serializer, model, engine or render path changed - the diff is the plug-in bundle, its
test, docs, manual and source registrations. `ctest -R ProjectOpenIntegrityTest`
exited **0** (old-project load). New data (saved Rack state) round-trips through save
and load by construction of the test: saved bytes -> fresh instance -> byte-identical
re-saved bytes, including a stage-1-format (`%f`) state.

**6. Completeness - real path, agent path, edges.** Real path: an external DAW saves the
Rack state into its project, later opens the project, creates a fresh instance and calls
the VST3 recall sequence before setup - exactly what `openWithState` drives through the
SDK's own hosting loader. Agent path: none added, as in stage 1 - there is no Zene GUI
or agent surface for another DAW's instance; the `rack.*` control bridge is stage 3.
Edges tried: unknown/reversed chain descriptor (refused, settings untouched), garbage
bytes (refused), truncated state (refused), non-finite values (refused by the
`isfinite` check in `parseStateNumber`), out-of-range values (clamped), stage-1
six-decimal format (parses), a host calling all three state entries in sequence
(idempotent - each re-reads the rewound stream and reset is harmless), and a host
calling recall twice without a rewind (the second read sees an exhausted stream and is
refused without changing the already-applied settings, because parsing completes before
anything is applied). Not exercised: hosts other than the SDK loader used by the test;
documented in the feature record as known limits.

**7. GUI test drives the visible control.** Not applicable: this stage adds no Zene GUI
control, menu or command, and the diff touches no `src/gui` file. The visible controls
are the VST3 parameters/state the *host* draws; the test drives those exact host-facing
surfaces (`setState`, `setComponentState`, editor `setState`, `getParamNormalized`,
`getState`) on a bundle opened through the external SDK loader, the same surface a DAW
uses. There is no registered Zene command for a GUI to bypass or for undo depth to count.

**8. Portability (Qt 5.15 / MSVC / macOS < 10.15 / ARM64 windows).** The product code
uses no Qt API at all (plain C++ plus the pinned VST3 SDK), so no Qt-6-only call needs a
guard. No identifier named `small`/`near`/`far`/`interface`/`min`/`max` is introduced
(`minimum`/`maximum` parameter names; the pre-existing `kGainMin`-style constants are
stage-1 names, untouched). No `std::filesystem`, no POSIX-only call; `strtod`/`snprintf`
bracket the stage-1 code's existing portability. The new header is included only by
`ZeneRack.cpp`, and the bundle layout/entry points follow stage 1's per-platform CMake.
This box builds Qt 6 Linux only; hosted CI covers the rest. `feature_check.py` exited
**0** including the namespace, complexity, file-length, fork-sources and
all-sources-reproduce gates.

## Files

- `plugins/ZeneRack/ZeneRack.cpp` - recall entry points and application of restored values
- `plugins/ZeneRack/ZeneRackState.h` - state-text format: constants, stream drain, parse
- `tests/src/plugins/ZeneRackTest.cpp`, `tests/src/plugins/ZeneRackRecallTestParts.h`
- `tests/fork-sources.txt`, `tests/all-sources.txt`
- `docs/050-features/Q050-267.2.md`
- `data/manual/index.html`
