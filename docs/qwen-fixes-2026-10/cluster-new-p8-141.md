FALSE-POSITIVE

# Cluster new-p8-141 — slot release uses launch settings that may have changed since the press

## Verdict

FALSE-POSITIVE on this branch. The finding is right about the local read and wrong about the
behaviour: `LaunchBindings::release()` does re-read the slot's current mode/quantisation, but
those values are discarded downstream. The SessionScheduler stores the mode and quantisation
of the *press* when the press is drained and applies every later Release/Stop from that stored
pair, so a model edit while a note is held cannot change what the release does. That capture
predates `LaunchBindings` itself. No product change was made. Round 3 replaces the round-2
cross-thread marker with deterministic same-thread `SessionSchedulerTest` pin tests (local
`SessionScheduler`, explicit `processAudio()`, asserting both `slotPhase()` and the same-thread
`columnState()`), keeps only the positive end-to-end Gate assertion, and removes the racy async
Trigger negative and its marker.

## File:line evidence

| Claim | Evidence |
| --- | --- |
| The finding's premise, locally true: release re-reads the slot's current settings | `src/core/LaunchBindings.cpp:171-181` (`release()` calls `requestRelease(track, scene, slot.launchMode(), slot.launchQuantisation())` at `:180`; raw, unresolved `Global` included) |
| The held binding (action/track/scene) is already press-captured | `src/core/LaunchBindings.cpp:359-366` (release takes `m_held.take(held)`, the binding its press launched); `include/LaunchBindings.h:137` |
| The press captures mode/quantisation, resolving `Global` against the session default at press time | `src/core/LaunchBindings.cpp:219-233` (`launch()` → `session.launch_slot`); `src/core/ControlCommandsSessionLaunch.cpp:173` (`launchRequestOf(...)`), `:79-90` (`launchOne` → `requestLaunch(track, scene, request.mode, request.quantisation)`); resolver at `src/core/ControlCommandsSessionShared.h:253-265` |
| The scheduler stores the press pair and a Release uses the stored pair, ignoring the release command's own mode/quantisation | `src/core/SessionScheduler.cpp:394-408`: comment at `:394-396` ("The mode and quantisation of the *press* decide how the slot behaves; a Release/Stop later uses what was stored here, so a model edit mid-launch cannot half-apply"), `slot->mode = command.mode; slot->quantisation = command.quantisation;` at `:397-398` (Press only), `applyLaunchCommand(slot->state, slot->mode, slot->quantisation, ...)` at `:407-408`; a release for a slot with no press entry is a no-op at `:400-405` |
| The release state machine then acts on the stored pair | `src/core/SessionScheduler.cpp:137-155` (`releaseSlot`: Trigger/Toggle ignore, Gate/Repeat stop at `launchTickAt(quantisation, ctx)` — both parameters are the stored press values passed at `:407-408`) |
| The capture predates the finding's file | `git log -S "model edit mid-launch cannot half-apply"` → `59278d0e60` (2026-09-12, scheduler creation); `LaunchBindings.cpp` added later at `b46eb050f0` (2026-10-03) — round-1 `evidence-1.log`, EXIT=0 |
| Siblings funnel into the same stored-press-settings path | `session.release_slot` at `src/core/ControlCommandsSessionPerform.cpp:75-88` (also reads current settings via `launchRequestOf` at `:82`, likewise discarded); its GUI caller `src/gui/SessionGridView.cpp:207-210`; `requestStop` is the same non-Press branch (`SessionScheduler.cpp:407-408`) |

Press/release ordering is queue order, so the capture is race-free here: the Press command
(enqueued by `session.launch_slot` at press time, carrying press-time settings) drains before
the Release command, claims the slot and stores the pair; the Release then finds that slot. If
the press never claimed a slot, the release is the documented no-op (`SessionScheduler.cpp:400-405`).

## Pin tests (deterministic, same-thread)

`tests/src/core/SessionSchedulerTestParts.h`, included by `tests/src/core/SessionSchedulerTest.cpp:718`
and defined as slots of `SessionSchedulerTest` (declared in the class). Each uses a local
`SessionScheduler` and explicit `processAudio()` calls only — no audio thread, no atomics, no
timed waits, no cross-thread read — and asserts both `slotPhase()` and the same-thread
`columnState()` after every period:

- `gateReleaseUsesThePressModeNotTheChangedTriggerRelease` (`:11`): press Gate/None,
  `processAudio(clock(0), 16)` → Playing (both); `requestRelease(0, 0, Trigger, Bar)`,
  `processAudio(clock(4), 16)` → Idle (both), not LaunchPending/Playing/StopPending.
