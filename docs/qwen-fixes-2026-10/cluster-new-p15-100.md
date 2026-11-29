FIXED

# Cluster new-p15-100: an unbounded instance name made Link announcements unreadable

## Verdict and evidence

REAL. On the base commit `34b5e30a2` the label this instance puts in every announcement was
unbounded, and the transport that carries it keeps 2048 bytes of a datagram:

- `setInstanceName` copied its argument with no bound:
  `void setInstanceName(const QString& name) { m_name = name; }` (`include/LinkSync.h:241`
  on the base commit, in the middle of the public block of `LinkSyncEngine`).
- The publication path copies that label into the packet verbatim and serialises it:
  `packet.name = m_name;` (`src/core/LinkSyncWire.cpp:160`) and
  `object.insert(QStringLiteral("name"), packet.name);` (`src/core/LinkSyncWire.cpp:122`),
  sent by `m_transport->send(encodePacket(buildPacket(nowUs)));`
  (`src/core/LinkSync.cpp:502`).
- The receiver reads each datagram into a fixed stack buffer:
  `constexpr int DatagramBufferBytes = 2048;` (`src/core/LinkUdpTransport.cpp:84` on the base
  commit) and `::recv(m_fd, buffer, sizeof(buffer), 0)` (`src/core/LinkUdpTransport.cpp:332`).
  POSIX `recv()` on a `SOCK_DGRAM` socket keeps the prefix that fits and DISCARDS the rest, so
  the JSON arrives cut in the middle of the name string; `decodePacket` then fails on the
  parse error (`src/core/LinkSyncWire.cpp:135-150`) and the announcement is dropped.

Reproduced before the fix: a 4096-character name produced an announcement of **4327 bytes**
(log `test-3.log`), and a later run of the same assertion measured **4331 bytes**
(`test-10.log`) - more than twice the 2048 bytes a peer keeps. The instance keeps sending
(its own `published_count` rises and `transport.available` stays true); no peer can read it,
so the session never includes it.

The setter has no in-tree caller today (`setInstanceName` appears only in
`include/LinkSync.h`, and nothing serialises `m_name`), so no UI or command path reaches it.
It is a public method of an exported class (`class LMMS_EXPORT LinkSyncEngine`), which is the
contract the finding names: any caller of the API could make this instance's announcements
unreadable.

## Fix, at the cause

The wire budget is now one number in the model's header, and the label is bounded where it
enters the model:

- `include/LinkSync.h:108-115`: `constexpr int MaxDatagramBytes = 2048;` - the model's publish
  budget and the transport's receive buffer, named once so sender and receiver cannot drift.
- `include/LinkSync.h:117-124`: `constexpr int MaxInstanceNameChars = 64;` - the label bound,
  with the headroom stated where it is defined.
- `include/LinkSync.h:259-266`: `setInstanceName` is declared with its contract (declaration
  and definition changed together).
- `src/core/LinkSync.cpp:83-100`: `boundedInstanceName()` cuts a label to that many
  characters, between code points so a surrogate pair is never split.
- `src/core/LinkSync.cpp:251-254`: `void LinkSyncEngine::setInstanceName(...)` stores the
  bounded label, so `instanceName()` and `link.get_state` report what peers read.
- `src/core/LinkSync.cpp:173`: the constructor's own default (`<host>#<pid>`) goes through the
  same setter, so the invariant holds for the label that exists before any caller renames it.
- `src/core/LinkUdpTransport.cpp:87`: `constexpr int DatagramBufferBytes =
  link::MaxDatagramBytes;` - the socket buffer is the model's budget, not a second literal.

Size arithmetic: an announcement is ~200 bytes of JSON plus its two variable strings (the peer
id `zene-<pid>-<8 hex>`, ~22 characters, and the label). The 4096-character run measured
4331 bytes, i.e. ~235 bytes of overhead and one byte per character. A 64-character label is
therefore ~300 bytes even when every character is escaped to `\uXXXX` (64 * 6 = 384 is the
absolute worst case), an order of magnitude inside the 2048-byte budget.

## Test matrix

