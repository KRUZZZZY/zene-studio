FIXED

# Cluster new-p17-130 — the busy status stays false during lease renewal

`PortMapping::renew()` started the mapper's request without raising `m_busy`, so
`toJson()`'s `busy` (and `PortMapping::busy()`) reported idle while the renewal was in
flight. The fix is one assignment at the cause; the completion paths already clear it.

## The verdict: REAL

* `src/core/PortMapping.cpp:201-209` (`PortMapping::renew()`) asked the mapper for the same
  external port again and touched no state; `m_busy` was only raised by `start()`
  (`:119`, before its own request) and cleared by `stop()` (`:153`),
  `onUpnpFinished()` (`:173`) and `succeed()` (`:183`). A lease timer firing between two
  answers therefore left `m_busy` at its post-success value, `false`.
* `busy` is published state: `src/core/PortMapping.cpp:214` inserts `m_busy` into
  `toJson()`, and `CollabSession::hostState()` puts that object into
  `collab.get_state`'s `host.mapping` (`src/core/CollabSession.cpp:302`).
* It is also a contract other code reads: `src/core/CollabSession.cpp:85-88` answers a
  `scope: "public"` invite with `kind: busy` while `mapping.busy()` - "the router is still
  being asked to open the port; try again in a few seconds" - so `busy` means "a request
  to the router is in flight" (`start()`'s own use of it). A renewal is exactly that
  request, and it was reported as idle.

## The fix

`src/core/PortMapping.cpp:201-209` — `renew()` now raises `m_busy` before it starts the
request, with a comment saying why:

```cpp
void PortMapping::renew()
{
	// The same request again extends the lease (RFC 6886 3.3; UPnP replaces its own entry). Asking the router is a
	// request in flight like the first one, so busy says so until the mapper answers - or its fallback does, or stop()
	// cancels it.
	m_busy = true;
	if (m_result.method == QLatin1String("upnp")) { m_upnp->map(m_internal, m_result.externalPort, UpnpLeaseS, m_local); }
	else { m_pmp->map(m_internal, m_result.externalPort, PmpLifetimeS); }
}
```

No clearing code was added, because every way a renewal can end already clears the flag,
and each one was checked against the code:

| how the renewal ends | where `m_busy` is cleared |
|---|---|
| the answer is a success (either mapper) | `succeed()`, `src/core/PortMapping.cpp:183` |
| the UPnP fallback fails | `onUpnpFinished()`, `:173` |
| `stop()` / `start()` / destruction while a renewal is out | `stop()`, `:153` |
| the mappers give up (their own retry schedule and search timeout end in `finish(false, ...)`: `src/core/PortMappingPmp.cpp:162-174`, `src/core/PortMappingUpnp.cpp:143-147`) | the failure paths above |

So `busy` cannot stick at `true`: the PCP/NAT-PMP attempt always ends in a `finished`
signal (`PmpMapper::onTimeout()` exhausts the schedule and finishes), the UPnP search
always ends in `onSearchTimeout()`'s finish or an HTTP transfer timeout, and `stop()`
clears the flag whatever the mappers do. `m_stopped` still discards a late answer, so a
renewal canceled by `stop()` cannot clear or set anything afterwards.

## The regression test

`tests/src/core/PortMappingOrchestratorTest.cpp` (existing file for this area):