- `triggerReleaseUsesThePressModeNotTheChangedGateRelease` (`:27`): press Trigger/None,
  `processAudio(clock(0), 16)` → Playing (both); `requestRelease(0, 0, Gate, None)`,
  `processAudio(clock(4), 16)` → Playing (both) — Trigger ignores its release.
- `gateReleaseUsesThePressQuantisationNotTheChangedBarRelease` (`:43`): press Gate/None,
  `processAudio(clock(0), 16)` → Playing (both); `requestRelease(0, 0, Gate, Bar)`,
  `processAudio(clock(4), 16)` → Idle immediately (both), not StopPending for the bar at tick 192.

`tests/src/core/MidiCommandBindingsTestParts.h` keeps only the positive end-to-end Gate
assertion `aGateReleaseStopsEvenAfterTheSlotBecomesTrigger` (`:85`), declared at
`tests/src/core/MidiCommandBindingsTest.cpp:439` and moved into the existing parts header so
both changed test files stay under the 500-code-line gate. Its synchronization reads only the
scheduler's atomic any-thread publication (`columnState` at `:49`, `processedCommands` at `:55`);
the marker-based async Trigger negative was removed entirely (no `positionTicks()` read remains
in either bindings test file). The new header is registered in `tests/all-sources.txt:3451` and
`tests/fork-sources.txt:3229`.

Mutation sensitivity (not committed): with a temporary edit in
`src/core/SessionScheduler.cpp` making a Release overwrite the slot's stored mode/quantisation
with the Release command's own (`logs/mutation.patch`), rebuild and rerun both tests
(`build-5.log` EXIT=0, `test-5.log` EXIT=8): all three synchronous `SessionSchedulerTest` cases
failed (`gateReleaseUsesThePressModeNotTheChangedTriggerRelease` actual phase 2 (Playing) not
0 (Idle); `triggerReleaseUsesThePressModeNotTheChangedGateRelease` actual 0 not 2;
`gateReleaseUsesThePressQuantisationNotTheChangedBarRelease` actual 3 (StopPending) not 0) and
the end-to-end Gate assertion also failed. The mutation was reversed with
`git apply -R .../mutation.patch` (`revert-2.log` EXIT=0), rebuilt (`build-6.log` EXIT=0) and
both tests pass again (`test-6.log` EXIT=0). So the tests are load-bearing for the contract.

## Test matrix

| Path | Coverage | Result |
| --- | --- | --- |
| Normal | Gate press → release with no reconfiguration stops; pre-existing launcher tests in the same binary plus the synchronous Gate cases | PASS (`test-6.log`, EXIT=0) |
| Failure / reconfiguration (the finding) | Same-thread mode+quantisation changes in all three directions (Gate→Trigger/bar, Trigger→Gate/none, Gate→Gate/bar) and the end-to-end Gate note path | PASS (`test-6.log`); FAIL under the temporary mutation (`test-5.log`, EXIT=8) |
| Exhaustion (queue full / no active slot) | Code-checked: release with no claimed slot is a no-op (`SessionScheduler.cpp:400-405`); a full queue drops the release (`droppedCommands`), never half-applies changed settings. No new limit added | Code path checked |
| Audio thread | No product change. Synchronous tests run entirely on the test thread; the retained Gate e2e assertion reads only atomic any-thread publication (`columnState`, `processedCommands`), never the audio-thread-only clock (`include/SessionScheduler.h:334-336`, `:624`) | N/A to product |
| Supported platforms | Linux/Qt build in this worktree only; no platform-specific code involved | Linux PASS (`build-7.log`, `zene` EXIT=0) |

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-141.r3/logs` (round 3; `.r1`/`.r2`
are superseded). Builds from the worktree root; ctest from `build/tests`. No command whose exit
code is reported was piped.

| Command | Exit | Log |
| --- | ---: | --- |
| `cmake --build build --target SessionSchedulerTest MidiCommandBindingsTest -- -j4` (before header split) | 0 | `build-1.log` |
| `ctest -R "SessionSchedulerTest\|MidiCommandBindingsTest" --output-on-failure` (unmodified product) | 0 | `test-1.log` (2/2 passed) |
| temporary mutation applied + rebuild + same ctest | 0 / 8 | `build-2.log` / `test-2.log` (3 `SessionSchedulerTest` FAILs; both binaries failed) |
| `git apply -R .../mutation.patch`, rebuild, same ctest | 0 / 0 | `revert-1.log` / `build-3.log` / `test-3.log` (2/2 passed) |
| moving test methods to Parts headers + `bash tests/file-length-gate.sh --check` | 0 | `filelen-1.log` (PASS) |
| final-tree rebuild + ctest (unmodified product) | 0 / 0 | `build-4.log` / `test-4.log` (2/2 passed) |
| final-tree mutation applied (`apply-mutation-2.log` EXIT=0) + rebuild + ctest | 0 / 8 | `build-5.log` / `test-5.log` (3 synchronous FAILs at `SessionSchedulerTestParts.h:21,37,53`; Gate e2e FAIL at `MidiCommandBindingsTestParts.h:99`; both binaries failed) |
| final-tree `git apply -R .../mutation.patch` (`revert-2.log` EXIT=0) + rebuild + ctest | 0 / 0 | `build-6.log` / `test-6.log` (2/2 passed) |
| `cmake --build build --target zene -- -j4` | 0 | `build-7.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-3.log` (all eight gates PASS; `gate-2.log` was the same run before staging the new header, so `git ls-files` did not yet derive it) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-141` | 0 | `submit-1.log` on commit `177249432` (all rows PASS, `RESULT: PASS - submit`); `submit-2.log` is the same command rerun on the final tree after this report-only commit |

