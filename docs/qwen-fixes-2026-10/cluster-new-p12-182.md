FIXED

# Cluster new-p12-182

Verdict: **FIXED** (real bug: first SSDP candidate stops discovery)

## The bug

`UpnpMapper::onSsdpReadyRead()` (`src/core/PortMappingUpnp.cpp:133-144`, pre-fix) stopped the search
timer and cleared `m_searching` at the first acceptable private-host `Location`, then fetched only that
candidate's description. `onDescription()` finished the whole attempt with failure when that description
could not be read, was redirected, or was not an internet gateway
(`src/core/PortMappingUpnp.cpp:166-183`, pre-fix). A broken or irrelevant UPnP responder answering before
a working gateway therefore prevented discovery of the working router: its later SSDP response was
ignored because the search had already ended.

## The fix

Keep collecting candidates until a valid gateway is found or the search window closes:

- `src/core/PortMappingUpnp.cpp:141-147` — `onSsdpReadyRead()` no longer stops the timer on the first
  answer. Each new private-host `Location` is fetched; a repeat answer for an already-fetched location
  is ignored (`m_triedLocations`), so one device cannot flood the search with duplicate fetches.
- `src/core/PortMappingUpnp.cpp:182-209` — `onDescription()` routes unreadable (network error),
  redirected, and non-gateway descriptions to `onCandidateRejected()` instead of finishing, and assigns
  `m_service` only after `parseIgdDescription` succeeds. A rejected candidate never overwrites a valid
  service and never sends SOAP.
- `src/core/PortMappingUpnp.cpp:160-166` — `onCandidateRejected()` records the rejection reason and keeps
  searching while the window is open or another fetch is in flight; it finishes only when nothing can
  still arrive, claiming the attempt's single outcome via `tryDecide()`.
- `src/core/PortMappingUpnp.cpp:150-158` — `onSearchTimeout()` defers to a still-in-flight fetch; with
  nothing in flight it reports the recorded rejection message when candidates answered but none was a
  gateway, and keeps the plain "no UPnP router answered on this network" message for silence, so every
  pre-existing failure message is preserved for the single-candidate cases.
- `src/core/PortMappingUpnp.cpp:203-209` + `include/PortMapping.h:149,166-169` — the first valid gateway
  wins (`tryDecide()`): the timer stops, `m_service` is set, and `addMapping(m_requestedLease)` runs as
  before. Later replies for the decided attempt are ignored, so a late rejection cannot fail a won
  attempt and a late valid answer cannot start a second mapping. `m_candidatesInFlight` tracks
  concurrent description fetches so the timeout and rejection paths do not finish early.
- `src/core/PortMappingUpnp.cpp:109-112` — `map()` resets the per-search state (`m_triedLocations`,
  `m_searchFailure`, `m_candidatesInFlight`, `m_decided`); a renewal with a cached service is unchanged.

`UpnpMapper` is the only caller of `parseIgdDescription()` and `ssdpLocation()` (verified by search:
`src/core/PortMappingCodec.cpp:295,308` definitions, `src/core/PortMappingUpnp.cpp` the only production
caller). No other caller path exists. `PortMapping` (`src/core/PortMapping.cpp:169-179`) consumes only
the `finished` result, unchanged.

## Regression test

`UpnpMapperFakeRouterTest::aBadFirstCandidateDoesNotPreventFindingAWorkingGateway`
(`tests/src/core/UpnpMapperFakeRouterTestParts1.h`, declared in
`tests/src/core/UpnpMapperFakeRouterTest.cpp`) uses the existing fake-router harness on 127.0.0.1: in
`Mode::BadThenGood` the fake answers one M-SEARCH with two SSDP responses — a broken device at
`/brokenDesc.xml` (serves `NotAGateway`) first, then a working gateway at `/rootDesc.xml` serving the
normal `Description`. The test asserts the mapping succeeds via UPnP, both descriptions were fetched
exactly once, exactly one `AddPortMapping` was sent to the good gateway's `/ctl/IPConn`, and `unmap()`
sends one `DeletePortMapping`. No sleeps or injected timing: both answers are sent synchronously and the
existing `QSignalSpy::wait` / `QTRY_*` synchronisation does the waiting.

