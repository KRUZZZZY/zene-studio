FIXED

## Finding and evidence

Bug: IPv6 invites discarded the address scope. A link-local invite such as
`fe80::1%eth0` decoded to `fe80::1`; Qt states a scope ID must be specified to
connect to a link-local address (QHostAddress::scopeId documentation, read
this session via the Qt docs tool).

Pre-fix state verified in this session:

- `src/core/CollabInvite.cpp:74` (pre-fix) took only the 16 address bytes via
  `address.toIPv6Address()`; `address.scopeId()` was never read.
- `src/core/CollabInvite.cpp:85` (pre-fix) constructed the decoded address
  without a scope; `setScopeId()` was never called.
- RED run below proves it: decoded `back.address.scopeId()` was `""` where
  `"eth0"` was expected.

Decision: carry the scope in the invite format (the finding's first offered
fix), not refuse it in `CollabSession`. The codec is the cause and is a
public type (`include/CollabInvite.h:50`, `LMMS_EXPORT Invite`); silently
dropping part of the address there would remain a bug for any direct caller
even if the one production offer path refused scoped addresses. Refusal
would also stay dead code today, because LAN discovery is IPv4-only
(`src/core/PortMapping.cpp:54`).

## Fix

- `src/core/CollabInvite.cpp:41`: new `ScopeFlag = 0x04` (flags bit 2, previously unused).
- `src/core/CollabInvite.cpp:180-191` (`Invite::encode`): for an IPv6 address,
  `address.scopeId()` is captured as UTF-8, bit 2 is set, and the scope bytes
  trail the key. Trailing placement needs no length byte, so no scope-length
  cap is introduced.
- `src/core/CollabInvite.cpp:94-99,118,120` (`readBody`): the length check is
  flag-aware. Unscoped bodies must be exactly the original v1 length;
  scoped bodies must be IPv6 and longer than the fixed part (non-empty
  scope). The scope is restored with `setScopeId(QString::fromUtf8(...))`
  and the key is read at its fixed offset instead of from the end.
- `include/CollabInvite.h:44-50`: wire-form contract updated to document
  bit 2 and the trailing scope field.

Compatibility: an unscoped invite encodes byte-for-byte as the original v1
form (the pre-existing `inviteRoundTrip` cases `203.0.113.7` and
`2001:db8::42` still pass), and invites shared before this change decode
unchanged. A pre-change decoder rejects a scoped invite on its exact-length
check before any connection is tried.

Siblings checked, intentionally unchanged:

- Offer path: `src/core/CollabSession.cpp:45-57` returns `lan.toString()` and
  `src/core/CollabSession.cpp:233` rebuilds `QHostAddress(address)`; both
  already preserve `%eth0` in the string, so a scoped LAN address would now
  flow into `Invite::encode()` and be carried. LAN discovery is IPv4-only
  today (`src/core/PortMapping.cpp:54`), so no production offer changes.
- Join path: `src/core/CollabClient.cpp:139` connects with
  `invite.address.toString()` and `:120` formats the label the same way. The
  regression test asserts the decoded `toString()` contains `%eth0`, which
  passed, so the string the client connects to carries the scope. Per Qt
  docs, `setScopeId` names are resolved on the connecting side via
  `QNetworkInterface::interfaceIndexFromName()`.

Known limitation, stated plainly: an interface name or index is local to
the host. Carrying the scope verbatim is necessary for the join to reach a
link-local host, but a peer whose interface has a different name/index may
still fail to resolve it. That is inherent to sharing a link-local address
between machines and is not made worse than the pre-fix behaviour, where
the scope was always lost.

## Regression test

`tests/src/core/CollabPolicyTest.cpp:271-289`
(`inviteRoundTripPreservesIPv6Scope`): builds an `Invite` with
`QHostAddress(QStringLiteral("fe80::1%eth0"))`, fixed port 41740 and a fixed
16-byte key, encodes, decodes, and asserts the scope ID, the whole address,
the `%eth0` string form, port, role and key. No sockets, interfaces, timers
or wall-clock timing are involved; the address parsing is pure.

## Commands and EXIT codes (all output in the run log folder)

RED (test written before the fix):

- `cmake --build build --target CollabPolicyTest -j4 > .../logs/build-red-1.log 2>&1` — EXIT=0
- `ctest -R '^CollabPolicyTest$' --output-on-failure > .../logs/test-red-1.log 2>&1` (from `build/tests`) — EXIT=8
  `FAIL! CollabPolicyTest::inviteRoundTripPreservesIPv6Scope() Actual (back.address.scopeId()): "" Expected: "eth0"`, 15 passed / 1 failed.

GREEN:

- `cmake --build build --target zene CollabPolicyTest -j4 > .../logs/build-green-1.log 2>&1` — EXIT=0 (header changed, so `zene` was rebuilt too)
- `ctest -R '^CollabPolicyTest$' --output-on-failure > .../logs/test-green-1.log 2>&1` — EXIT=0
- `cmake --build build --target CollabTransportTest -j4 > .../logs/build-collabtransport.log 2>&1` — EXIT=0
- `ctest -R '^(CollabPolicyTest|CollabTransportTest)$' --output-on-failure > .../logs/test-collab-family-1.log 2>&1` — EXIT=0 (2/2 passed)

Procedure 4b (reversal proof):