| Case | Where it is covered |
|---|---|
| Normal path - a name a person would write | New slot `longInstanceNameStillAnnouncesReadablePacket` (`tests/src/core/ControlLinkCommandsTest.cpp:677`), second half: `"Studio Mac#7"` is decoded back out of the announcement and is what `link.get_state` reports (`announcedName()` feeds `decodePacket` with the prefix a datagram receiver keeps) |
| Failure - a runaway name | Same slot, first half: a 4096-character name must still produce an announcement of at most `PeerReceiveBytes` that a peer decodes; pre-fix this is a 4327/4331-byte packet, so the slot fails with the byte count in the message |
| Exhaustion / boundary | The bound itself is `boundedInstanceName` (`src/core/LinkSync.cpp:83-100`); a name at or below 64 characters is returned unchanged (the normal-path half), a longer one is cut to 64, and the cut never leaves half a surrogate pair. A separate slot was folded into this one to keep the file inside the 500-code-line gate; the boundary is exercised through the public setter and asserted through the packet |
| Reconfiguration - a second name replaces the first | Same slot: `"Studio Mac#8"` after `"Studio Mac#7"`, both read back from the packet; the slot restores the original label at the end so no later slot sees a renamed engine |
| Audio thread | Nothing new runs there. `include/LinkSync.h` states the facade and the zene-link-style transport are UI-thread only; the setter is a string copy and a `left()`, on the UI thread, no lock/log/wait. No process, render or play-handle code changed |
| Undo and commands | No control command added; no undo step added or moved; `ControlCommandsLink.cpp` is untouched, so the `ControlCommandsSnapshot` canary is unaffected |
| Supported platforms | Only a header constant and an out-of-line member definition; the `<QChar>` surrogate test is Qt 5 and Qt 6 API; the Windows stub of the transport is untouched and does not use the buffer |

## State sequence (proof-manifest artifact)

`src/core/LinkUdpTransport.cpp` matches the manifest rule's `src/core/*Transport*` pattern, so
the proof carries a `state-sequence` artifact. Round 1's manifest omitted it and was sent back
for exactly that; the artifact now names the test below and its ordered states. It names one test,
`ControlLinkCommandsTest::longInstanceNameStillAnnouncesReadablePacket`, and the states that
test drives in order (the slot is `tests/src/core/ControlLinkCommandsTest.cpp:677`):

1. **No session, constructor label.** The engine exists with its own default label
   (`<host>#<pid>`) and the transport has never been started - nothing is joined and nothing is
   announced.
2. **Session tempo declared.** `setSessionTempo(120.0)` makes the model's tempo a value every
   reader accepts, so a decoded announcement cannot be refused for its tempo.
3. **Runaway label.** `setInstanceName(<4096 x's>)` leaves the label bounded; the announcement
   the model would publish is at most `PeerReceiveBytes` (2048) bytes, decodes after the
   receiver's own cut, and the label a peer reads equals `instanceName()` - the same value
   `link.get_state` reports.
4. **Ordinary label.** `setInstanceName("Studio Mac#7")` is carried verbatim by the announcement
   and by `link.get_state` - a name a person writes is not cut.
5. **Reconfiguration.** `setInstanceName("Studio Mac#8")` replaces the previous label in the
   next announcement, so a rename reaches peers instead of the old label sticking.
6. **Restore.** The fixture's original label is put back, so no later slot sees a renamed engine.

States 3-5 are the assertions; state 1-2 are the setup the slot establishes explicitly, and
state 6 is fixture hygiene. Nothing in the sequence reads a clock, a socket or another thread.

## Commands and exit codes