* `aRenewalReportsBusyUntilTheRouterAnswers()` (`:302`) — the normal path. A successful
  mapping is injected (`emit pmp->finished(...)`, the file's existing seam), the renewal is
  run by firing the plan's own timer signal
  (`QMetaObject::invokeMethod(renew, "timeout", Qt::DirectConnection)`), and the test
  asserts `busy()` and `toJson()["busy"]` are `true` while the request is out, `false`
  after the answer arrives (with the lease re-planned), and `false` again after a
  `stop()` during a second renewal.
* `aRenewalStaysBusyThroughTheUpnpFallback()` (`:347`) — the failure path. A renewal whose
  PCP/NAT-PMP attempt is refused hands over to UPnP; `busy` stays `true` through the
  fallback and clears only when the fallback answers. Both mappers point at sockets on
  127.0.0.1, so nothing leaves the machine (`setSearchEndpoint(loopback, ..., true)`, the
  file's existing test seam).

No sleeps, no wall-clock waits: the renewal is triggered through the timer's own signal
(the same seam `tests/src/core/AutomationModesTest.cpp:157` and
`tests/src/core/ControllerFrameNotificationTest.cpp:289` use for a timer), and the answers
are injected signals in the same thread.

| matrix row | how it is covered |
|---|---|
| normal path | `aRenewalReportsBusyUntilTheRouterAnswers()` — busy true in flight, false on the answer |
| failure path | `aRenewalStaysBusyThroughTheUpnpFallback()` — busy through the fallback, false on its failure |
| exhaustion path | the same failure path: a mapper that exhausts its retries answers `finish(false, ...)` (`src/core/PortMappingPmp.cpp:162-174`, `src/core/PortMappingUpnp.cpp:143-147`), which reaches the clearing code the two tests drive; the real retry exhaustion is already covered end-to-end by `PortMappingCodecTest::renewalKeepsLeaseRenewing()` (it calls `renew()` against a real loopback gateway, and passes with this fix) |
| reconfiguration path | `stop()` during a renewal: busy false, plan cancelled, and the pre-existing `aLateAnswerAfterStopIsIgnored()` keeps late answers ignored |
| audio-thread constraints | `PortMapping` is a control-thread object (QTimer, Qt Network, QObject signals); no process/render path reaches it, and the change is a plain `bool` write - no allocation, lock, wait, I/O or signal added |
| supported platforms | the test uses only what the file already used (`QUdpSocket`, `QTimer`, `QSignalSpy`, `QMetaObject::invokeMethod`) and sits inside the file's `ZENE_HAVE_COLLAB` guard; nothing Qt-6-only |

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-130.r1/logs`. Every
command below was run unpiped, with its stdout/stderr redirected to the named log.

### RED — the test against the unfixed code

```
cmake --build build --target PortMappingOrchestratorTest -j4 > $LOGS/build-1-red.log 2>&1          # EXIT=0
cd build/tests && ctest -R PortMappingOrchestratorTest --output-on-failure > $LOGS/test-1-red.log 2>&1   # EXIT=8
```

```
FAIL!  : PortMappingOrchestratorTest::aRenewalReportsBusyUntilTheRouterAnswers() 'mapping.busy()' returned FALSE. ()
   Loc: [../../tests/src/core/PortMappingOrchestratorTest.cpp(325)]
FAIL!  : PortMappingOrchestratorTest::aRenewalStaysBusyThroughTheUpnpFallback() 'mapping.busy()' returned FALSE. ()
   Loc: [../../tests/src/core/PortMappingOrchestratorTest.cpp(368)]
Totals: 12 passed, 2 failed, 0 skipped, 0 blacklisted, 56ms
```

### GREEN — the fix in place

```
cmake --build build --target PortMappingOrchestratorTest zene -j4 > $LOGS/build-2-green.log 2>&1    # EXIT=0
cd build/tests && ctest -R PortMappingOrchestratorTest --output-on-failure > $LOGS/test-2-green.log 2>&1   # EXIT=0
```

```
1/1 Test #719: PortMappingOrchestratorTest ......   Passed    0.24 sec
100% tests passed out of 1
```

### Step 4b — the fix reversed, then restored

```
git diff -- src/core/PortMapping.cpp > $LOGS/fix.patch && git apply -R $LOGS/fix.patch   # EXIT=0
cmake --build build --target PortMappingOrchestratorTest -j4 > $LOGS/build-4-reverse.log 2>&1      # EXIT=0
cd build/tests && ctest -R PortMappingOrchestratorTest --output-on-failure > $LOGS/test-5-reverse.log 2>&1   # EXIT=8
git apply $LOGS/fix.patch                                                              # EXIT=0
cmake --build build --target PortMappingOrchestratorTest zene -j4 > $LOGS/build-5-restored.log 2>&1   # EXIT=0
cd build/tests && ctest -R PortMappingOrchestratorTest --output-on-failure > $LOGS/test-6-restored.log 2>&1  # EXIT=0
```

The reversed build produced the same two failures (`test-5-reverse.log`: lines 325 and 368,
`12 passed, 2 failed`); `git diff --stat` after the reversal listed only the test file.
`fix.patch` is the 3-line hunk in `src/core/PortMapping.cpp` shown above.

The same pair of runs as one chain each, after the commit, in `$LOGS/red-green-chained.log`:

```
cd <worktree> && git apply -R $LOGS/fix.patch && cmake --build build --target PortMappingOrchestratorTest -j4 > $LOGS/build-7-red-chained.log 2>&1 && cd build/tests && ctest -R PortMappingOrchestratorTest --output-on-failure > $LOGS/test-7-red-chained.log 2>&1
    # RED_CHAIN_EXIT=8   (build EXIT=0, ctest EXIT=8: 0% tests passed, 1 failed)
cd <worktree> && git apply $LOGS/fix.patch && cmake --build build --target PortMappingOrchestratorTest zene -j4 > $LOGS/build-8-green-chained.log 2>&1 && cd build/tests && ctest -R PortMappingOrchestratorTest --output-on-failure > $LOGS/test-8-green-chained.log 2>&1
    # GREEN_CHAIN_EXIT=0 (test: Passed 0.11 sec, 100% tests passed out of 1)
```

`git status` is clean at the committed fix afterwards.

### The ctest family

```
cmake --build build --target CollabPolicyTest CollabTransportTest PortMappingCodecTest UpnpMapperFakeRouterTest CollabPanelTest -j4 > $LOGS/build-3-family.log 2>&1   # EXIT=0
cd build/tests && ctest -R "PortMapping|UpnpMapper|Collab" --output-on-failure > $LOGS/test-4-family.log 2>&1   # EXIT=0
```

```
1/7 Test  #716: CollabPolicyTest .................   Passed    0.12 sec
2/7 Test  #717: CollabTransportTest ..............   Passed   12.89 sec
3/7 Test  #718: PortMappingCodecTest .............   Passed    1.05 sec
4/7 Test  #719: PortMappingOrchestratorTest ......   Passed    0.11 sec
5/7 Test  #720: UpnpMapperFakeRouterTest .........   Passed    3.31 sec
6/7 Test  #721: CollabPanelTest ..................   Passed    3.41 sec
7/7 Test #1046: ControlCollab ....................   Passed    6.15 sec
100% tests passed out of 7
```

The first family run (`test-3-family.log`, EXIT=8) is not a regression: five of those
binaries had never been built in this build tree, so ctest reported `Not Run`
(`Unable to find executable: .../CollabPanelTest`). They were built (the command above)
and the rerun is the table above.

### Gates

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOGS/gate-feature-check.log 2>&1   # EXIT=0
```

```
feature-check kads-new-p17-130 (base 34b5e30a2, 2 changed files; ...)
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

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** Reverted (`git apply -R fix.patch`, build EXIT=0): ctest EXIT=8, the two new
  cases failing at `PortMappingOrchestratorTest.cpp:325` and `:368` with
  `'mapping.busy()' returned FALSE`; restored (`git apply fix.patch`, build EXIT=0): ctest
  EXIT=0, `12 passed, 0 failed` in the binary and `100% tests passed out of 1`.
* **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
  injected values it uses).** The renewal is triggered by its own timer's signal through
  `QMetaObject::invokeMethod(renew, "timeout", Qt::DirectConnection)` — a direct
  connection, so `renew()` runs before the call returns — and the mapper answers are
  injected with `emit pmp->finished(...)` / `emit upnp->finished(...)` on the same thread.
  The fake gateway and the UPnP search endpoint are bound sockets on 127.0.0.1 that never
  answer, so no assertion depends on a duration, a datagram or a retry schedule; there is
  no `QTest::qWait`, no sleep and no `QTRY_*` in either new case.
* **The fix is at the cause and complete: every caller and sibling of what you changed was
  checked and stays consistent.** `renew()` has one caller - the single-shot plan timer
  (`src/core/PortMapping.cpp:104-105`); `start()` is the other way into the same mappers
  and already raised the flag before its request (`:119`), which is why the fix copies it.
  The values that flow out were checked too: `toJson()`'s `busy` (`:214`) into
  `CollabSession::hostState()`'s `host.mapping` (`src/core/CollabSession.cpp:302`), and
  `busy()` into `mappedInviteAddress()`'s `busy` refusal
  (`src/core/CollabSession.cpp:85-88`). All three now agree that a renewal is in flight.
  The sibling test that drives `renew()` directly against a real loopback gateway
  (`PortMappingCodecTest::renewalKeepsLeaseRenewing()`) still passes, and no other test
  asserts `busy`.
* **No collateral damage: old projects and saved data still load as before, and any limit
  or check you added does not hit other callers that legitimately exceed it.** No file
  format, project file or saved data is touched - the change is one `bool` assignment in a
  runtime object, and `m_result` (the mapping's answer, including its message) is
  untouched during a renewal, so a host that is hosting keeps the same invite address.
  No limit and no check was added. The one behaviour that follows from an honest `busy`
  is the intended one, already worded by the code that reads it: a `collab.invite` with
  `scope: "public"` asked during a renewal now answers `kind: busy` ("try again in a few
  seconds, or ask for scope 'lan'") instead of an address; `scope: "auto"` and
  `scope: "lan"` are unaffected.
* **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it.** Not applicable - the verdict is FIXED, and the
  pre-fix code at `src/core/PortMapping.cpp:201-209` (no `m_busy` write) together with
  `:214` (published) and `src/core/CollabSession.cpp:85-88` (read as "a request is in
  flight") is the evidence that the defect was real on this branch.
* **Sibling commands in the command files you changed.** None: the diff touches no
  `ControlCommands*`, `ControlReversibilityTable*` or `ControlRegistry*` file, so
  `commands_snapshot.json` and the README canary are untouched. No control command was
  added (per the bug-fix rule).

## Files

* `src/core/PortMapping.cpp` — `renew()` raises `m_busy` before asking the router.
* `tests/src/core/PortMappingOrchestratorTest.cpp` — the two regressions and the file's
  coverage comment.
* `docs/qwen-fixes-2026-10/cluster-new-p17-130.md` — this report.

Both product files are already registered in `tests/fork-sources.txt`
(`src/core/PortMapping.cpp` at `:2215`, the test at `:2995`); no registration file changes.

## Other findings

* A renewal whose PCP/NAT-PMP attempt is refused starts the UPnP fallback, and if that
  also fails, `onUpnpFinished()` (`src/core/PortMapping.cpp:173-179`) replaces a
  previously working `m_result` with the failure message, so a host that was reachable can
  report "your router didn't open the port" after one failed renewal. That is existing
  behaviour, unchanged by this fix and outside this finding.
* The build tree did not have the collaboration test binaries built; the first family
  `ctest` therefore reported five tests `Not Run` (log `test-3-family.log`, EXIT=8). They
  were built and the rerun is green - noted so that log is not read as a regression.
