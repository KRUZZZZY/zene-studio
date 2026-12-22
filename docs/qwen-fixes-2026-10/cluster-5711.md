FIXED

# Cluster 5711: Failed route creation leaves an undo action behind

## Decision: REAL (at the handler), with a narrower reachable surface than reported

Both route-write handlers in `src/core/ControlCommandsMixerRoutes.cpp` recorded
the undo step BEFORE asking the mixer to create the route, and returned a
failure when creation returned null:

- `handleRouteWrite` (lines 160-168 pre-fix): `recordMixerRouteStep(...)`
  then `mixer->createChannelSend(...)`; on `nullptr` it returned `Refused`
  with the step already pushed. Covers `mixer.route_to`, `mixer.send_to`, and
  `mixer.send_many` (which calls `handleRouteWrite` directly, bypassing the
  registry).
- `handleSidechainWrite` (lines 222-233 pre-fix): the identical ordering
  with `recordMixerSidechainStep(...)` then
  `mixer->createSidechainSend(...)`. Covers `mixer.sidechain_to`.

Two facts narrow (but do not remove) the surface, and both were verified this
session:

1. The finding's headline scenario — "attempt a cycle-forming route that the
   mixer refuses, then `control.undo`" — does NOT reach the recording line:
   `resolveRoutingEnds` (`src/core/ControlMixerSupport.cpp:220-241`) asks
   `Mixer::isInfiniteLoop` FIRST and refuses a cycle (or a master send)
   before anything is written, and the file's own comment at :216-218 states
   exactly that intent. Self-routing is refused at :210-215 likewise.
2. A failed top-level command through `ControlRegistry::runHandler` is
   already settled by cluster 4039: `settledStepSerial`
   (`src/core/ControlRegistry.cpp:414-421`) rolls back the step a failed
   mutating call left, before coalescing/recording. Measured this session:
   the direct registry path and a nested-outer-success path both leave no
   step WITH and WITHOUT this fix, so they cannot serve as the regression.

What remains real, and is proven RED below, is the handler's own invariant
on the path that bypasses that rollback — `mixer.send_many` calls
`handleRouteWrite` directly (`ControlCommandsMixerRoutes.cpp:407`) — and on
any engine refusal that pre-validation cannot see. One such refusal is
reachable today and deterministic: a regular 1->2 send plus a DEFERRED
sidechain 2->1. `checkInfiniteLoop` skips deferred edges
(`src/core/Mixer.cpp:2091-2096`), so `resolveRoutingEnds` permits a 1->2
sidechain write, but `Mixer::createSidechainSend` refuses it outright via
`checkSidechainCycle` (`src/core/Mixer.cpp:1871-1874`, cycle made of
sidechain sends alone). Pre-fix, the handler had already pushed the undo
step; post-fix it pushes none.

## Fix (at the cause, 1 product file)

`src/core/ControlCommandsMixerRoutes.cpp`: in both handlers, capture
`before`, call the engine, and record the step only after the non-null
check — the captured before-state is retained exactly as before:

- `handleRouteWrite`: `recordMixerRouteStep(...)` moved from before
  `createChannelSend` (was line 161) to after the nullptr refusal check
  (now line 168).
- `handleSidechainWrite`: `recordMixerSidechainStep(...)` moved likewise
  (now line 233).

Siblings checked: `removeSidechainSend` / `removeRegularSend` record after
their existence checks and before deleting a route that is known present —
no creation refusal is possible there, unchanged. `ControlCommandsW3Engine::
makeReceive` creates before any undo recording and deletes on later failure
— unchanged. The Lua `zene.command` path dispatches through
`ControlRegistry::invoke` (`src/core/ScriptCommandBridge.cpp:401`), so it
never had the direct-call leak; `handleSendMany` is the one direct caller
and is covered by the same two-line move. No control command was added (the
`ControlCommandsSnapshot` canary is untouched), no save/load format or limit
changed, and nothing runs on the audio thread — the reorder is within the
existing control-thread handler, undo stays one honest step.

## Regression test