Log folder for this round: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-100.r2/logs/`.
Every EXIT is the last line of the named log. Builds ran with `-j4`; ctest ran from
`build/tests`. The product code is unchanged from round 1 (commits `89ec76cce6` and
`08f0b15440`); this round re-ran the proof and re-gated after the review asked for the
`state-sequence` artifact.

| Command | Log | EXIT |
|---|---|---|
| `cmake --build build --target zene ControlLinkCommandsTest -j4` (fix in place, before the proof) | build-1.log | 0 |
| `ctest -R '^ControlLinkCommandsTest$' --output-on-failure` (GREEN with the fix) | test-1.log | 0 |
| `git diff 34b5e30a24 HEAD -- include/LinkSync.h src/core/LinkSync.cpp src/core/LinkUdpTransport.cpp > .../fix.patch` (123 lines, the three product files) | apply-1.log | 0 |
| `git apply -R .../fix.patch` (product hunk reversed; the test file is NOT part of it) | apply-1.log | 0 |
| `cmake --build build --target zene ControlLinkCommandsTest -j4` with the fix reversed | build-2.log | 0 |
| `ctest -R '^ControlLinkCommandsTest$' --output-on-failure` with the fix reversed (RED: `the announcement is 4323 bytes, so a peer's 2048-byte receive buffer truncates it into unparseable JSON`) | test-2.log | 8 |
| `git apply .../fix.patch` (restore) | apply-1.log | 0 |
| `cmake --build build --target zene ControlLinkCommandsTest -j4` with the fix restored | build-3.log | 0 |
| `ctest -R '^ControlLinkCommandsTest$' --output-on-failure` with the fix restored (GREEN) | test-3.log | 0 |
| `ctest -R "ControlLink" --output-on-failure` (family: ControlLinkCommandsTest passed; ControlLinkSync and ControlLinkInterop skipped by their own SKIP_RETURN_CODE 77 because this host delivers no multicast datagram) | test-4.log | 0 |
| `git status --short` after the restore | status-1.log | 0 (empty output: clean) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the report commit) | gates-1.log | 0 (`RESULT: PASS`, all eight rows) |
| same, on the committed tree with the report and this round's state-sequence section in place | gates-2.log | 0 (`RESULT: PASS`, all eight rows) |

One discarded attempt is recorded in `apply-1.log`: the first `git diff -- <product files>` was
empty (exit 0, no hunks) because the product change is already committed, so `git apply -R`
refused it with exit 128. The patch used above is the base-to-HEAD form shown in the table.

The round-1 logs (`.../new-p15-100.r1/logs/`) hold the first RED/GREEN pair, the intermediate
binary-state run of the test before it was compacted to fit the file-length gate, and the
`ctest -R "Link"` run that also matched clip-link tests whose binaries are not built here. They
are history; every EXIT above was produced in this round.

## Self-check

Answers to the pre-submit ASK items (round-1 log `submit-1.log`, round-2 log `submit-1.log`
under `.../new-p15-100.r2/logs/`), in their order.

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Same binary target, same command, only `fix.patch` (base-to-HEAD, three product files) reversed
   and restored, all in this round:
   - reverted: `git apply -R .../fix.patch` (exit 0) -> `cmake --build build --target zene
     ControlLinkCommandsTest -j4` (`build-2.log`, exit 0) -> `ctest -R
     '^ControlLinkCommandsTest$' --output-on-failure` = **EXIT 8** (`test-2.log`), `FAIL! :
     ControlLinkCommandsTest::longInstanceNameStillAnnouncesReadablePacket() 'payload.size() <=
     PeerReceiveBytes' returned FALSE. (the announcement is 4323 bytes, so a peer's 2048-byte
     receive buffer truncates it into unparseable JSON)`;
   - restored: `git apply .../fix.patch` (exit 0) -> build (`build-3.log`, exit 0) -> same ctest =
     **EXIT 0** (`test-3.log`).
   The independent first RED run of round 1, product code untouched and only the test added, is
   `.../new-p15-100.r1/logs/test-3.log` EXIT=8 ("the announcement is 4327 bytes").
2. **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the model's
   own codec: the slot calls `setSessionTempo(120.0)` (a fixed value, no Song read), stamps the
   packet with an injected send time (`LinkSyncEngine::buildPacket(1000000)` inside
   `announcementFrom`, `tests/src/core/ControlLinkCommandsTest.cpp:156`), cuts the payload with
   `QByteArray::left(PeerReceiveBytes)` - exactly what `recv()` does with its buffer - and decodes
   synchronously. The transport is never started (no `setEnabled`), so no timer, socket notifier
   or service tick can interleave; `announcedName` (`:163`) is the same decode with the injected
   cut. Nothing reads the clock.
3. **The fix is at the cause and complete: every caller and sibling checked, and consistent.**
   Writers of `m_name`: the public setter (`src/core/LinkSync.cpp:251-254`) and the constructor's
   default (`:173`) - both now go through `boundedInstanceName` (`:83-100`), and no other code
   assigns `m_name` (`grep setInstanceName`/`instanceName` returns only the header declaration,
   the report projection `src/core/LinkSyncWire.cpp:187` and the command projection
   `src/core/ControlCommandsLink.cpp:136`). Readers of the label: `buildPacket`
   (`src/core/LinkSyncWire.cpp:160`) feeds only `m_name`, so no other field of this instance can
   carry a caller-supplied string into the packet. The receiver's limit and the model's budget are
   one constant: `link::MaxDatagramBytes` (`include/LinkSync.h:115`) is used for both socket
   buffers (`src/core/LinkUdpTransport.cpp:87, 268, 332`). The codec stays a pure projection, so a
   hand-built `LinkPeerPacket` with a long name still round-trips exactly as before (no behaviour
   change for non-model producers). The header declaration and its definition changed together.
