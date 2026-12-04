FIXED

# cluster new-p16-172 - the reachability field reports an unverified mapping as reachable

## Verdict: REAL

The finding points at `src/core/PortMappingPmp.cpp:37-43`; the code moved by five lines. At branch
base `8e48d6bd3` the field was:

- `src/core/PortMappingPmp.cpp:42` - `{QStringLiteral("reachable_from_internet"), ok && isPublicIPv4(externalAddress)}`
- `src/core/PortMappingPmp.cpp:43` - `{QStringLiteral("verified_from_outside"), false}`

So the JSON said `reachable_from_internet: true` for any accepted mapping whose router-reported external
address is public, and in the same object said `verified_from_outside: false`. The first claim is not
established by the second fact: the router's address classification says nothing about whether an ISP
firewall or another upstream filter drops inbound connections. Nothing in this design probes the port
from outside - `include/PortMapping.h:163-165` documents exactly that ("Never verifies reachability from
outside - that would need a server, which this design does not have - so a success means 'the router said
yes'") - so the honest report for that answer is "public address, unverified", never "reachable".

That JSON is not internal: `PortMapping::toJson()` (`src/core/PortMapping.cpp:208-216`) merges
`MappingResult::toJson()` and `CollabSession::hostState()` puts it on the wire as `host.mapping`
(`src/core/CollabSession.cpp:302`) in the `collab.state` reply. A dashboard or script reading that key was
told the port was reachable when nothing had checked.

Siblings checked, and left alone on purpose:

- `PortMapping::toJson()` - adds keys only, no reachability claim of its own; it inherits the fix.
- `UpnpMapper` and `PmpMapper` - both fill `MappingResult::externalAddress` and share this one `toJson()`; no
  second path builds that JSON.
- `CollabSession::mappedInviteAddress` (`src/core/CollabSession.cpp:96`) also classifies with
  `isPublicIPv4`, but that is the invocation decision the design documents (hand out the router's address
  when the router says the address is public); it is not a JSON claim, and changing it would stop public
  invites from working at all. It is untouched. Its local name `reachable` is noted under Other findings.

## The fix

`src/core/PortMappingPmp.cpp:37-51`:

- `public_address` - new key, `ok && isPublicIPv4(externalAddress)`: what the router actually reported.
- `reachable_from_internet` - `ok && verifiedFromOutside`, which is false: reserved for a successful
  external probe, and no probe exists in this design.
- `verified_from_outside` - now the same `verifiedFromOutside` value, so the two claims cannot disagree.

No header change, no save-format change, no control command, nothing on any audio path. The mapping JSON is
a runtime status reply only.

## Test matrix (prerequisites confirmed before editing)

| Path | Case | Covered by |
| --- | --- | --- |
| normal | router accepts, public external address (NAT-PMP/PCP and UPnP) | `aPublicRouterAddressIsReportedAsPublicAndNotAsReachable`, `theHostsMappingJsonDoesNotClaimReachabilityForAPublicAddress`, `aPublicAnswerIsReportedAsItIsAndRenewedAtHalfTheLease` |
| failure | no mapping / empty result / private external address (double NAT) | `aPublicRouterAddressIsReportedAsPublicAndNotAsReachable` (empty result), `aPrivateOrMissingExternalAddressGetsTheDoubleNatWarning`, `aUpnpFailureBecomesAnActionableMessage` |
| exhaustion | PCP and NAT-PMP retries run out, mapper reports failure | `aPublicRouterAddressIsReportedAsPublicAndNotAsReachable` (a failed attempt's result is the default `MappingResult`), plus `PortMappingCodecTest` exhaustion cases run in the family |
| reconfiguration | stop() resets the result, restart/renewal rebuilds it | `aPublicAnswerIsReportedAsItIsAndRenewedAtHalfTheLease` (stop asserts `!result().ok`), `aLateAnswerAfterStopIsIgnored`, `aRenewalAsksTheGatewayForTheSameExternalPort` |
| audio thread | not applicable: `PortMapping`/`PmpMapper`/`UpnpMapper` run on the GUI thread with Qt sockets and timers; no `Process`/`render`/play-handle code is touched, so nothing new allocates, locks or logs there | design review of the changed lines |
| platform | Qt-only (`QJsonObject`, `QHostAddress`); no platform API added; the same code builds on Qt 5 and Qt 6, and the test is inside the existing `ZENE_HAVE_COLLAB` block, which this build defines | `build/lmmsconfig.h` has `#define ZENE_HAVE_COLLAB`; family tests built and passed |

Prerequisites that exist: the ctest target `PortMappingOrchestratorTest` (tests/CMakeLists.txt:2039,
registered in tests/fork-sources.txt:3028), the fake-gateway helpers already in the file, and the
`success()` factory at `tests/src/core/PortMappingOrchestratorTest.cpp:50`.

## RED (test first, product untouched)

The new tests are `aPublicRouterAddressIsReportedAsPublicAndNotAsReachable` and
`theHostsMappingJsonDoesNotClaimReachabilityForAPublicAddress`, in the existing file for the area.
On the unfixed code the second one already exposed the defect: `reachable_from_internet` was `1` where the
tests expect `0`.

| Step | Command (`$LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-172.r1/logs`) | EXIT | Log |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target PortMappingOrchestratorTest -j4 > $LOGS/build-1.log 2>&1; echo EXIT=$?` | 0 | build-1.log |
| RED run | `cd build/tests && ctest -R '^PortMappingOrchestratorTest$' --output-on-failure > $LOGS/test-1.log 2>&1; echo EXIT=$?` | 8 | test-1.log |

`test-1.log`: `FAIL! : ...aPublicRouterAddressIsReportedAsPublicAndNotAsReachable() ... Actual (public_address ...): 0 / Expected (true): 1` and
`FAIL! : ...theHostsMappingJsonDoesNotClaimReachabilityForAPublicAddress()` - 12 passed, 2 failed.

## GREEN

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build `zene` + family | `cmake --build build --target zene PortMappingOrchestratorTest PortMappingCodecTest UpnpMapperFakeRouterTest CollabPolicyTest CollabTransportTest -j4 > $LOGS/build-2.log 2>&1; echo EXIT=$?` | 0 | build-2.log |
| Family ctest | `cd build/tests && ctest -R '^(PortMappingCodecTest|PortMappingOrchestratorTest|UpnpMapperFakeRouterTest|CollabPolicyTest|CollabTransportTest)$' --output-on-failure > $LOGS/test-2.log 2>&1; echo EXIT=$?` | 0 | test-2.log (5/5 passed) |
| The two new slots | `./PortMappingOrchestratorTest aPublicRouterAddressIsReportedAsPublicAndNotAsReachable theHostsMappingJsonDoesNotClaimReachabilityForAPublicAddress > $LOGS/test-3.log 2>&1; echo EXIT=$?` | 0 | test-3.log (4 passed, 0 failed) |

## Step 4b - the test catches the bug

Product file only in the patch; the test file stays as committed.

| Step | Command | EXIT | Log / output |
| --- | --- | --- | --- |
| Capture | `git diff -- src/core/PortMappingPmp.cpp > $LOGS/fix.patch; echo DIFF_EXIT=$?` | 0 | fix.patch (25 lines) |
| Reverse | `git apply -R $LOGS/fix.patch; echo REVERSE_EXIT=$?` | 0 | `git diff --stat` then shows only the test file |
| Rebuild reversed | `cmake --build build --target zene PortMappingOrchestratorTest -j4 > $LOGS/build-3.log 2>&1; echo EXIT=$?` | 0 | build-3.log |
| Run reversed (first attempt) | `cd build/tests && ctest -R '^PortMappingOrchestratorTest$' --output-on-failure > $LOGS/test-4.log 2>&1; echo EXIT=$?` | 8 | test-4.log: failed on the missing `public_address` key, before reaching the reachability assertion |
| Reorder test assertions (tests only) | edit `tests/src/core/PortMappingOrchestratorTest.cpp` so the reachability claim is asserted first | - | - |
| Rebuild reversed | `cmake --build build --target PortMappingOrchestratorTest -j4 > $LOGS/build-4.log 2>&1; echo EXIT=$?` | 0 | build-4.log |
| Run reversed (definitive) | `cd build/tests && ctest -R '^PortMappingOrchestratorTest$' --output-on-failure > $LOGS/test-5.log 2>&1; echo EXIT=$?` | 8 | test-5.log: `Actual (publicAnswer...reachable_from_internet): 1 / Expected (false): 0` at line 180 and the same at line 210; 11 passed, 3 failed |
| Restore | `git apply $LOGS/fix.patch; echo APPLY_EXIT=$?` | 0 | `git diff --stat` shows the product file again |
| Rebuild fixed | `cmake --build build --target zene PortMappingOrchestratorTest -j4 > $LOGS/build-5.log 2>&1; echo EXIT=$?` | 0 | build-5.log |
| Family ctest | `cd build/tests && ctest -R '^(PortMappingCodecTest|PortMappingOrchestratorTest|UpnpMapperFakeRouterTest|CollabPolicyTest|CollabTransportTest)$' --output-on-failure > $LOGS/test-6.log 2>&1; echo EXIT=$?` | 0 | test-6.log (5/5) |
| Four affected slots | `./PortMappingOrchestratorTest aPublicRouterAddressIsReportedAsPublicAndNotAsReachable theHostsMappingJsonDoesNotClaimReachabilityForAPublicAddress aPublicAnswerIsReportedAsItIsAndRenewedAtHalfTheLease aPrivateOrMissingExternalAddressGetsTheDoubleNatWarning > $LOGS/test-7.log 2>&1; echo EXIT=$?` | 0 | test-7.log (6 passed, 0 failed) |

## Collab surface (the consumer of this JSON)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Wrong-target build attempt | `cmake --build build --target CollabPanelTest ControlCollab -j4 > $LOGS/build-6.log 2>&1; echo EXIT=$?` | 2 | build-6.log: `No rule to make target 'ControlCollab'` - `ControlCollab` is a ctest test, not a build target; `CollabPanelTest` itself linked ("Built target CollabPanelTest") |
| Build the real targets | `cmake --build build --target zene CollabPanelTest -j4 > $LOGS/build-7.log 2>&1; echo EXIT=$?` | 0 | build-7.log |
| Collab surface tests | `cd build/tests && ctest -R '^(CollabPanelTest|ControlCollab)$' --output-on-failure > $LOGS/test-8.log 2>&1; echo EXIT=$?` | 0 | test-8.log (2/2 passed) |

## Regression test change worth naming

`aPublicAnswerIsReportedAsItIsAndRenewedAtHalfTheLease` (`tests/src/core/PortMappingOrchestratorTest.cpp:139-141`)
asserted the old overclaim (`QVERIFY(reachable_from_internet)`), i.e. it encoded the bug. It now asserts
`public_address == true` **and** `reachable_from_internet == false` - one assertion more than before, not
one less. `aPrivateOrMissingExternalAddressGetsTheDoubleNatWarning` gained `public_address == false` next to
its existing `reachable_from_internet == false`. No assertion, gate or ratchet was loosened and no test was
skipped or removed.

## Gates - `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`

`> $LOGS/gates-1.log 2>&1; echo EXIT=$?` -> **EXIT=0**, log gates-1.log:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Registration

Both changed files were already registered in `tests/fork-sources.txt` - `src/core/PortMappingPmp.cpp` at
line 2230 and `tests/src/core/PortMappingOrchestratorTest.cpp` at line 3028 - so
`tests/upstream-modifications.txt` needs no entry and no list file changed. No new product file was added.

## Collateral damage

- Old projects and saved data: untouched. `MappingResult` and its JSON are runtime state; nothing here is
  serialized into a project or a preset.
- Other callers that legitimately exceed a limit: none introduced; no limit or check was added.
- Behaviour outside the bug: `ok`, `method`, `external_address`, `external_port`, `lifetime_s` and
  `message` are unchanged; the warning text and the renewal schedule are unchanged; UPnP, PCP and NAT-PMP
  answers all reach the changed function and get the same honest pair.
- Realtime, undo, commands: no audio-thread code, no undo step, no control command added or removed.

## Self-check

Answers to the five submit-check ASK items, then the remaining checklist:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Reverted: `git apply -R $LOGS/fix.patch` -> EXIT=0, rebuilt (`build-4.log`, EXIT=0), ran
   `ctest -R '^PortMappingOrchestratorTest$'` -> **EXIT=8**, `test-5.log`:
   `Actual (publicAnswer...reachable_from_internet): 1 / Expected (false): 0` at line 180, the same at
   line 210 in `theHostsMappingJsonDoesNotClaimReachabilityForAPublicAddress`. Restored:
   `git apply $LOGS/fix.patch` -> EXIT=0, rebuilt (`build-5.log`, EXIT=0), same ctest selection ->
   **EXIT=0** (`test-6.log`, 5/5 targets; `test-7.log`, the four affected slots, 6 passed, 0 failed).
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values
   it uses)."** Both new tests are synchronous: they call `MappingResult::toJson()` on a value built by the
   existing `success()` factory (`tests/src/core/PortMappingOrchestratorTest.cpp:50`) and
   `PortMapping::toJson()` after injecting the mapper's answer with
   `emit pmp->finished(success(...))` - the signal is emitted directly, so there is no socket, no timer, no
   `QTest::qWait`, no `QTRY_*`, no `QSignalSpy` wait and no clock read. The injected values are literals:
   public `8.8.8.8` (NAT-PMP), public `8.8.4.4` (UPnP), private `192.168.50.2`, and the default
   `MappingResult()` for a failed/exhausted attempt. A run of the two slots (`test-3.log`) finishes in 3 ms.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and
   stays consistent."** The one producer of this JSON is `MappingResult::toJson()`
   (`src/core/PortMappingPmp.cpp:37-51`); `PortMapping::toJson()` (`src/core/PortMapping.cpp:208-216`)
   merges it, and `CollabSession::hostState()` (`src/core/CollabSession.cpp:302`) publishes it as
   `host.mapping` in `collab.state`. Both mapper families - PCP/NAT-PMP and UPnP - fill
   `MappingResult::externalAddress` and reach this same function, so there is no second JSON path to keep in
   step; `test-7.log` covers NAT-PMP, UPnP, private and empty answers, and `test-8.log` covers the collab
   surface. `CollabSession::mappedInviteAddress` (`src/core/CollabSession.cpp:96`) is the only other
   `isPublicIPv4` classification, and it is the documented invite decision (not a JSON claim), left as it is
   and named under Other findings. No header changed, so no other target's declarations moved.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers that legitimately exceed it."** The change is inside a runtime status
   reply: `MappingResult` and `PortMapping` are never serialized into a project, preset or settings file, so
   loading and saving are untouched. No limit, bound or check was added. The other keys (`ok`, `method`,
   `external_address`, `external_port`, `lifetime_s`, `message`, and the host's `busy`, `gateway`,
   `gateway_guessed`, `lan_address`, `internal_port`) are byte-for-byte the same; the warning text and the
   half-lease renewal schedule are unchanged, and `test-6.log` shows the five port-mapping/collab targets
   still passing. `test-8.log` shows `CollabPanelTest` and `ControlCollab` passing.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
   that shows it."** Not applicable - the verdict is FIXED, and the defect is in the code itself:
   `src/core/PortMappingPmp.cpp:42-43` at base `8e48d6bd3` asserted `reachable_from_internet` from
   `isPublicIPv4(externalAddress)` while hard-coding `verified_from_outside: false` beside it, against the
   documented contract at `include/PortMapping.h:163-165` that this design never verifies reachability.

Remaining checklist:

- Family unaffected: `test-6.log`, 5/5 ctest targets passed.
- Consumer surface unaffected: `test-8.log`, 2/2 passed.
- Gates: `gates-1.log`, RESULT: PASS, exit 0.
- No skips added; no gate or ratchet edited; no control command added; nothing under `src/gui` changed, so
  no GUI harness or screenshot applies.
- Every build and test log for this cluster is in
  `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-172.r1/logs` (build-1..7, test-1..8, gates-1,
  submit-1, fix.patch).

## Other findings

- `src/core/CollabSession.cpp:96` names its predicate `reachable` while it only classifies the address. It is
  behaviour the design documents (public invites follow the router's answer), so it is not changed here; only
  the JSON that states reachability was wrong. Renaming it would be a separate, cosmetic job.
- `cmake --build ... --target ControlCollab` fails: `ControlCollab` is a ctest test name, not a build target
  (build-6.log). Harmless, but the target list in some older fix reports suggests it is buildable.
