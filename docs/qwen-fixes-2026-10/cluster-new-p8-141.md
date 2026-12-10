FALSE-POSITIVE

# Cluster new-p8-141 — slot release uses launch settings that may have changed since the press

## Verdict

FALSE-POSITIVE on this branch. The finding is right about the local read and wrong about the
behaviour: `LaunchBindings::release()` does re-read the slot's current mode/quantisation, but
those values are discarded downstream. The SessionScheduler stores the mode and quantisation
of the *press* when the press is drained and applies every later Release/Stop from that stored
pair, so a model edit while a note is held cannot change what the release does. That capture
predates `LaunchBindings` itself. No product change was made; a pin test was added that drives
the real press → reconfigure → release path in both directions and a temporary mutation proved
the test fails if the press-capture is removed.

## File:line evidence

| Claim | Evidence |
| --- | --- |
| The finding's premise, locally true: release re-reads the slot's current settings | `src/core/LaunchBindings.cpp:171-181` (`release()` calls `requestRelease(track, scene, slot.launchMode(), slot.launchQuantisation())` at `:180`; raw, unresolved `Global` included) |
| The held binding (action/track/scene) is already press-captured | `src/core/LaunchBindings.cpp:359-366` (release takes `m_held.take(held)`, the binding its press launched); `include/LaunchBindings.h:137` |
| The press captures mode/quantisation, resolving `Global` against the session default at press time | `src/core/LaunchBindings.cpp:219-233` (`launch()` → `session.launch_slot`); `src/core/ControlCommandsSessionLaunch.cpp:173` (`launchRequestOf(...)`), `:79-90` (`launchOne` → `requestLaunch(track, scene, request.mode, request.quantisation)`); resolver at `src/core/ControlCommandsSessionShared.h:253-265` |
| The scheduler stores the press pair and a Release uses the stored pair, ignoring the release command's own mode/quantisation | `src/core/SessionScheduler.cpp:394-408`: comment at `:394-396` ("The mode and quantisation of the *press* decide how the slot behaves; a Release/Stop later uses what was stored here, so a model edit mid-launch cannot half-apply"), `slot->mode = command.mode; slot->quantisation = command.quantisation;` at `:397-398` (Press only), `applyLaunchCommand(slot->state, slot->mode, slot->quantisation, ...)` at `:407-408`; a release for a slot with no press entry is a no-op at `:400-405` |
| The release state machine then acts on the stored pair | `src/core/SessionScheduler.cpp:137-155` (`releaseSlot`: Trigger/Toggle ignore, Gate/Repeat stop at `launchTickAt(quantisation, ctx)` — both parameters are the stored press values passed at `:407-408`) |
| The capture predates the finding's file | `git log -S "model edit mid-launch cannot half-apply"` → `59278d0e60` (2026-09-12, scheduler creation); `LaunchBindings.cpp` added later at `b46eb050f0` (2026-10-03) — `evidence-1.log`, EXIT=0 |
| Siblings funnel into the same stored-press-settings path | `session.release_slot` at `src/core/ControlCommandsSessionPerform.cpp:75-88` (also reads current settings via `launchRequestOf` at `:82`, likewise discarded); its GUI caller `src/gui/SessionGridView.cpp:207-210`; `requestStop` is the same non-Press branch (`SessionScheduler.cpp:407-408`) |

Press/release ordering is queue order, so the capture is race-free here: the Press command
(enqueued by `session.launch_slot` at press time, carrying press-time settings) drains before
the Release command, claims the slot and stores the pair; the Release then finds that slot. If
the press never claimed a slot, the release is the documented no-op (`SessionScheduler.cpp:400-405`).

## Pin test (new)

`tests/src/core/MidiCommandBindingsTest.cpp`:

- `aGateReleaseStopsEvenAfterTheSlotBecomesTrigger` (`:562`): Gate/none cell bound to note 60,
  press → playing; `session.set_slot` changes it to Trigger/bar mid-hold; release → slot goes
  Idle. If the release honoured the changed Trigger, it would be ignored and the cell would
  keep playing.
