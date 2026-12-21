FIXED

# cluster new-p18-78 — link-local addresses can be treated as LAN addresses

## The defect, and why it is REAL

Pre-fix `src/core/PortMapping.cpp:44-60` (`firstLanInterfaceAddress()`) returned the first
enumerated address for which `!isPublicIPv4(ip)` held. `isPublicIPv4()`
(`src/core/PortMappingCodec.cpp`, pre-fix :347) returns false for every non-global range in
`NonGlobalIPv4Subnets`, which includes link-local 169.254.0.0/16 (`:58`), 0.0.0.0/8, loopback,
documentation, benchmarking and multicast/reserved ranges — not only RFC1918 private ranges.
So an up link-local interface enumerated before a routable one was returned immediately, and
`discoverGateway()` (`src/core/PortMapping.cpp:77-80`, non-Linux or route-discovery failure)
guessed the gateway as `169.254.x.1`; `lanAddress()` also fell back to the same address, and
that address names this host to the router in UPnP mapping. The old logic was reproduced
exactly in the RED run below: `preferredLanAddress({169.254.1.5, 192.168.1.20})` returned
`"169.254.1.5"` (test-5.log).

## The fix

New pure helpers in the codec (the file's stated contract is "Pure functions only"):

- `include/PortMappingCodec.h:116-125` — `isUsableLanIPv4()` and `preferredLanAddress()`
  declarations.
- `src/core/PortMappingCodec.cpp:70-84` — `inSubnet()` / `isPrivateLanIPv4Value()` (10/8,
  172.16/12, 192.168/16) / `isCgnatIPv4Value()` (100.64/10) on `quint32` values.
- `src/core/PortMappingCodec.cpp:376-388` — `isUsableLanIPv4()`: RFC1918, CGNAT and ordinary
  public unicast (including 192.0.0.9/.10, matching `isPublicIPv4`'s exception) are usable;
  loopback, link-local, 0.0.0.0/8, multicast/reserved and the other `NonGlobalIPv4Subnets`
  ranges, and non-IPv4 addresses, are not.
- `src/core/PortMappingCodec.cpp:390-408` — `preferredLanAddress()`: first usable RFC1918
  address in enumeration order, else first usable CGNAT, else first usable public; null when
  no candidate is usable. Route-based selection is unchanged: `lanAddress(gateway)` still
  asks the kernel via a UDP "connect" first (`src/core/PortMapping.cpp:83-96`), and on Linux
  `discoverGateway()` still reads `/proc/net/route` first (`:67-74`).
- `src/core/PortMapping.cpp:43-60` — `firstLanInterfaceAddress()` now collects the up,
  non-loopback IPv4 candidates in enumeration order and returns `preferredLanAddress()` of
  them; its two callers (`discoverGateway`, `lanAddress`) are unchanged.
- Sibling with the same `!isPublicIPv4` = "is LAN" pattern: `isLanHost()` in
  `src/core/PortMappingUpnp.cpp:53-61` now requires `isUsableLanIPv4() && !isPublicIPv4()`,
  so an SSDP answer naming a link-local/documentation/reserved host is no longer fetched as a
  router description; RFC1918 and CGNAT router hosts are still accepted, the loopback test
  seam (`allowLoopback`) is unchanged, and public router hosts were already refused. The other
  `isPublicIPv4` callers are reachability checks, not LAN choices, and are untouched:
  `src/core/CollabSession.cpp:96`, `src/core/PortMapping.cpp:185`,
  `src/core/PortMappingPmp.cpp:42`.

No command, schema, undo step, saved data or audio-thread code changed (port mapping runs on
the control thread at session start; the new helpers are three subnet comparisons and a short
loop). All five changed files were already listed in `tests/fork-sources.txt`; no new product
file, so no registration change. The logic uses only `QHostAddress::toIPv4Address()` and
integer masks — no Qt-6-only API, no platform ifdefs — so Qt 5/MSVC hosted builds are
unaffected.

## The regression test

`tests/src/core/PortMappingOrchestratorTest.cpp` (the discovery tests' file; the same tests
first landed in `PortMappingCodecTest.cpp` and were moved when the file-length gate flagged
that file at 535 code lines — gates-1.log):

- `usableLanClassification()` `:104` — every unusable range (link-local edges, 0/8, loopback,
  192.0.0.8, TEST-NETs, 192.88.99/24, benchmarking 198.18/15 edges, multicast/reserved,
  255.255.255.255) is not a usable LAN address; RFC1918 edges, CGNAT edges, public and
  192.0.0.9/.10 are; IPv6 and null are not.
- `preferredLanSkipsLinkLocal()` `:123` — link-local (and 0.0.0.0/multicast) enumerated first
  lose to a later RFC1918 address; link-local before a public address still yields the public
  one; link-local alone, non-IPv4/documentation-only, and empty candidate lists yield null
  (exhaustion: no guessed gateway is derived from an unusable address).
- `preferredLanFallbacks()` `:137` — a lone CGNAT or public address is still returned (no
  over-rejection), RFC1918 beats an earlier CGNAT/public candidate, CGNAT beats public.
- `theLanAddressIsTheOneTheKernelRoutesTowardTheGateway()` `:99` gained
  `isUsableLanIPv4(lan)` on the real enumeration path.

| path | coverage |
| --- | --- |
| normal | RFC1918 first → returned (`preferredLanFallbacks`, lone-address cases) |
| failure (the bug) | link-local first → skipped for a later routable address (`preferredLanSkipsLinkLocal:126-129`) |
| exhaustion | no usable candidate → null (`:130-132`); `discoverGateway` then reports no gateway instead of guessing `169.254.x.1` |
| reconfiguration | none: selection is a pure function of the candidate list re-enumerated on each `lanAddress()`/`discoverGateway()` call |
| audio thread | nothing added to any process/render path; helpers are integer comparisons |
| platforms | `QHostAddress` + integer masks only; builds under Qt 5/6 and MSVC |

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-78.r2/logs` (build-N / test-N
numbering as written). RED was run twice in substance: first with the test written before any
product code (compile failure, no API yet), then with the seam extracted but the old
`!isPublicIPv4` logic inside `preferredLanAddress()` (assertion failure).

```
cmake --build build --target PortMappingCodecTest -j4                    -> EXIT=2  (build-1.log; 'isUsableLanIPv4'/'preferredLanAddress' not declared)
cmake --build build --target PortMappingCodecTest PortMappingOrchestratorTest -j4 -> EXIT=0 (build-2.log; seam with old logic)
cd build/tests && ctest -R PortMappingCodecTest --output-on-failure      -> EXIT=8  (test-1.log; Actual "169.254.1.5" Expected "192.168.1.20", 21 passed 2 failed)
cmake --build build --target zene PortMappingCodecTest PortMappingOrchestratorTest -j4 -> EXIT=0 (build-3.log; fix applied)
cd build/tests && ctest -R PortMapping --output-on-failure               -> EXIT=0  (test-2.log; 2/2)
cmake --build build --target CollabPolicyTest CollabTransportTest CollabPanelTest -j4 -> EXIT=0 (build-4.log)
cd build/tests && ctest -R 'PortMapping|Collab' --output-on-failure      -> EXIT=0  (test-3.log; 6/6)
python3 .../feature_check.py <worktree>                                  -> EXIT=1  (gates-1.log; FAIL file-length NEW PortMappingCodecTest.cpp 535 -> tests moved to OrchestratorTest)
cmake --build build --target zene PortMappingCodecTest PortMappingOrchestratorTest -j4 -> EXIT=0 (build-5.log)
cd build/tests && ctest -R PortMapping --output-on-failure               -> EXIT=0  (test-4.log; 2/2)
python3 .../feature_check.py <worktree>                                  -> EXIT=0  (gates-2.log; RESULT: PASS)
git add <5 files> && git commit -m "cluster new-p18-78: ..."             -> EXIT=0  (commit-1.log; 6d3ab485f)
```

### 4b revert proof (from the committed tip)

`logs/fix.patch` carries only the behavioural hunk of `preferredLanAddress()` (back to the
pre-fix `!isPublicIPv4` logic); the declaration/implementation seam stays in both builds
because the regression test does not compile without it — reversing the whole product change
would fail the build instead of failing the test (same shape as cluster-new-p14-386 /
new-p9-220). The patch was produced by reverting that one function in the worktree and running
`git diff -R -- src/core/PortMappingCodec.cpp > logs/fix.patch` -> EXIT=0, i.e. `git apply`
applies the fix and `git apply -R` restores the pre-fix behaviour.

```
git checkout -- src/core/PortMappingCodec.cpp                            -> EXIT=0
git apply -R .../logs/fix.patch                                          -> EXIT=0  (apply-reverse-1.log)
cmake --build build --target PortMappingOrchestratorTest -j4             -> EXIT=0  (build-6.log)
cd build/tests && ctest -R '^PortMappingOrchestratorTest$' --output-on-failure -> EXIT=8 (test-5.log)
  FAIL! : PortMappingOrchestratorTest::preferredLanSkipsLinkLocal() Actual "169.254.1.5" Expected "192.168.1.20" (:126)
  FAIL! : PortMappingOrchestratorTest::preferredLanFallbacks() Actual "100.64.1.2" Expected "192.168.1.20" (:141)
  Totals: 15 passed, 2 failed, 0 skipped
git apply .../logs/fix.patch                                             -> EXIT=0  (apply-1.log; git status clean)
cmake --build build --target zene PortMappingOrchestratorTest PortMappingCodecTest -j4 -> EXIT=0 (build-7.log)
cd build/tests && ctest -R '^PortMappingOrchestratorTest$' --output-on-failure -> EXIT=0 (test-6.log)
cd build/tests && ctest -R '^PortMappingOrchestratorTest$' --output-on-failure -> EXIT=0 (test-10.log; after the base-commit experiment below)
```

### CollabTransportTest failure — pre-existing on this host, not this change

A later family run (`ctest -R 'PortMapping|Collab'`, test-7.log) failed only
`CollabTransportTest::throttledUntrackedEditIsRetried()` (`snapshotsSent` 3 != 2,
`CollabTransportTestParts2.h:294`), EXIT=8; a solo rerun also EXIT=8 (test-8.log). The same
product files checked out at the base commit `48f5457fd`, rebuilt
(`build-8.log` EXIT=0) and rerun failed identically (test-9.log EXIT=8), so it is not caused
by this change — it had also passed earlier with this change applied (test-3.log EXIT=0, 6/6),
i.e. it is load/timing-sensitive on this shared host. Product files were then restored from
HEAD (`git checkout HEAD -- <4 product files>` EXIT=0, status clean), rebuilt
(build-9.log EXIT=0) and the regression test passed (test-10.log EXIT=0).

### Gates (final state)

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> -> EXIT=0 (gates-3.log)
  PASS fork-sources | all-sources-reproduce | no-upstream-regression | check-namespace |
       no-tautology | doc-figures | complexity | file-length        RESULT: PASS
```

## Self-check

1. **The regression test FAILS without the fix and PASSES with it.** Reverted behaviour:
   `git apply -R fix.patch` EXIT=0, build EXIT=0, `ctest -R '^PortMappingOrchestratorTest$'`
   EXIT=8 with `Actual "169.254.1.5" Expected "192.168.1.20"` at
   `PortMappingOrchestratorTest.cpp:126` (test-5.log). Restored EXIT=0, EXIT=0 (test-6.log,
   test-10.log). The initial RED with the old logic inside the extracted seam saw the same
   failure (test-1.log, EXIT=8) before the test was moved to the Orchestrator file for the
   file-length gate.
2. **Deterministic, no timing.** The tests are pure functions over literal address lists: no
   sockets, no sleeps, no wall clock, no thread, and no dependence on this machine's real
   interfaces (the one real-enumeration assertion at `:99` holds for any machine's interfaces,
   including none). Candidates are injected directly into `preferredLanAddress()`, the seam
   the production enumeration feeds.
3. **Fix at the cause, callers and siblings checked.** The cause was "`!isPublicIPv4` means
   LAN" in `firstLanInterfaceAddress()`; the selection now lives in one pure function used by
   that enumeration (`src/core/PortMapping.cpp:58`), whose callers `discoverGateway()` (`:80`)
   and `lanAddress()` (`:95`) and the `CollabSession` LAN-invite path
   (`src/core/CollabSession.cpp:76`) all consume the corrected answer with no change. The
   sibling `!isPublicIPv4`-as-LAN site, UPnP's `isLanHost()`
   (`src/core/PortMappingUpnp.cpp:59`), now uses the same usable-LAN predicate while keeping
   its public-host refusal and loopback test seam. The remaining `isPublicIPv4` callers are
   internet-reachability checks (`CollabSession.cpp:96`, `PortMapping.cpp:185`,
   `PortMappingPmp.cpp:42`) and were left alone. The wider flow — guessed gateway
   `x.y.z.1` from a usable LAN address, kernel-routed address when a gateway is known — is
   unchanged.
4. **No collateral damage.** No file format, model, command or schema changed; nothing is
   saved differently. A lone CGNAT or public interface address is still returned
   (`preferredLanFallbacks`), so no legitimate caller is newly rejected — only addresses
   that could never be a routable LAN host (link-local, 0/8, multicast/reserved,
   documentation/benchmarking, loopback, non-IPv4) stop being chosen, and when only those
   exist the answer is null ("no default gateway was found", UPnP still attempted with a
   null local address, exactly the pre-existing null path at `src/core/PortMapping.cpp:133`).
5. **Realtime.** Port mapping runs at collaboration-session start on the control thread; the
   new code is in `PortMappingCodec.cpp`/`PortMapping.cpp`/`PortMappingUpnp.cpp` connection
   setup paths. No audio-thread code, allocation, lock, wait or log added.
6. **Undo and commands.** No control command added or changed; the
   ControlCommandsSnapshot canary is untouched; no undo step exists on this path.
7. **GUI.** No file under `src/gui` changed, so no screenshot/harness applies.
8. **Registration and gates.** All five changed files were already in
   `tests/fork-sources.txt` (verified before editing); no new product file.
   `feature_check.py` final run EXIT=0, RESULT: PASS (gates-3.log), including complexity
   (CCN ≤ 10 for the new functions) and file-length.
9. **Family tests.** `ctest -R PortMapping` EXIT=0 (test-4.log, test-6.log, test-10.log);
   the wider `PortMapping|Collab` family passed 6/6 with this change in test-3.log. One
   later family run failed `CollabTransportTest::throttledUntrackedEditIsRetried`, and the
   identical failure reproduced on the base commit without this change (test-9.log) — see
   Other findings.
10. **ALREADY-FIXED / FALSE-POSITIVE: not applicable** — verdict is FIXED, resting on the
    red/green runs above, not on a contract citation alone.

## Other findings (not fixed here)

- `CollabTransportTest::throttledUntrackedEditIsRetried` fails intermittently on this shared
  host (`snapshotsSent` 3 vs 2, `tests/src/core/CollabTransportTestParts2.h:294`): it failed
  twice with this fix and once with the product files at base `48f5457fd` (test-9.log), but
  passed in the earlier 6/6 family run (test-3.log). Timing/load sensitivity in a throttling
  test, unrelated to LAN address selection; reported, not touched.
- `firstLanInterfaceAddress` still cannot prefer the address on the *active route* when no
  gateway is known (Qt has no portable routing table — the pre-existing comment at
  `src/core/PortMapping.cpp:75`): a VPN/tunnel RFC1918 address enumerated before the LAN one
  can still win the guess. When a gateway is known, `lanAddress()`'s kernel probe already
  avoids this. A portable routing-table API is a design question beyond this finding.