New test file `tests/src/core/RouteRefusalUndoTest.cpp` (registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt`
in the same commit; the slot was moved out of `MixingRoutingTest.cpp`
because that file is at its file-length baseline and the gate refuses
growth there — see the gates row below). Slot
`aRefusedSidechainCreationLeavesNoUndoStep` builds the deferred-cycle
setup above, clears the journal, invokes the registered
`mixer.sidechain_to` handler DIRECTLY via
`ControlRegistry::command(id)->handler` — the exact call shape
`handleSendMany` uses, bypassing the registry rollback that would mask the
bug — and asserts: refused result, no 1->2 sidechain send, undo depth
unchanged, `canUndo()` false. A control case then asserts a normal
sidechain send still records exactly one step and one `control.undo`
removes it. Deterministic: no timing, sleeps, threads or sockets; the
refusal is the engine's own `checkSidechainCycle` judgement.

Test matrix:
- normal path: control case (accepted creation, one step, undo removes it).
- failure: deferred-cycle refusal (RED without fix, GREEN with it).
- exhaustion / bounds: not applicable — no limit is added; the journal
  bounds are untouched.
- reconfiguration: not applicable.
- audio thread: unchanged; no allocation/lock/log added on any render path.
- platform: plain Qt/C++20, `QVERIFY` used throughout (no `Q_ASSERT`-only
  checks).

Note on the file-length gate: the regression first sat in
`MixingRoutingTest.cpp`, which is already at/over its ratchet baseline;
`feature_check.py` then failed that row ("new file over 500 lines ...
(535)"). The slot was therefore moved to its own registered file
(`RouteRefusalUndoTest.cpp`, ~130 lines) and `MixingRoutingTest.cpp`
restored to its exact HEAD content plus nothing; the file-length row now
passes with no item in this cluster's files (gates-6.log).

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5711.r1/logs`)

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED build (first test draft, registry path) | `cmake --build build --target MixingRoutingTest -j4` | build-1-red.log | 0 |
| RED run (registry path — passed, masked by 4039) | `ctest -R '^MixingRoutingTest$' --output-on-failure` (from build/tests) | test-1-red.log | 0 |
| RED run (nested outer) — also passed, masked | `./MixingRoutingTest aRefusedSidechainCreationLeavesNoUndoStep -v2` | test-2b-red-verbose.log | 0 |
| RED run (send_many master — pre-check refused whole call) | same | test-3-red-sendmany.log | 1 |
| GREEN build (fix applied) | `cmake --build build --target zene MixingRoutingTest -j4` | build-13-green-final.log | 0 |
| GREEN run | `ctest -R '^MixingRoutingTest$' --output-on-failure` | test-10-green-final.log | 0 |
| Family build | `cmake --build build --target MixerRoutingBackwardCompatTest PhaseDSidechainTest MixingRoutingTest -j4` | build-14-family.log | 0 |
| Family run | `ctest -R '^(MixerRoutingBackwardCompatTest\|PhaseDSidechainTest\|MixingRoutingTest)$' --output-on-failure` | test-12-family-built.log | 0 (3/3 passed) |
| 4b revert | `git diff HEAD~1 -- src/core/ControlCommandsMixerRoutes.cpp > logs/fix.patch && git apply -R logs/fix.patch` | — | 0 |
| 4b RED build | `cmake --build build --target RouteRefusalUndoTest -j4` | build-18-red-4b-moved.log | 0 |
| 4b RED run | `ctest -R '^RouteRefusalUndoTest$' --output-on-failure` | test-14-red-4b-moved.log | 8 (`Actual (depthAfterRefusal): 1, Expected (depthBefore): 0` at RouteRefusalUndoTest.cpp:124) |
| 4b reapply | `git apply logs/fix.patch` | — | 0 |
| 4b GREEN build | `cmake --build build --target zene RouteRefusalUndoTest MixingRoutingTest -j4` | build-19-green-moved-final.log | 0 |
| 4b GREEN run | `ctest -R '^(RouteRefusalUndoTest\|MixingRoutingTest\|MixerRoutingBackwardCompatTest\|PhaseDSidechainTest)$' --output-on-failure` | test-15-green-moved-family.log | 0 (4/4 passed) |
| Gates (final) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-6.log | 0 (every row PASS, RESULT: PASS) |

The broad family pattern `Mixer|Mixing|Routing|Sidechain` exited 8 only
because most family binaries were never built in this tree ("Not Run");
the built family targets above all pass.

## Self-check

- **Fails without the fix, passes with it:** yes, at the direct-handler
  level (test-14-red-4b-moved.log EXIT 8 vs test-15-green-moved-family.log
  EXIT 0, both after the recorded revert/reapply against `HEAD~1`).
  Earlier drafts through the registry passed both ways because cluster
  4039's rollback masks the handler ordering there — that is stated
  plainly above rather than claimed as coverage.
- **Deterministic:** yes — engine-judged refusal, no clock/sleep/thread.
- **At the cause and complete:** both handlers named in the finding are
  reordered; the only direct caller (`handleSendMany`) needs no change
  because it delegates to the fixed function; removal siblings checked
  and correctly unchanged.
- **No collateral damage:** successful paths record the identical step
  with the identical captured before-state (control case + family run);
  no format, limit, or command-set change.
- **Realtime/undo/commands:** control-thread only; one step per successful
  write as before; no new command.
- **Gates:** `feature_check.py` RESULT: PASS (gates-6.log, EXIT 0) — the
  regression lives in its own registered file, so no new file-length or
  complexity item is introduced in this cluster's files and no baseline
  was moved.

## Other findings

- The regular-send nullptr branch in `handleRouteWrite` has no reachable
  engine refusal today (existing-route update or unconditional
  `createRoute` except self, already refused in pre-validation). The
  reorder is still correct there: it costs nothing and keeps the handler
  honest if the engine gains a refusal.
- `Mixer::createChannelSend`'s existing-route update path returns the
  route without any cycle check of its own — pre-validation is the only
  guard, which is the documented design (`ControlMixerSupport.h:107-109`).