Pre-existing single-candidate behaviour is locked by the tests already in the family:
`aDeviceThatIsNotAGatewayAndAnUnreadableDescriptionAreRefusedPlainly`,
`aWanServiceWithoutControlUrlIsRefusedAndNeverTalkedTo`, and `aRedirectedDescriptionIsRefusedNotFollowed`
still see their original refusal messages (now reported at search-window close), and
`noRouterAtAllEndsTheSearchWithAPlainMessage` still sees the plain timeout message.

Threading/RT note: `UpnpMapper` runs on the main/network thread from `QNetworkReply::finished` and
`QUdpSocket::readyRead` callbacks; no render, process or mixer code is touched, and the change adds no
lock, wait or log on any audio path. Local TSan does not run on this box; the new state is only touched
from `map()`/`unmap()`, the SSDP socket, the search timer and reply callbacks of this one object, all on
its owning thread, so no new race is introduced. Stale-generation replies still return before touching
any state (`src/core/PortMappingUpnp.cpp:176-178`), and `unmap()` increments the generation, so an
in-flight fetch from a stopped attempt cannot decide the next one.

## Evidence (commands and EXIT codes, copied from the logs)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-182.r1/logs/`.
All builds: `cmake --build build --target zene UpnpMapperFakeRouterTest PortMappingCodecTest PortMappingOrchestratorTest -j4`
(run in the worktree). All tests run from `build/tests`:
`ctest -R '^(PortMappingCodecTest|PortMappingOrchestratorTest|UpnpMapperFakeRouterTest)$' --output-on-failure`.

