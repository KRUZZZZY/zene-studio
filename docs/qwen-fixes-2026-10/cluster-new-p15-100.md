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

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-100.r1/logs/`. Every EXIT is the
last line of the named log. Builds ran with `-j4`; ctest ran from `build/tests`.

| Command | Log | EXIT |
|---|---|---|
| `cmake --build build --target ControlLinkCommandsTest -j4` (baseline, before any edit) | build-1.log | 0 |
| `ctest -R '^ControlLinkCommandsTest$' --output-on-failure` (baseline, before any edit) | test-1.log | 0 |
| `cmake --build build --target ControlLinkCommandsTest -j4` (test added, product code unchanged) | build-3.log | 0 |
| `ctest -R '^ControlLinkCommandsTest$' --output-on-failure` (RED: `'payload.size() <= PeerReceiveBytes' returned FALSE. (the announcement is 4327 bytes, ...)`) | test-3.log | 8 |
| `cmake --build build --target zene ControlLinkCommandsTest AbletonLinkInteropTest AbletonLinkSessionTest LinkPhaseLockTest -j4` (fix applied) | build-4.log | 0 |
| `ctest -R '^ControlLinkCommandsTest$' --output-on-failure` (GREEN) | test-4.log | 0 |
| `ctest -R "Link" --output-on-failure` (wider family: 5 ran and passed, 17 "Not Run" because those binaries are not built in this tree, 1 pre-existing segfault - see Other findings) | test-5.log | 8 |
| `ctest -R '^AbletonLinkSessionTest$'` with the fix REVERSED (same segfault before the fix, so it is not this change) | test-6b.log | 8 |
| `cmake --build build --target ControlLinkCommandsTest -j4` (final test, product fix in place) | build-7.log | 0 |
| `ctest -R '^ControlLinkCommandsTest$' --output-on-failure` (final test GREEN) | test-9.log | 0 |
| `git diff -- include/LinkSync.h src/core/LinkSync.cpp src/core/LinkUdpTransport.cpp > .../fix.patch` | apply-2.log | 0 (123-line patch) |
| `git apply -R .../fix.patch` | apply-2.log | 0 |
| `cmake --build build --target ControlLinkCommandsTest -j4` with the fix reversed | build-8.log | 0 |
| `ctest -R '^ControlLinkCommandsTest$' --output-on-failure` with the fix reversed (RED: `the announcement is 4331 bytes, so a peer's 2048-byte receive buffer truncates it`) | test-10.log | 8 |
| `git apply .../fix.patch` (restore) | apply-2.log | 0 |
| `cmake --build build --target zene ControlLinkCommandsTest AbletonLinkInteropTest AbletonLinkSessionTest LinkPhaseLockTest -j4` (fix restored) | build-9.log | 0 |
| `ctest -R '^ControlLinkCommandsTest$' --output-on-failure` (fix restored, GREEN) | test-11.log | 0 |
| `ctest -R "ControlLink" --output-on-failure` (family: ControlLinkCommandsTest passed; ControlLinkSync and ControlLinkInterop skipped by their own SKIP_RETURN_CODE 77 because this host delivers no multicast datagram) | test-12.log | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (first run: `FAIL file-length NEW: new file over 500 lines: tests/src/core/ControlLinkCommandsTest.cpp (511)`) | gates-1.log | 1 |
| same, after compacting the new test/helpers to 500 code lines (limit is `> 500`) | gates-2.log | 0 (`RESULT: PASS`, all 8 rows) |

The 4b pair is the proof that the test catches the bug: same binary target, same command,
`test-10.log` EXIT=8 with the product hunk reversed and `test-11.log` EXIT=0 with it restored.
`fix.patch` holds only the three product files; the test file was never part of it.

The first gate run failed on my own new test code (511 code lines against a 500-line limit).
I did not touch the gate or its baseline: I compacted the test into one slot plus three small
helpers until `bash tests/file-length-gate.sh --check` reported PASS at 500 code lines
(`gates-2.log`).

## Self-check

1. **The regression test fails without the product change and passes with it.** Reversed:
   `test-10.log` EXIT=8, `FAIL! : ... 'payload.size() <= PeerReceiveBytes' returned FALSE.
   (the announcement is 4331 bytes, ...)`. Restored: `test-11.log` EXIT=0. The same slot is the
   only failure in the pre-fix run `test-3.log` (17 passed, 1 failed, 1 skipped) and passes in
   `test-9.log`/`test-11.log`.
2. **Deterministic.** No sleeps, threads, sockets or clocks. The slot sets a fixed session
   tempo (`setSessionTempo(120.0)`), stamps the packet with a fixed send time
   (`buildPacket(1000000)` in `announcementFrom`), truncates the payload with
   `QByteArray::left(2048)` - the same cut `recv()` performs - and decodes synchronously. The
   transport is not started, so no timer or notifier can interleave.
3. **Cause and completeness.** Every path that writes the label: the public setter
   (`src/core/LinkSync.cpp:251`) and the constructor's default (`:173`) now share
   `boundedInstanceName`. The model's own producer `buildPacket` (`src/core/LinkSyncWire.cpp:160`)
   reads only `m_name`, so no other field of this instance can carry a caller-supplied string
   into the packet; the codec stays a pure projection and still round-trips a longer name that
   a hand-built `LinkPeerPacket` carries (unchanged behaviour). The receiver's limit and the
   publisher's budget are now the same constant, used by both `drain()` and `measureLoopback`
   (`src/core/LinkUdpTransport.cpp:87, 268, 332`).
4. **No collateral damage.** A name of 12 characters is carried verbatim (asserted). Nothing is
   persisted: `m_name` is not part of any project, config or undo record (no serialiser reads
   it), so saved data and old projects load exactly as before. No command was added or changed,
   no undo step moved, no audio-thread code touched. The bound is a truncation, not a refusal,
   and it has no in-tree caller that could legitimately exceed it.
5. **Not ALREADY-FIXED or FALSE-POSITIVE.** The base code is quoted above
   (`include/LinkSync.h:241` unbounded setter, 2048-byte receive buffer) and the reversed-fix run
   shows the same slot failing at 4331 bytes, so the defect exists on this branch.
6. **Registration and gates.** All four changed files were already registered in
   `tests/fork-sources.txt` (`include/LinkSync.h`, `src/core/LinkSync.cpp`,
   `src/core/LinkUdpTransport.cpp`, `tests/src/core/ControlLinkCommandsTest.cpp`), so no list
   entry was added; no new product file exists. `feature_check.py` reports `RESULT: PASS` with
   `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`,
   `no-tautology`, `doc-figures`, `complexity` and `file-length` all PASS (`gates-2.log`,
   exit 0).
7. **Realtime, undo, commands.** Nothing new on the audio thread (all of this is UI-thread code
   in `LinkSync.cpp`/`LinkUdpTransport.cpp`); no allocation, lock or log was added to any
   process path. Undo is untouched. No control command was added, so the
   `ControlCommandsSnapshot` canary is unchanged.
8. **File-length.** `tests/src/core/ControlLinkCommandsTest.cpp` is at exactly 500 code lines
   (`bash tests/file-length-gate.sh --check` prints PASS); the limit is "over 500 fails".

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