There is no `git apply -R fix.patch` round trip: the verdict is FALSE-POSITIVE, there is no
product hunk to reverse, and no RED/GREEN result for a product change is claimed. The mutation
run above is the sensitivity proof for the pin tests.

## Self-check

- **Regression test fails with product change reverted, passes with it:** not applicable as
  stated — there is no product change (FALSE-POSITIVE). Equivalent evidence: the synchronous
  pin tests pass on the unmodified product (`test-4.log`/`test-6.log`, EXIT=0) and FAIL when the
  press-capture behaviour is temporarily mutated away (`test-5.log`, EXIT=8, all three named
  synchronous tests plus the Gate e2e test), then pass again after the mutation is reverted
  (`test-6.log`, EXIT=0). No RED/GREEN product claim is made.
- **Deterministic, no wall-clock/sleeps/races:** the three contract tests run on one thread
  with a local `SessionScheduler` and explicit `processAudio()`, reading only same-thread
  `slotPhase()` and `columnState()` after each period; no cross-thread state, no `QTRY`, no
  `qWait`, no atomics or markers. The retained optional Gate e2e test polls only atomic
  any-thread publication (`columnState`, `processedCommands`) with QTRY as a failure bound; the
  racy `positionTicks()` read and the marker-based Trigger negative are gone. Local TSan does
  not run on this box, so the race-freedom argument is by construction (single-thread tests;
  atomic publication on the e2e path).
- **Cause complete, every caller/sibling checked:** the only `requestRelease` callers are
  `LaunchBindings::release` (`LaunchBindings.cpp:180`) and `session.release_slot`
  (`ControlCommandsSessionPerform.cpp:83`, GUI caller `SessionGridView.cpp:208`); both enqueue
  a Release command that `SessionScheduler::applyCommand` serves from the stored press pair
  (`SessionScheduler.cpp:407-408`). `requestStop` shares that branch and is likewise
  press-captured. Scene launches carry no per-note release. No caller needed a change.
- **No collateral damage:** zero product files changed — old projects, saved data, undo and
  command behaviour are byte-identical to the base. Only tests and registration lists changed.
  `SessionSchedulerTestParts.h` added to `tests/all-sources.txt:3451` and
  `tests/fork-sources.txt:3229`; `feature_check.py` all gates PASS (`gate-3.log`).
- **FALSE-POSITIVE evidence:** `src/core/SessionScheduler.cpp:394-408` (press pair stored,
  Release/Stop served from it, "a model edit mid-launch cannot half-apply") and `:137-155`
  (`releaseSlot` acting on that stored pair); press-side capture at
  `ControlCommandsSessionLaunch.cpp:173` via `ControlCommandsSessionShared.h:253-265`; the
  finding's local re-read at `src/core/LaunchBindings.cpp:180` feeds values the scheduler
  discards for a claimed slot and no-ops for an unclaimed one (`:400-405`).
- **Sibling commands:** no `ControlCommands*` file changed, so no sibling-command list arises;
  the session release/stop siblings above were checked and are consistent.
- **Realtime/undo/commands:** no audio-thread, undo or command-surface change; no control
  command added.
- **Completion check:** `submit_check.py ... new-p8-141` exited 0 with `RESULT: PASS - submit`
  (`submit-1.log` on commit `177249432`; `submit-2.log` is the same command rerun on the final
  tree after this report-only commit). Its five `?` items are answered by the five bullets
  above, in order.

## Other findings

- Not fixed here (outside the finding, deliberately not widened): `LaunchBindings::release()`
  (`LaunchBindings.cpp:180`) passes the slot's *raw* current quantisation (possibly the
  unresolved `Global=-1`) where its sibling `session.release_slot` passes the resolved value
  (`ControlCommandsSessionPerform.cpp:82-83`). Today both are discarded by
  `SessionScheduler::applyCommand`, so this is dead-value hygiene only; a future change that
  made the scheduler honour release-side parameters would need to revisit both callers together.