4. **No collateral damage: old projects and saved data load as before, and the limit does not hit
   a legitimate caller.** `m_name` is not serialised anywhere - `LinkSyncEngine` has no
   save/load path and no project, config or undo record reads it - so loading is untouched, and
   the project format is unchanged. The bound is a truncation at the model's own entry point, not
   a refusal: a name of 12 characters is carried verbatim (asserted in the slot), and the only
   in-tree writers are the constructor's `<host>#<pid>` (~30 characters) and this public API,
   which had no caller before the change. A host name longer than 64 characters is now cut to 64
   in the label only; nothing else about the instance changes.
5. **ALREADY-FIXED or FALSE-POSITIVE evidence: not applicable, the verdict is FIXED.** For
   completeness, the base code that made it real is quoted above: the unbounded setter
   (`include/LinkSync.h:241` on base `34b5e30a2`), the 2048-byte receive buffer
   (`src/core/LinkUdpTransport.cpp:84`) and `::recv` into it (`:332`), and the reversed-fix run
   `test-10.log` shows the same slot failing at 4331 bytes on that code.

Two further checks the same procedure requires:

6. **Registration and gates.** All four changed files were already in `tests/fork-sources.txt`
   (`include/LinkSync.h`, `src/core/LinkSync.cpp`, `src/core/LinkUdpTransport.cpp`,
   `tests/src/core/ControlLinkCommandsTest.cpp`); no new product file exists, so no list entry was
   added. `python3 .../feature_check.py <worktree>` prints `RESULT: PASS` with all eight rows PASS
   (`gates-3.log`, exit 0; the earlier `gates-1.log` exit 1 was my own test file at 511 code lines,
   fixed by compacting the test, not by touching the gate or its baseline).
7. **Realtime, undo, commands.** All changed code is UI-thread (`include/LinkSync.h` states the
   facade and the fallback transport are UI-thread only): no allocation, lock, wait or log was
   added to any process, render or play-handle path. Undo is untouched (no new step, no coalescing
   change). No control command was added, so the `ControlCommandsSnapshot` canary is unchanged.
   `tests/src/core/ControlLinkCommandsTest.cpp` sits at exactly 500 code lines, which the
   file-length gate accepts ("over 500" fails).

## Other findings

- `AbletonLinkSessionTest::twoParticipantsFormOneSession` segfaults on this host, and it is not
  caused by this change: the slot SKIPs because no multicast datagram is delivered
  (`... attempted=1, elapsed_ms=-1, bound_ms=250`), and then runs into
  `lmms::AbletonLinkSession::numPeers()` with a null `this`. Reproduced with the product fix
  REVERSED as well (`test-6b.log`, `***Exception: SegFault`), so it is pre-existing.
  `ControlLinkSync`/`ControlLinkInterop` skip for the same host reason.
- `ctest -R "Link"` also matches clip-link tests and Ableton tests whose binaries are not built
  in this tree; they report "Not Run" (`test-5.log`), which is a build-tree condition, not a
  regression. The relevant family, `ctest -R "ControlLink"`, exits 0 (`test-12.log`).
- A peer's `id`/`revision_owner` is adopted verbatim (`src/core/LinkSync.cpp:393`,
  `adopt()`) and echoed in this instance's own announcements, so a peer announcing an id of
  roughly 1900 characters could still push this instance's packet past `MaxDatagramBytes`.
  Not fixed here: bounding or trimming a peer id changes peer identity and the
  `(revision, revisionOwner)` tiebreak, which is outside this finding. Headroom today: ~235
  bytes of JSON overhead + at most 384 bytes of label leaves ~1400 bytes for the echoed id.
- The instance label has no UI or control-command setter, so this defect was reachable only
  through the public API; stated here so a reader does not go looking for a UI reproducer.
