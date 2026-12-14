FIXED

# Cluster new-p16-174-port — Port zero is sent as an internal mapping port

Manual reconciled transplant onto train-73/74 (`f014192e80`) of the round-1 fix
`f39a8fe60b` (cluster new-p16-174) — not a cherry-pick. This base already carries the
p17-130 busy-during-renewal fix (`PortMapping::renew()` raises `m_busy`,
`src/core/PortMapping.cpp:210` area, `m_busy = true;` at the top of `renew()`), which
the transplant leaves untouched; the port-0 guard and its two tests were absent here
(`portZeroIsRefusedInsteadOfBeingMapped`, `aRefusedStartCancelsThePreviousMappingAndAllowsTheNext`,
`internalPort == 0` all had no matches in this worktree before the edit).

## Decision: REAL

At this base `PortMapping::start(quint16 internalPort)` (`src/core/PortMapping.cpp:115`)
ran `stop()`, set `m_internal = internalPort` and `m_busy = true`, then called
`m_pmp->map(m_internal, m_internal, PmpLifetimeS)` (or `m_upnp->map(...)` with no gateway)
with no check for port 0 anywhere in `PortMapping*.cpp`. Neither mapper rejects the port,
so a router was asked to open internal port 0 — bind()'s "any free port", never a listening
endpoint — and a router echoing it back would read as a success for a port nobody can
connect to.

Reachability: the only production caller is `CollabSession::host`
(`src/core/CollabSession.cpp:195` `m_mapping->start(m_host->port())`), and
`CollabHost::port()` is `m_server->serverPort()` (`src/core/CollabHost.cpp:176-179`), so
no command/GUI path reaches 0 today; this is the missing precondition of the exported
`PortMapping` API. The port-0 guard therefore emits a refusal from `finished()` instead
of asking either mapper.

## Fix

- `src/core/PortMapping.cpp:119-127` — after `stop()` and `m_internal = internalPort`,
  before `m_busy = true`: `start(0)` sets the refusal message, emits `finished(m_result)`
  with `ok == false` (and `busy()` false, `m_stopped` stays true so late answers from the
  canceled attempt stay ignored) and returns before gateway discovery and before either
  mapper is asked.
- `include/PortMapping.h:172-174` — the declaration's contract comment (port 0 asks
  neither mapper; refusal via `finished()`, `busy()` false). Declaration and definition
  changed together; `renew()` and the p17-130 text are untouched.

Mappers (`PmpMapper::map`, `UpnpMapper::map`) are deliberately unchanged: they are the
request codecs the orchestrator drives, and a second check there would duplicate the
guard and change the codec contract pinned by `PortMappingCodecTest` /
`UpnpMapperFakeRouterTest`.

## Test matrix

| Path | Case | Test |
| --- | --- | --- |
| normal | `start(41740)` against a loopback gateway still sends the request after a refusal | `aRefusedStartCancelsThePreviousMappingAndAllowsTheNext` (after the refusal) and existing `PortMappingCodecTest::stopCancelsAPendingPortMapping`, `renewalKeepsLeaseRenewing` |
| failure | `start(0)` → one `finished`, `ok` false, message names port 0, `busy()` false, no renewal, no datagram at the NAT-PMP gateway or the SSDP search socket | `portZeroIsRefusedInsteadOfBeingMapped` (`tests/src/core/PortMappingOrchestratorTest.cpp:395`) |
| exhaustion | not applicable: the orchestrator has no retry of its own, and the refusal never starts `PmpMapper`'s retry schedule | same test's "no datagram" assertions |
| reconfiguration | a live mapping (result + renewal plan) replaced by `start(0)`: result cleared, renewal cancelled, next real `start()` still works | `aRefusedStartCancelsThePreviousMappingAndAllowsTheNext` (`:429`) |
| audio thread | `PortMapping`/`PmpMapper`/`UpnpMapper` are UI/control side (QTimer, QUdpSocket, QNetworkAccessManager); no process/render code touched | — |
| platforms | inside `#ifdef ZENE_HAVE_COLLAB`; no Qt-6-only API added (QHostAddress, QUdpSocket, QSignalSpy already used here); compiled-out branch unchanged | — |

