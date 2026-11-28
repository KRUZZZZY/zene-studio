FIXED

# Cluster 5712 - existing route writes publish an incomplete inverse

## Verdict: REAL
`handleRouteWrite` (src/core/ControlCommandsMixerRoutes.cpp, `inverseArgs` built from `channel` and `to` only) published, for a write over an EXISTING send, an inverse carrying just the two endpoints even though `before` held the captured `amount` and `pre_fader` (`mixerRouteBeforeState`, src/core/ControlMixerSupport.cpp:244). Replaying `mixer.send_to {channel,to}` writes amount 1.0 / pre_fader false (defaults, `handleRouteWrite` amount default 1.0), so the prior state was lost.

Two further facts found while fixing:
* `mixer.route_to`'s schema has no `amount` property (additionalProperties:false, ControlVocabulary.cpp:66) and always writes unity, so the inverse of a route_to over an existing send of another amount cannot be expressed through route_to. The existing-edge inverse now goes through `mixer.send_to` for both verbs.
* Sibling: `handleSidechainWrite` had the identical defect (inverse without `amount` / `tap_point`, although `before` captured both via `mixerSidechainBeforeState`, ControlMixerSupport.cpp:256). Fixed in the same way.

## Fix
New helper `restoreArgs(ends, before, keys)` in ControlCommandsMixerRoutes.cpp: channel/to, plus the captured keys when the edge existed. Used for the route write (`amount`, `pre_fader`; inverse op `mixer.send_to`) and the sidechain write (`amount`, `tap_point`). New-edge case unchanged (`mixer.route_remove` / `control.undo` with endpoints only). No command added; the recorded undo step (`recordMixerRouteStep`) is untouched.

## Tests (tests/src/core/MixingRoutingTest.cpp)
`anExistingSendWriteInverseRestoresAmountAndPreFader`, `anExistingRouteToWriteInverseRestoresAmountAndPreFader`, `anExistingSidechainWriteInverseRestoresAmountAndTapPoint`: write, rewrite, replay the published inverse, assert amount 0.37 and pre_fader / tap point restored. Deterministic, no timing.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5712.r1/logs)
* RED (test only, no fix): `cmake --build build --target zene MixingRoutingTest -j4 > build-1.log` EXIT=0; `cd build/tests && ctest -R '^MixingRoutingTest$' --output-on-failure > test-1.log` EXIT=8 (the 3 new tests fail: Actual 1, Expected 0.37).
* GREEN (fix): build-2.log EXIT=0; test-2.log EXIT=0 (100% passed).
* 4b: `git diff -- src/core/ControlCommandsMixerRoutes.cpp > fix.patch && git apply -R fix.patch` EXIT=0; build-3.log EXIT=0; test-3.log EXIT=8 (3 new tests fail); `git apply fix.patch` EXIT=0; build-4.log EXIT=0; test-4.log EXIT=0.
* Gates: `python3 .../feature_check.py <worktree> > gates-1.log` EXIT=0, RESULT: PASS (8 PASS lines).

Note: with the fix reverted, `routeChangesMarkTheProjectModified` also failed in the same run (state left by the new tests' unrestored replays); it passes with the fix. I did not run other ctest families beyond MixingRoutingTest.

## Other findings
None.

Delegation: Haiku ran the RED build/test, and the GREEN / revert / re-apply sequence (builds, ctest, git apply) and reported exit codes, which I checked against the logs.

## Self-check
* Test fails without the fix, passes with it: RED test-1.log ctest EXIT=8 (no fix); fix reverted via `git apply -R fix.patch` (EXIT=0), build-3.log EXIT=0, test-3.log EXIT=8 with the 3 new tests failing (Actual 1, Expected 0.37); `git apply fix.patch` EXIT=0, build-4.log EXIT=0, test-4.log ctest EXIT=0; GREEN test-2.log EXIT=0.
* Deterministic: the tests drive `ControlRegistry::invoke` synchronously with fixed amounts (0.37, 1.5), read the published `control.transactions` record and replay its inverse; no sleeps, timers, threads or wall-clock values, and nothing renders audio.
* Cause and completeness: the inverse is built in one place per verb family. Fixed both handlers that built endpoint-only inverses with a captured `before` (`handleRouteWrite`, `handleSidechainWrite`). `handleSendMany` calls `handleRouteWrite` and its own `control.undo` payload is unaffected. `removeRegularSend` / `removeSidechainSend` already publish full state (control.undo / amount + tap_point). Searched tests/src for other readers of the `mixer.route_to` inverse: none (only the new test).
* Collateral damage: no saved-data or project-format change (only the transaction payload's `inverse` field changes); no new limits or checks; the replayed values come from the live model so they are inside the 0..2 range `validSendAmount` accepts; the new-edge inverse (route_remove / control.undo, endpoints only) is unchanged; no audio-thread code touched; no control command added; the recorded undo step is untouched, so undo remains one step. Behaviour change worth knowing: for an existing edge, the route_to write's inverse op is now `mixer.send_to` (was `mixer.route_to`).
* Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE, so no file:line exoneration is needed; the defect is at ControlCommandsMixerRoutes.cpp (`inverseArgs`, before the fix) as described above.
