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

Round 2 (this report's update, product commit `5577f76e73e2e406a104a5c439d5ea85ba434229`)
fixes the two review findings on that recall:

1. **Data race on the BassBooster filter state.** Round 1's `readState` (and `setActive`)
   wrote `mBassCap[0..1]` directly from the host thread while `processChannel` updated the
   same doubles on the audio thread; VST3 permits `setState` during processing
   (Steinberg VST3 processing FAQ), so that was a C++ data race. Now `mBassCap` is written
   only by the audio thread. Host threads (`readState`, `setActive`) set one lock-free
   atomic pending flag (`requestBassFilterReset`, a single release store - no allocation,
   lock, wait, I/O or signal); `process()` consumes it once per block
   (`applyPendingBassFilterReset`, one acq_rel exchange before the block's samples) and
   zeroes its own filter state there. A recall issued mid-block therefore takes effect,
   filter included, at the next block boundary.
2. **Locale-dependent state numbers.** Round 1 read values with `strtod` and wrote with
   locale-dependent `%.9g`, so a state saved with decimal-point values was rejected under
   a comma-decimal numeric locale (and vice versa). The reader is now a hand-written
   locale-independent parser (`parseStateMantissa`/`parseStateExponent`/
   `parseStateNumber` in `ZeneRackState.h`) accepting `.` or `,` as the decimal separator
   in any locale, and the writer canonicalises `%.9g` output to `.` (the format has no
   other commas). Compatibility both ways: stage-1 six-decimal `%f` spellings parse, and
   states an older bundle saved under a comma-decimal locale (`gain=2,5`,
   `gain=2,500000`) parse to the same values.

Product code: `plugins/ZeneRack/ZeneRack.cpp` (`readState`, `applyRestoredPlain`,
`requestBassFilterReset`, `applyPendingBassFilterReset`, canonicalised `writeState`),
with the state-text grammar in `plugins/ZeneRack/ZeneRackState.h`. Tests:
`tests/src/plugins/ZeneRackTest.cpp` plus the recall cases in
`tests/src/plugins/ZeneRackRecallTestParts.h` (included at its foot, the
RackMacrosTestParts pattern, so both files stay under the file-length ratchet).

## Acceptance

| Criterion | Test and command | What it proves | Exit code |
| --- | --- | --- | --- |
| A fresh module instance restores the saved device identities, order, and settings from VST3 state | `ctest -R ZeneRackTest` (`testRestoresSavedChainFromHostState`, in `ZeneRackRecallTestParts.h`) | A saved instance at gain 2.5 / bass 1.5 / drive 3.0 writes its state; a fresh instance receives those exact bytes through the host recall sequence (`IComponent::setState`, then rewound `setComponentState` and editor `setState`) before bus/processing setup. It then reports the same `Chain` string (`Amplifier > BassBooster > WaveShaper`), the same three plain values via `getParamNormalized`/`normalizedParamToPlain` (not the 1/1/1 defaults), and re-saving it reproduces the saved state byte for byte | **0** |
| The restored instance produces the same deterministic render as the saved instance | `ctest -R ZeneRackTest` (`testRestoresSavedChainFromHostState`) | Both instances render the same deterministic 256-frame stereo input from a clean activation; restored vs saved max abs difference is exactly 0.0 on both channels, and the restored render also matches an independent model of the documented chain at the restored settings within 1e-6 | **0** |

Supporting cases in the same suite (all in the same `ctest -R ZeneRackTest` run):

| Case | What it proves | Exit |
| --- | --- | --- |
| `testRejectsUnsupportedHostStateWithoutChangingSettings` | State naming the chain in reverse order, garbage bytes, and state truncated before the drive line are refused with the sentinel settings untouched; out-of-range values (`gain=99`, `bass=-5`) clamp to the documented ends; stage-1 six-decimal `%f` state still parses | **0** |
| `testRestoresStateAcrossNumericLocales` (round 2) | `gain=2.5`, `gain=2,5` and `gain=2,500000` all recall to 2.5/1.5/3.0 under the current locale; when the host provides a comma-decimal locale (de_DE/fr_FR/... tried by name, restored on exit, no skip when absent) the decimal-point state recalls under it and the writer still emits `gain=2.5`, never `gain=2,5`. Also run green for real under a scratch-generated de_DE.UTF-8 locale whose decimal point is `,` (log `test-4-delocale.log`, exit **0**) | **0** |
| `testSetStateDuringProcessingResetsFilterSafely` (round 2) | A host thread calls `setState` while a 2,000,000-frame `process()` block is in flight on another thread (instance active and processing, the sequence the VST3 contract permits); the recall is issued while `process()` is held inside the host's `IParameterChanges::getParameterCount()` (after the reset check, before any sample; both threads synchronise through two atomics, no audio buffer is read concurrently), so the overlap is deterministic, not scheduling luck. The next block renders from a clean filter state at the restored settings (clean-model max abs diff <= 1e-6, both channels); a primed-filter model (caps at the big block's converged 0.45/-0.35) differs by >0.01, so a leftover/host-written filter state is detectable. Repeated green | **0** |

Commands run (builds with the run's pinned environment, `-j4`;
logs in the run log dir):

```
cmake --build build --target zenerack ZeneRackTest -- -j4     BUILD_EXIT=0
cd build/tests && ctest -R ZeneRackTest --output-on-failure   GREEN_EXIT=0
```

## Negative control (definition of done 1)

Round-2 cases first run against the unfixed round-1 product (tests added, product
untouched; logs `build-1-red.log` / `test-1-red.log`):

```
cmake --build build --target zenerack ZeneRackTest -- -j4     BUILD_EXIT=0
ctest -R ZeneRackTest --output-on-failure                     RED_EXIT=8
FAIL! testRestoresStateAcrossNumericLocales
      'fresh.setStateFromBytes (commaDecimal) == kResultOk' returned FALSE.
FAIL! testSetStateDuringProcessingResetsFilterSafely
      'maxAbsDifference (outLeft, cleanLeft) <= 1.0e-6' returned FALSE.
PASS  the six earlier cases
```

With the round-2 product hunks reverted in final form (round-1 `ZeneRack.cpp` /
`ZeneRackState.h` restored over the fix, tests kept; logs `build-5-reverted.log` /
`test-5-reverted.log`), rebuilt and rerun: `ctest -R ZeneRackTest` again exited **8**
with exactly the same two failures and the six earlier cases passing. Restored
byte-identically from the backup (only the four intended files modified), rebuilt and
rerun: exit **0** (`test-6-final.log`). The two new cases also ran 10/10 exit **0**
back-to-back (`test-3-repeat10.log`), and the locale case ran exit **0** under the
scratch de_DE.UTF-8 locale (`test-4-delocale.log`). The original round-1 negative
control is unchanged: with the stage-1 source restored, both original recall cases
failed (exit 8) and passed restored.

After the during-processing case was hardened to verify the recall lands while the
block is in flight (retrying attempts; test commit `2d30e3a3a0a38c8fe79db948e5bc96134991a3f9`),
the red control was rerun end to end: round-1 product files restored over the fix
(tests kept), rebuilt (`build-14-red.log`, exit **0**), `ctest -R ZeneRackTest` exited
**8** (`test-14-red.log`) with exactly the same two failures
(`testRestoresStateAcrossNumericLocales` at `ZeneRackRecallTestParts.h:213`,
`testSetStateDuringProcessingResetsFilterSafely` at `:372`) and the earlier cases
passing. Restored byte-identically (only the test file modified in `git status`),
rebuilt (`build-15-final.log`, exit **0**): `ctest -R ZeneRackTest` exit **0**
(`test-15-final.log`), the two new cases 3/3 exit **0** back-to-back
(`test-12-repeat3.log`), and the locale case exit **0** under the scratch
de_DE.UTF-8 locale (`test-16-delocale-final.log`).

### Round 4: race-free in-flight seam, re-run negative control

Round 3's NaN-sentinel handshake read the audio output buffer from the host thread while
the processor wrote it (an unsynchronised access, undefined behaviour). It is replaced by a
seam with no shared buffer access. The test passes `process()` a host-side
`IParameterChanges` (`HeldParameterChanges`) whose `getParameterCount()` - called once per
block - holds the audio thread until the host thread releases it. The host waits for the
audio thread to enter (acquire load), calls `setState`, then releases (release store), so the
recall lands while `process()` is in flight, deterministically (no retry loop). The one
product change is an ordering fact the seam relies on: `process()` consumes the pending
filter reset first, before reading the host's parameter changes, so a request arriving while
that list is read belongs to the next block. It adds no wait, lock, allocation or I/O to the
audio path (the same single acq_rel exchange, moved earlier); the blocking is test code.
Clean-render and primed-state assertions are unchanged. Commit `bd2aee67a7`.

| Run | Command | Exit |
| --- | --- | --- |
| Green | `cmake --build build --target zenerack ZeneRackTest -- -j4` (`build-2.log`), `ctest -R ZeneRackTest --output-on-failure` (`test-2.log`) | build 0, ctest **0**; the case alone 20/20 exit **0** (`test-2-repeat.log`) |
| Red: `requestBassFilterReset` temporarily zeroed `mBassCap[0..1]` from the host thread instead of setting the pending flag | same build (`build-3-red.log`) and ctest (`test-3-red.log`) | build 0, ctest **8**; the case alone 5/5 exit **1** (`test-3-red-repeat.log`): `'maxAbsDifference (outLeft, cleanLeft) <= 1.0e-6' returned FALSE`, `ZeneRackRecallTestParts.h:437` |
| Restored (`git checkout -- plugins/ZeneRack/ZeneRack.cpp`) | rebuilt (`build-4-final.log`, 0), ctest (`test-4-final.log`) | ctest **0**; the case alone 20/20 exit **0** (`test-4-repeat.log`); `feature_check.py` exit **0** (`gate-4-feature.log`) |

## Other commands run

| Command | Exit |
| --- | --- |
| `ctest -R ZeneRackTest --output-on-failure` (from `build/tests`) | 0 |
| `ctest -R ProjectOpenIntegrityTest --output-on-failure` (old projects load; target built first in this tree) | 0 |
| `./ZeneRackTest testSetStateDuringProcessingResetsFilterSafely testRestoresStateAcrossNumericLocales` x10 | 0 (10/10) |
| scratch de_DE.UTF-8 (LOCPATH) `./ZeneRackTest testRestoresStateAcrossNumericLocales` | 0 |
| reverted-product red rerun after test hardening: `ctest -R ZeneRackTest` | 8 (locale + during-processing cases fail, `test-14-red.log`) |
| restored final: `ctest -R ZeneRackTest`; de_DE locale case | 0 (`test-15-final.log`); 0 (`test-16-delocale-final.log`) |
| `bash tests/file-length-gate.sh --check` (via feature_check) | 0 (no new item) |
| `bash tests/all-sources-reproduce.sh` (via feature_check) | 0 |
| `python3 .../feature_check.py <worktree>` (all gates) | 0 (8/8 PASS) |
| `python3 .../submit_check.py <worktree> Q050-267.2` | see Self-check 9 |

## Format

No project-file change. The Rack's own state text keeps `ZENERACK-STATE 1`; stage values
are written `%.9g` with a canonical `.` decimal separator in every locale, and the reader
accepts `.` or `,` (so stage-1 `%f` state and comma-locale state from older bundles
restore identically). Details: `docs/050-features/Q050-267.2.md`; user manual updated
(`data/manual/index.html`, "Zene Rack inside another DAW": decimal-point saving, comma
states loading, and mid-playback loading taking effect at the next block).

## Self-check

**1. Each new test FAILS with the product change reverted, then PASSES restored.**
Both round-2 cases failed against the unfixed round-1 product (`ctest -R ZeneRackTest`
exit **8**, logs `test-1-red.log`) and again with the round-2 product hunks reverted in
final form and rebuilt (exit **8**, `test-5-reverted.log`: locale case refused the
comma state; during-processing case rendered the post-recall block from a leftover
filter state). Restored and rebuilt: exit **0** (`test-6-final.log`), 10/10 on the two
new cases back-to-back. The original recall cases keep their round-1 red/green evidence.
The during-processing case was then hardened so each attempt must prove the recall
landed while `process()` was still in flight (`recallLandsWhileProcessing`, up to 25
attempts); the full red/green cycle was rerun against that hardened test: reverted
product exit **8** (`test-14-red.log`, same two failures), restored exit **0**
(`test-15-final.log`), 3/3 back-to-back on the two new cases (`test-12-repeat3.log`).
Round 4 re-ran the red control against the held-callback seam test (host-thread zeroing of `mBassCap` in `requestBassFilterReset`: ctest exit **8**, case alone 5/5 exit **1**, `test-3-red.log`), then restored the product and got exit **0** (`test-4-final.log`), `feature_check.py` exit **0** 8/8 (`gate-4-feature.log`).
No test was weakened; no skip was added anywhere (the locale case runs its comma-spelling
assertions unconditionally and only adds the switched-locale assertions when a
comma-decimal locale exists on the host).

**2. Every acceptance criterion is proven by a test I ran.** Criterion 1 (fresh instance
restores identities/order/settings): `testRestoresSavedChainFromHostState` asserts the
Chain string, the three plain values through the host parameter surface, and byte-equal
re-saved state. Criterion 2 (same deterministic render): the same case asserts exact
sample equality (max abs diff 0.0, both channels) against the saved instance's render
and <=1e-6 against an independent documented-chain model. Command:
`ctest -R ZeneRackTest --output-on-failure` from `build/tests`, exit **0**. The
rejection/clamp/stage-1-format edges, the cross-locale recall, and the
setState-during-processing sequence are proven by the three supporting cases above in
the same run, exit **0**.

**3. One undo step per edit; reversibility classes.** No `ControlRegistry` command is
added or changed (this stage is a plug-in loaded by another DAW; recall is the VST3
state surface, not a Zene command), so there is no undo step and no reversibility class
to declare, no command snapshot to regenerate, and no A16 histogram line to update.
That is the same position stage 1 recorded and the `feature_check.py` doc-figures /
no-tautology gates pass on it.

**4. Realtime.** The audio thread reaches `mBassCap` only through `processChannel` and
`applyPendingBassFilterReset` (verified by searching the product files: the only
`mBassCap` writers left are the constructor initializer, those two functions, and the
per-sample stage). Host threads now touch, for a reset, one lock-free atomic bool
(`static_assert` on `std::atomic<bool>::is_always_lock_free` beside the existing float
one); `process()` spends one acq_rel exchange per block on it and otherwise still only
reads the three lock-free atomic shadows and walks the caller's buffers. Nothing on the
audio thread allocates, frees, locks, waits, does I/O or emits a signal; the new parser
and the `%.9g` canonicalisation run only in `setState`/`getState` paths off the audio
thread (the parser is straight-line arithmetic over a fixed stack buffer).
`submit_check.py`'s audio-path scan flagged nothing in this diff. Local TSan does not
run on this box, so the race argument is by construction: the filter state has exactly
one writer thread (the one calling `process`), host reset requests are a single atomic
store consumed at a block boundary, and a request racing the exchange is either consumed
this block or seen by the next - it cannot be lost or tear.

**5. Old projects load and render exactly as before; new data round-trips.** No project
serializer, model, engine or render path changed - the diff is the plug-in bundle, its
test, docs, manual and source registrations. `ctest -R ProjectOpenIntegrityTest`
exited **0** (old-project load). New data (saved Rack state) round-trips through save
and load by construction of the test: saved bytes -> fresh instance -> byte-identical
re-saved bytes, including a stage-1-format (`%f`) state and, now, comma-decimal
spellings in both directions.

**6. Completeness - real path, agent path, edges.** Real path: an external DAW saves the
Rack state into its project, later opens the project, creates a fresh instance and calls
the VST3 recall sequence before setup - exactly what `openWithState` drives through the
SDK's own hosting loader; and a DAW that loads state into an already-playing instance -
what the during-processing case drives with a real second thread. Agent path: none
added, as in stage 1 - there is no Zene GUI or agent surface for another DAW's instance;
the `rack.*` control bridge is stage 3. Edges tried: unknown/reversed chain descriptor
(refused, settings untouched), garbage bytes (refused), truncated state (refused),
non-finite values (refused - the parser has no inf/nan token and a finiteness check),
out-of-range values (clamped), stage-1 six-decimal format in both decimal spellings
(parses), exponent spellings (parser accepts `e`/`E` with saturation past finiteness),
a host calling all three state entries in sequence (idempotent), a host calling recall
twice without a rewind (second read refused, settings untouched, because parsing
completes before anything is applied - and in particular no reset is requested for a
refused recall), and a recall landing mid-block (takes effect at the next block).
Not exercised: hosts other than the SDK loader used by the test; locales beyond the
scratch de_DE.UTF-8 generated for this run (the unconditional comma-spelling assertions
cover the parser itself in any locale); documented in the feature record as known limits.

**7. GUI test drives the visible control.** Not applicable: this stage adds no Zene GUI
control, menu or command, and the diff touches no `src/gui` file. The visible controls
are the VST3 parameters/state the *host* draws; the test drives those exact host-facing
surfaces (`setState`, `setComponentState`, editor `setState`, `getParamNormalized`,
`getState`, and `process` on a second thread) on a bundle opened through the external
SDK loader, the same surface a DAW uses. There is no registered Zene command for a GUI
to bypass or for undo depth to count.

**8. Portability (Qt 5.15 / MSVC / macOS < 10.15 / ARM64 windows).** The product code
uses no Qt API at all (plain C++ plus the pinned VST3 SDK), so no Qt-6-only call needs a
guard. The new parser is hand-written arithmetic over `<cmath>` (`std::pow`,
`std::isfinite`) - no `strtod_l`/`uselocale`/POSIX or Windows locale calls, no
`std::to_chars` (whose double support is uneven on older libc++), no
`std::filesystem`. The writer's canonicalisation is a plain character scan of the
`%.9g` output. No identifier named `small`/`near`/`far`/`interface`/`min`/`max` is
introduced (`minimum`/`maximum` parameter names as before). The test's locale switch
uses `std::setlocale` from `<clocale>` with a name list spanning POSIX and MSVC locale
names and simply adds its extra assertions when one is present - it never skips a case.
The during-processing case uses `std::thread`/`<atomic>` only, in the test.
`std::atomic<bool>` lock-freedom is asserted at compile time beside the pre-existing
float one. This box builds Qt 6 Linux only; hosted CI covers the rest.
`feature_check.py` exited **0** including the namespace, complexity, file-length,
fork-sources and all-sources-reproduce gates.

**9. Completion check.** `submit_check.py` result is recorded after this commit; any
`?` items it raises are answered here with evidence (commands and exits above; logs in
the run log dir `build-1-red.log` .. `gate-13-feature-hardened.log` / `test-16-delocale-final.log`,
proof manifest `proof.json` naming the round-4 commit, which contains the round-2 product fix
`5577f76e73e2e406a104a5c439d5ea85ba434229` plus the reset-first ordering in `process()` and the held-callback test). Fresh verification in this
session: build exit **0** (`build-15-final.log`), `ctest -R ZeneRackTest` exit **0**
(`test-15-final.log`), de_DE locale case exit **0** (`test-16-delocale-final.log`),
`feature_check.py` exit **0** 8/8 (`gate-13-feature-hardened.log`).

## Files

- `plugins/ZeneRack/ZeneRack.cpp` - recall entry points, deferred filter reset, canonical state writing
- `plugins/ZeneRack/ZeneRackState.h` - state-text format: constants, stream drain, locale-independent parse
- `tests/src/plugins/ZeneRackTest.cpp`, `tests/src/plugins/ZeneRackRecallTestParts.h`
- `tests/fork-sources.txt`, `tests/all-sources.txt`
- `docs/050-features/Q050-267.2.md`
- `data/manual/index.html`

Delegation: Haiku ran the green build/ctest/20x repeat (after one build failure caused by a missing include that I fixed), the red-control build/ctest/5x repeat, and the final rebuild/ctest/20x repeat/`feature_check.py`, reporting exit codes and the failing line; I checked the failure line and the restored product (`git status` clean) myself.