- `aTriggerReleaseIsIgnoredEvenAfterTheSlotBecomesGate` (`:589`): the mirror — Trigger/none
  press, reconfigure to Gate/none mid-hold, release → still Playing. Round 2 replaced the
  round-1 synchronisation (which read the audio-thread-only non-atomic `positionTicks()` from
  the test thread — a data race) with a race-free marker: after the release, a Trigger cell on
  track 1 is launched, queued *behind* the release. Its published Playing can only appear from
  a `publishColumns` pass that ran after the release was drained, and that pass stores column 0
  before column 1 (`src/core/SessionSceneFollow.cpp:340-343`), so column 0's published state
  already reflects the drained release when the marker reads Playing; then compare.
  `session.stop_all` → both Idle. No non-atomic scheduler state is read from the test thread.
- Helpers: `publishedPhase` (`:153`, atomic any-thread `columnState`), `schedulerProcessed`
  (`:159`, atomic any-thread counter), `prepareHeldSlot` (`:166`).

Mutation sensitivity (not committed): with a temporary edit making `applyCommand` honour the
Release command's own mode/quantisation instead of the stored press pair, exactly these two
tests failed (`test-2.log`: `aGateReleaseStopsEvenAfterTheSlotBecomesTrigger` — phase never
Idle; `aTriggerReleaseIsIgnoredEvenAfterTheSlotBecomesGate` — phase not Playing; 12 passed,
2 failed). The mutation was reverted (`git checkout -- src/core/SessionScheduler.cpp`) and the
suite passes again (`test-3.log`). So the test is load-bearing for the contract, not tautological.

## Test matrix

| Path | Coverage | Result |
| --- | --- | --- |
| Normal | Gate press → release with no reconfiguration stops; covered by the new Gate test's first half and the pre-existing launcher tests in the same binary | PASS (`test-3.log`, EXIT=0) |
| Failure / reconfiguration (the finding) | Mode+quantisation changed mid-hold in both directions (Gate→Trigger/bar, Trigger→Gate/none) via the real `session.set_slot` path | PASS (`test-3.log`); FAIL under the temporary mutation (`test-2.log`, EXIT=8) |
| Exhaustion (queue full / no active slot) | Code-checked: release with no claimed slot is a no-op (`SessionScheduler.cpp:400-405`); a full queue drops the release (`droppedCommands`), never half-applies changed settings. No new limit added | Code path checked |
| Audio thread | No product change. Test reads only atomic any-thread publication (`columnState` at `include/SessionScheduler.h:384`, `processedCommands` at `:305-308`); the audio-thread-only clock (`:334-336`, `:624`) is never read cross-thread (round-2 fix) | N/A to product |
| Supported platforms | Linux/Qt build in this worktree only; no platform-specific code involved | Linux PASS (`build-5.log`, `zene` EXIT=0) |

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-141.r2/logs` (round 2; the round-1
runs were in the `.r1` folder and are superseded by these). Builds from the worktree root;
ctest from `build/tests`. No command whose exit code is reported was piped.

| Command | Exit | Log |
| --- | ---: | --- |
| `cmake --build build --target MidiCommandBindingsTest -- -j4` | 0 | `build-1.log` |
| `ctest -R MidiCommandBindingsTest --output-on-failure` (unmodified product) | 0 | `test-1.log` (1/1 passed) |
| temporary mutation build (scheduler honours release params) + same ctest | 0 / 8 | `build-2.log` / `test-2.log` (2 named FAILs, 12 passed) |
| `git checkout -- src/core/SessionScheduler.cpp`, rebuild, same ctest | 0 / 0 | `build-3.log` / `test-3.log` |
| `cmake --build build --target SessionSchedulerTest SessionPerformTest SessionSchedulerRenderTest -- -j4`, `ctest -R 'SessionScheduler\|SessionPerform'` | 0 / 0 | `build-4.log` / `test-4.log` (3/3 passed) |
| `cmake --build build --target zene -- -j4` | 0 | `build-5.log` |
| git history evidence block (exact commands in the log) | 0 | `evidence-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` — all eight gates PASS |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-141` | 0 | `submit-1.log` (on commit `a47ecf741`: all rows PASS, `RESULT: PASS - submit`); `submit-2.log` is the rerun on the final tree after this report-only commit |