- `git diff -- src/core/CollabInvite.cpp include/CollabInvite.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` — EXIT=0
- `cmake --build build --target CollabPolicyTest -j4 > .../logs/build-4b-red.log 2>&1` — EXIT=0
- `ctest -R '^CollabPolicyTest$' --output-on-failure > .../logs/test-4b-red.log 2>&1` — EXIT=8 (same `scopeId "" != "eth0"` failure)
- `git apply .../logs/fix.patch` — EXIT=0
- `cmake --build build --target zene CollabPolicyTest -j4 > .../logs/build-4b-green.log 2>&1` — EXIT=0
- `ctest -R '^CollabPolicyTest$' --output-on-failure > .../logs/test-4b-green.log 2>&1` — EXIT=0

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p11-10 > .../logs/feature-check-1.log 2>&1` — EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS)

Completion check:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p11-10 new-p11-10` — EXIT=0 (see Self-check below)

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Yes, proven twice. First RED/GREEN cycle: `test-red-1.log` EXIT=8
(`scopeId "" != "eth0"`), `test-green-1.log` EXIT=0. Procedure 4b reversal:
with `git apply -R logs/fix.patch`, `test-4b-red.log` EXIT=8 with the same
failure; after `git apply logs/fix.patch`, `test-4b-green.log` EXIT=0.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
Fix is in the codec that dropped the scope (`CollabInvite.cpp` encode at
:180-191, decode at :94-99/:118), with the wire contract updated
(`CollabInvite.h:44-50`). Callers/siblings checked: the only production
`encode()` caller `CollabSession::invite` (`CollabSession.cpp:238`), the
`decode()` caller `CollabSession::join` (`CollabSession.cpp:248`), the join
socket (`CollabClient.cpp:139`, scope asserted in the test's `toString`
check), and the lane's IPv4-only discovery (`PortMapping.cpp:54`). Details
under "Siblings checked" above.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
No project/saved format is touched. Unscoped invites are byte-identical to
the original v1 form and still decode (existing `inviteRoundTrip` passes in
every run above). The only new check is the flag-aware length rule in
`readBody`: scoped requires IPv6 + non-empty trailing scope, unscoped
requires the exact original length. No length cap was added on the scope
(trailing field, no length byte), so no legitimate caller can exceed a new
limit; pre-change decoders reject scoped invites on length before
connecting, which is a refusal, not silent damage.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
Not applicable: the verdict is FIXED, proven by the RED failure above.

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
Deterministic. `inviteRoundTripPreservesIPv6Scope` injects a literal address
(`fe80::1%eth0`), a fixed port (41740) and a fixed key (`QByteArray(16, 'k')`),
then does a pure encode/decode round-trip. No sockets, network interfaces,
timers, threads or sleeps. It failed before the fix and passes after it
(procedure 4b, EXIT=8 then EXIT=0, both recorded above).

**? Realtime / undo / command impact.**
None. The change is in the invite string codec (`CollabInvite.cpp`), which
runs when a host creates a copyable invite and when a peer pastes one.
Nothing on the audio thread allocates, locks, waits or logs; no undo state
and no control commands are touched, so `ControlCommandsSnapshot` is
unaffected (feature_check `doc-figures`/all gates PASS, EXIT=0 above).

**? Old projects and saved data load exactly as before.**
The only persisted form touched is the invite string itself. An unscoped
invite is byte-identical to the original v1 form (bit 2 clear, no trailing
bytes), so every invite shared before this change decodes exactly as
before; the pre-existing `inviteRoundTrip` cases pass unchanged. No project
file format is involved.

**? Header change rebuilt everywhere it is included.**
`include/CollabInvite.h` changed (wire-form comment only; no declaration
changed). `zene` and `CollabPolicyTest` were rebuilt (`build-green-1.log`,
`build-4b-green.log`, both EXIT=0), and `CollabTransportTest`, which
includes the invite types, was rebuilt and run (EXIT=0).

**? Complexity / file length of new code.**
feature_check reports `complexity PASS no new item in your files` and
`file-length PASS no new item in your files` (EXIT=0). The new test slot has
no branches beyond the assertions; `readBody` gained one ternary length
expression.

**? Registration (fork-sources / upstream-modifications).**
No new product files were added and no registration list needed changing:
feature_check `fork-sources PASS` and `all-sources-reproduce PASS` on the
three changed files (EXIT=0). `CollabInvite.*` are already registered fork
sources.

**? Does the fix cover every caller/sibling of the changed code?**
`Invite::encode` has one production caller, `CollabSession::invite`
(`src/core/CollabSession.cpp:238`), checked above; `Invite::decode` is
called from `CollabSession::join` (`src/core/CollabSession.cpp:248`) and
restores the scope into the same `Invite.address` the client connects to
(`src/core/CollabClient.cpp:139`). Tests constructing invites directly
(`CollabTransportTest`, `CollabPanelTest` sources) use unscoped addresses,
whose encoding is unchanged.

## Other findings

- LAN discovery remains IPv4-only (`src/core/PortMapping.cpp:54`), so
  scoped IPv6 invites cannot be offered by the product today; the bug was
  latent in the public codec. Offering IPv6 LAN addresses is a feature,
  not part of this fix.
- Cross-machine scope resolution: a scope name from the host may not exist
  on the peer (Qt resolves it there via `interfaceIndexFromName`). A
  scoped link-local invite can therefore still fail to connect on a peer
  with different interface naming; before this fix it failed everywhere.