| Step | Command | EXIT | Result |
|---|---|---:|---|
| RED build (test added, product code untouched) | `cmake --build ... > logs/build-1-red.log 2>&1; echo EXIT=$?` | 0 | Built |
| RED test | `ctest -R '^UpnpMapperFakeRouterTest$' --output-on-failure > logs/test-1-red.log 2>&1; echo EXIT=$?` | 8 | `aBadFirstCandidateDoesNotPreventFindingAWorkingGateway` FAIL: "the UPnP device that answered is not an internet gateway"; 17 passed, 1 failed |
| GREEN build | `cmake --build ... > logs/build-2-green.log 2>&1; echo EXIT=$?` | 0 | Built (first fix iteration) |
| GREEN test, attempt 1 | `ctest -R '^(PortMappingCodecTest\|PortMappingOrchestratorTest\|UpnpMapperFakeRouterTest)$' --output-on-failure > logs/test-2-green.log 2>&1; echo EXIT=$?` | 8 | 3 pre-existing single-candidate tests failed: they expected their specific refusal messages but got the plain "no UPnP router answered" timeout message (the new test passed). Fixed by reporting the recorded rejection at timeout. |
| GREEN build, attempt 2 | `cmake --build ... > logs/build-3-green2.log 2>&1; echo EXIT=$?` | 0 | Built |
| GREEN test, attempt 2 | `ctest -R '^(PortMappingCodecTest\|PortMappingOrchestratorTest\|UpnpMapperFakeRouterTest)$' --output-on-failure > logs/test-3-green2.log 2>&1; echo EXIT=$?` | 0 | 100% passed out of 3 |
| Save product patch | `git diff -- include/PortMapping.h src/core/PortMappingUpnp.cpp > logs/fix.patch; echo DIFF_EXIT=$?` | 0 | 141 lines, product files only |
| Reverse the fix | `git apply -R logs/fix.patch; echo APPLY_R_EXIT=$?` | 0 | Only the two test files remained modified |
| Proof RED build | `cmake --build ... > logs/build-4-proof-red.log 2>&1; echo EXIT=$?` | 0 | Built without the fix |
| Proof RED test | `ctest -R '^(PortMappingCodecTest\|PortMappingOrchestratorTest\|UpnpMapperFakeRouterTest)$' --output-on-failure > logs/test-4-proof-red.log 2>&1; echo EXIT=$?` | 8 | Only `aBadFirstCandidateDoesNotPreventFindingAWorkingGateway` failed (17 passed, 1 failed) — the test catches the bug |
| Restore the fix | `git apply logs/fix.patch; echo APPLY_EXIT=$?` | 0 | Product files modified again |
| Proof GREEN build | `cmake --build ... > logs/build-5-proof-green.log 2>&1; echo EXIT=$?` | 0 | Built with the fix |
| Proof GREEN test | `ctest -R '^(PortMappingCodecTest\|PortMappingOrchestratorTest\|UpnpMapperFakeRouterTest)$' --output-on-failure > logs/test-5-proof-green.log 2>&1; echo EXIT=$?` | 0 | 100% passed out of 3 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1-feature-check.log 2>&1; echo EXIT=$?` | 0 | All 8 PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

## Self-check

- **Verdict evidence (ALREADY-FIXED / FALSE-POSITIVE check)**: not applicable — the verdict is REAL, not
  ALREADY-FIXED or FALSE-POSITIVE; the pre-fix code cited above (`src/core/PortMappingUpnp.cpp:140-142`
  and `:172-181` pre-fix) shows the bug was present on this branch, confirmed by the RED run. Pre-fix `onSsdpReadyRead()` stopped searching at the first answer
  (`src/core/PortMappingUpnp.cpp:140-142` pre-fix) and `onDescription()` finished with failure on an
  invalid description (`:172-181` pre-fix); the RED run shows the exact reported scenario failing with
  "not an internet gateway" while a working gateway had already answered.
- **Deterministic regression test**: `aBadFirstCandidateDoesNotPreventFindingAWorkingGateway` sends the
  bad and good SSDP answers synchronously on 127.0.0.1 and waits on the existing signal/`QTRY`
  synchronisation. It fails without the fix (EXIT 8, proof RED) and passes with it (EXIT 0, proof GREEN);
  the full family passes in both GREEN runs. No sleeps, no injected wall-clock, no skip macros.
- **Fix at the cause, siblings checked**: the only production callers of `parseIgdDescription` /
  `ssdpLocation` are in `PortMappingUpnp.cpp` (search-verified). The three description-failure exits
  (network error, redirect, non-gateway) all route through `onCandidateRejected()`; the timeout and
  rejection paths share `tryDecide()` so exactly one outcome is reported. The cached-service renewal path
  and the SOAP paths (`onAdded`, `onExternalAddress`) are untouched.
- **No collateral damage**: all three pre-existing refusal messages and the plain timeout message are
  preserved for single-candidate cases (the three affected tests pass unchanged); `m_service` is now
  assigned only on a valid parse, which strictly removes the old "invalid description stored, then
  renewal talked to it" hazard. No saved data format changes; `PortMapping::toJson()` untouched.
  `m_triedLocations` is bounded by distinct LAN locations answering inside one 2.5 s search window.
- **Realtime / undo / commands**: no audio-thread code touched; no new control commands; nothing to undo.
- **Registration and gates**: `include/PortMapping.h`, `src/core/PortMappingUpnp.cpp`, both test files
  were already in `tests/fork-sources.txt`; this report is registered in `tests/fork-sources.txt` in the
  same commit. `feature_check.py` reports PASS on all 8 gates (EXIT 0, `logs/gate-1-feature-check.log`);
  no gate limit or baseline was changed.
- **Completion check**: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-182`
  (worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-182`) exited 0
  with `RESULT: PASS - submit` and no FAIL before this wording alignment; full output in
  `logs/submit-check-1.log`. The five `?` items it asks about are answered by the bullets above:
  red/green exit codes (8 without the fix, 0 with it; proof table), determinism (synchronous SSDP answers
  on 127.0.0.1 plus signal/`QTRY` synchronisation, no sleeps), cause/siblings (only production caller of
  `parseIgdDescription`/`ssdpLocation`, all three failure exits routed through `onCandidateRejected()`),
  collateral (original messages preserved for single-candidate cases; duplicate-location bound is one
  entry per distinct LAN answer inside the existing 2.5 s window), and the ALREADY-FIXED/FALSE-POSITIVE
  evidence check (not applicable, verdict REAL, pre-fix lines cited).

## Files committed

- `include/PortMapping.h`
- `src/core/PortMappingUpnp.cpp`
- `tests/src/core/UpnpMapperFakeRouterTest.cpp`
- `tests/src/core/UpnpMapperFakeRouterTestParts1.h`
- `tests/fork-sources.txt` (this report, fork-NEW)
- `docs/qwen-fixes-2026-10/cluster-new-p12-182.md`