Prerequisites confirmed before editing: target `PortMappingOrchestratorTest` registered
and buildable (`build-1-red-test.log`, EXIT=0); seam `PortMapping::setTestEndpoints`
exists (`include/PortMapping.h:199`, `src/core/PortMapping.cpp:153`); product and test
files already in `tests/fork-sources.txt` (feature-check `fork-sources` PASS, so no list
change and no new file).

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-174-port.r3/logs`. Every
command below was run unpiped with output redirected to the named log.

```
cmake --build build --target PortMappingOrchestratorTest -j4 > $LOGS/build-1-red-test.log 2>&1   # EXIT=0
cd build/tests && ctest -R '^PortMappingOrchestratorTest$' --output-on-failure > $LOGS/test-1-red.log 2>&1   # EXIT=8
cmake --build build --target zene PortMappingOrchestratorTest PortMappingCodecTest UpnpMapperFakeRouterTest CollabPolicyTest -j4 > $LOGS/build-2-green.log 2>&1   # EXIT=0
cd build/tests && ctest -R '^(PortMappingOrchestratorTest|PortMappingCodecTest|UpnpMapperFakeRouterTest|CollabPolicyTest)$' --output-on-failure > $LOGS/test-2-green.log 2>&1   # EXIT=0
cmake --build build --target CollabPanelTest CollabTransportTest -j4 > $LOGS/build-3-collab-targets.log 2>&1   # EXIT=0
cd build/tests && ctest -R '^(Collab|PortMapping|UpnpMapper)' --output-on-failure > $LOGS/test-3-collab-family.log 2>&1   # EXIT=0
git diff -- include/PortMapping.h src/core/PortMapping.cpp > $LOGS/fix.patch && git apply -R $LOGS/fix.patch   # EXIT=0
cmake --build build --target zene PortMappingOrchestratorTest -j4 > $LOGS/build-4-reversed.log 2>&1   # EXIT=0
cd build/tests && ctest -R '^PortMappingOrchestratorTest$' --output-on-failure > $LOGS/test-4-reversed-red.log 2>&1   # EXIT=8
git apply $LOGS/fix.patch   # EXIT=0
cmake --build build --target zene PortMappingOrchestratorTest PortMappingCodecTest UpnpMapperFakeRouterTest CollabPolicyTest -j4 > $LOGS/build-5-restored.log 2>&1   # EXIT=0
cd build/tests && ctest -R '^(PortMappingOrchestratorTest|PortMappingCodecTest|UpnpMapperFakeRouterTest|CollabPolicyTest)$' --output-on-failure > $LOGS/test-5-restored-green.log 2>&1   # EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOGS/feature-check-1.log 2>&1   # EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-174-port > $LOGS/submit-check-1.log 2>&1   # see Self-check
```

RED (`test-1-red.log`, EXIT=8): `portZeroIsRefusedInsteadOfBeingMapped() '!mapping.busy()' returned FALSE` (Loc :416);
`aRefusedStartCancelsThePreviousMappingAndAllowsTheNext() Actual (finished.size()): 1 Expected (2)` (Loc :453);
`Totals: 15 passed, 2 failed`.

GREEN (`test-2-green.log`, EXIT=0): 4/4 passed (CollabPolicyTest, PortMappingCodecTest,
PortMappingOrchestratorTest, UpnpMapperFakeRouterTest). Wider family
(`test-3-collab-family.log`, EXIT=0): 6/6 passed, adding CollabTransportTest and CollabPanelTest.

4b (`test-4-reversed-red.log`, EXIT=8): same two failures with the product patch reversed;
restored (`test-5-restored-green.log`, EXIT=0): 4/4 passed.

Gates (`feature-check-1.log`, EXIT=0): all rows PASS — fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity
(no new item), file-length (no new item). RESULT: PASS.

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** Reverted (`git apply -R fix.patch`, build EXIT=0): ctest EXIT=8, both new cases
  failing (`test-4-reversed-red.log`, Loc :416 and :453); restored (`git apply fix.patch`,
  build EXIT=0): ctest EXIT=0, 4/4 family passed (`test-5-restored-green.log`).
* **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
  injected values it uses).** Uses `PortMapping::setTestEndpoints` to point both mappers
  at sockets bound on 127.0.0.1, plus `PmpMapper::setRetrySchedule({60000})` (a failure
  bound, never waited for). The refusal is synchronous: `start(0)` emits one `finished`,
  asserted immediately. The only wait is `QTRY_VERIFY_WITH_TIMEOUT(..., 5000)` after a
  genuine `start(41740)`, an upper bound on an event-loop-driven datagram, not a sleep.
* **The fix is at the cause and complete: every caller and sibling of what you changed was
  checked and stays consistent.** The one production caller is `CollabSession::host`
  (`src/core/CollabSession.cpp:195`) passing the bound port (`CollabHost::port()`,
  `src/core/CollabHost.cpp:176-179`) — never 0 when the bind succeeded, so its behaviour
  is unchanged. `renew()` is armed only after a success, so it never carries 0 and is
  untouched (p17-130 busy text preserved). `start()` remains the single public entry;
  header declaration/comment and definition changed together.
* **No collateral damage: old projects and saved data still load as before, and any limit
  or check you added does not hit other callers that legitimately exceed it.** No project,
  save, undo or command data is touched: one branch in a network helper; only port 0
  (which has no endpoint to map) changes behaviour. Every real port still runs the old
  path — proven by the unchanged codec/UPnP/collab runs above and the post-refusal
  `start(41740)` case.
* **Realtime, undo and commands.** Nothing runs on the audio thread (QTimer, QUdpSocket,
  QNetworkAccessManager on the control side). No control command added or changed, so
  `ControlCommandsSnapshot` does not move; no undo step involved.
* **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it.** Not applicable — verdict is FIXED; pre-fix code is
  cited under "Decision".

## Files

* `src/core/PortMapping.cpp` — the port-0 guard in `start()`.
* `include/PortMapping.h` — the contract comment at `:172-174`.
* `tests/src/core/PortMappingOrchestratorTest.cpp` — the two regressions appended after
  the p17-130 tests (`:393-463`) and the merged file header comment (`:26-34`, keeping the
  p17-130 busy wording and adding the `start()`-via-seam wording).
* `docs/qwen-fixes-2026-10/cluster-new-p16-174-port.md` — this report.

Both product/test files are already registered in `tests/fork-sources.txt`; no
registration change. No duplicate slots: the two new test functions appear exactly once.

## Other findings

* `PortMapping::stop()` does not clear `m_gateway`/`m_local`, so `toJson()` keeps
  reporting the last attempt's gateway and LAN address after a stop. Pre-existing,
  outside this finding, not touched.