There is no `git apply -R fix.patch` round trip: the verdict is FALSE-POSITIVE, there is no
product hunk to reverse, and no RED/GREEN result for a product change is claimed. The mutation
run above is the sensitivity proof for the pin test.

## Self-check

- **Regression test fails with product change reverted, passes with it:** not applicable as
  stated — there is no product change (FALSE-POSITIVE). Equivalent evidence: the two new tests
  pass on the unmodified product (`test-1.log`/`test-3.log`, EXIT=0) and FAIL when the
  press-capture behaviour is temporarily mutated away (`test-2.log`, EXIT=8, both named tests),
  then pass again after the mutation is reverted (`test-3.log`, EXIT=0). No RED/GREEN product
  claim is made.
- **Deterministic, no wall-clock/sleeps/races:** the new tests synchronise only on the
  scheduler's atomic any-thread publication — `QTRY_VERIFY` on `columnState` phase and on
  `processedCommands()`. For the negative Trigger assertion, a marker cell on track 1 is
  launched queued behind the release: its published Playing proves a `publishColumns` pass ran
  after the release drain, and that pass stores column 0 before column 1
  (`SessionSceneFollow.cpp:340-343`). The round-1 cross-thread `positionTicks()` read (the
  race the reviewer flagged; `include/SessionScheduler.h:334-336` audio-thread-only, `:624`
  non-atomic) is gone — no remaining helper reads it. No fixed `qWait` sleep in the new tests;
  the QTRY timeout is only a failure bound. Local TSan does not run on this box; the argument
  above is by construction (queue order + single publish pass + atomic publication).
- **Cause complete, every caller/sibling checked:** the only `requestRelease` callers are
  `LaunchBindings::release` (`LaunchBindings.cpp:180`) and `session.release_slot`
  (`ControlCommandsSessionPerform.cpp:83`, GUI caller `SessionGridView.cpp:208`); both enqueue
  a Release command that `SessionScheduler::applyCommand` serves from the stored press pair
  (`SessionScheduler.cpp:407-408`). `requestStop` shares that branch and is likewise
  press-captured. Scene launches carry no per-note release. No caller needed a change.
- **No collateral damage:** zero product files changed — old projects, saved data, undo and
  command behaviour are byte-identical to the base. The only change is the test file plus this
  report. `MidiCommandBindingsTest.cpp` is already registered (`tests/fork-sources.txt:2983`),
  so no registration entry was needed; `feature_check.py` registration gate PASS (`gate-1.log`).
- **FALSE-POSITIVE evidence:** `src/core/SessionScheduler.cpp:394-408` (press pair stored,
  Release/Stop served from it, "a model edit mid-launch cannot half-apply") and `:137-155`
  (`releaseSlot` acting on that stored pair); press-side capture at
  `ControlCommandsSessionLaunch.cpp:173` via `ControlCommandsSessionShared.h:253-265`; the
  finding's local re-read at `src/core/LaunchBindings.cpp:180` feeds values the scheduler
  discards for a claimed slot and no-ops for an unclaimed one (`:400-405`).
- **Sibling commands:** no `ControlCommands*` file changed, so no sibling-command list arises;
  the session release/stop siblings above were checked and are consistent.
- **Realtime/undo/commands:** no audio-thread, undo or command-surface change; nothing new
  runs on any thread except the test's state polls. No control command added.
- **Completion check:** `submit_check.py ... new-p8-141` exited 0 with `RESULT: PASS - submit`
  (`submit-1.log`, on commit `a47ecf741`; `submit-2.log` is the same command rerun on the final
  tree after this report-only sentence was committed — product and test files are identical in
  both). Its five `?` items are answered by the five bullets above, in order.

## Other findings

- Not fixed here (outside the finding, deliberately not widened): `LaunchBindings::release()`
  (`LaunchBindings.cpp:180`) passes the slot's *raw* current quantisation (possibly the
  unresolved `Global=-1`) where its sibling `session.release_slot` passes the resolved value
  (`ControlCommandsSessionPerform.cpp:82-83`). Today both are discarded by
  `SessionScheduler::applyCommand`, so this is dead-value hygiene only; a future change that
  made the scheduler honour release-side parameters would need to revisit both callers together.
