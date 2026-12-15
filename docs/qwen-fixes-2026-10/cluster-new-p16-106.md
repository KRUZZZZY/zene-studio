FIXED

# new-p16-106: the receive path accepted audio from unconfigured sources

## Verdict: REAL (partly)

* `src/core/LinkAudioSocket.cpp:173` filters the source by IP only when `m_peerAddress != 0`. With an empty
  peer nothing is checked (`AudioStreamConfig::peerAddress` "empty = none", `include/LinkAudioStream.h:150`).
  `refusalOf` (`src/core/LinkAudioStream.cpp`) only demanded a peer for *sending*, so
  `receive=true, bind_address=0.0.0.0 (or a LAN IP), peer=""` was accepted and the socket took audio from any host.
  That is the finding's scenario and it was real.
* Not changed: the source *port*. A send-only peer binds port 0 (`LinkAudioSocket.cpp:143`), so its source port is
  an ephemeral one that no configuration can name; checking the port would drop legitimate packets.
  The `peer_port` setting is the destination port for sending, not a sender endpoint.
* Not changed: loopback bind with no peer stays "receive from any local source". It is the documented default
  setup (`AudioStreamConfig{}` binds 127.0.0.1, `receive=true`) and the existing tests (`receiver()` in `LinkAudioStreamTestSupport.h:60`) drive it from a local
  `QUdpSocket`; it is not reachable from the network.

## Fix

`src/core/LinkAudioStream.cpp`: new `receivesFromAnyoneOnTheNetwork(c)` (receive on, no peer, bind address outside
127/8); `refusalOf` now refuses it with
"receiving on X needs a peer address (an IPv4 literal): only loopback may receive from any sender".
The check is in the pure pre-validation, so a refusal stops nothing and changes nothing (same contract as the
other refusals). The config is runtime-only (not saved in projects), so no saved data is affected. Not on the audio
thread. `docs/LINK-AUDIO.md` states the rule. No control command added.

## Regression test

`LinkAudioStreamTest::receiveOnALanBindNeedsAPeer` (`tests/src/core/LinkAudioStreamTestParts1.h`, declared in
`LinkAudioStreamTest.cpp`). It is deterministic: `configure()` only, no packets, no timing. It asserts that bind
0.0.0.0 + receive + no peer is refused (message mentions "peer", stream not running, config not enabled), and that
a 127.0.0.2 bind with no peer is still accepted. It builds and runs against the branch base.
The with-peer LAN-bind case is not exercised in the test because it would open a socket on a non-loopback
interface (the test file is hermetic: loopback only).

## Commands (from the logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-106.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build (test added, no fix) | `cmake --build build --target LinkAudioStreamTest -j4 > build-1.log` | 0 |
| RED run | `cd build/tests && ctest -R LinkAudioStream --output-on-failure > test-1.log` | 8: `receiveOnALanBindNeedsAPeer` failed, "a LAN bind that receives from anyone must be refused" |
| GREEN build (fix) | `cmake --build build --target LinkAudioStreamTest -j4 > build-2.log` | 0 |
| GREEN run, first | `ctest -R LinkAudioStream ... > test-2.log` | 8: `pcmStreamsWhileLinkSyncIsActive` failed (Link multicast-interface check, `Parts1.h:520`); `receiveOnALanBindNeedsAPeer` passed |
| GREEN run, rerun | `ctest -R LinkAudioStream ... > test-2b.log` | 0 (100% passed) |
| 4b revert | `git diff -- src/core/LinkAudioStream.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b build | `cmake --build build --target LinkAudioStreamTest -j4 > build-3.log` | 0 |
| 4b run, fix reverted | `ctest -R LinkAudioStream ... > test-3.log` | 8: only `receiveOnALanBindNeedsAPeer` failed (29 passed, 1 failed) |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b build | `cmake --build build --target LinkAudioStreamTest -j4 > build-4.log` | 0 |
| 4b run, fix re-applied | `ctest -R LinkAudioStream ... > test-4.log` | 0 (100% passed) |
| Gates | `feature_check.py <worktree> > gates-1.log` | 0, all PASS |

The one GREEN failure (`pcmStreamsWhileLinkSyncIsActive`, which inspects which interfaces Link's multicast joined)
did not recur on the rerun or on the later run with the fix applied, and it passed in the RED run. I did not
find its cause; it uses a loopback receiver with no peer, which my change does not touch. Treat it as a flaky,
environment-dependent test (unverified).

## Self-check

* **Red/green.** With the product change reverted (`git apply -R fix.patch`) `ctest -R LinkAudioStream` exited 8 and
  only `receiveOnALanBindNeedsAPeer` failed (test-3.log); with it re-applied the same command exited 0 (test-4.log).
  The red build (build-1.log, build-3.log) exited 0: the test uses only `configure()`, which exists on the base.
* **Deterministic.** The test calls `configure()` and reads `report()`/`config()`: no packets, no sleeps, no
  timing, no threads of its own. A refusal opens no socket; the accepted case binds 127.0.0.2:0 (OS-picked port).
* **Complete.** Callers of the config: `ControlCommandsLinkAudio.cpp:94-110` builds the config and calls
  `configure`, which runs `refusalOf` before anything is stopped, so the command path and any other caller get the
  same refusal. The other path into the socket, `openSocket` (`LinkAudioSocket.cpp:127`), is only reached after
  `refusalOf`. A peer set, receive off, or a loopback bind is unchanged. Source port is deliberately not checked (see above).
* **No collateral.** The config is runtime-only (`AudioStreamConfig` appears in no save/load code under `src/`),
  so projects and saved data are unaffected. Existing tests that receive with no peer all bind loopback and
  pass (test-4.log, exit 0). Receive-only on a LAN bind with a peer, and send-only on any bind, still configure.
* **Verdict is FIXED**, so no code-reference artifact is needed.
* **Working tree.** `plugins/LadspaEffect/calf/veal` was already modified in the start-of-session git status
  and is not part of this fix; I did not touch it (resetting a submodule could lose someone's work), so the
  "working tree clean" check fails on it alone.

## Other findings

* `tools/mcp-zene-control/zene_control/commands_snapshot.json` (and `ControlCommandsLinkAudio.cpp:166`) describe
  `bind_address` as "give a LAN address to reach another machine" without saying a peer is now needed. Left alone:
  editing the description moves the ControlCommandsSnapshot canary.
* `plugins/LadspaEffect/calf/veal` showed as modified before this session; not mine, not committed.
* `pcmStreamsWhileLinkSyncIsActive` flake, see above.

Delegation: Haiku ran the RED build+test, then the GREEN/revert/re-apply build+test sequence (two starts; the first stopped at the flaky failure); I read the diffs and logs' exit codes.

## Round 2 (sent back: "worktree not clean: M plugins/LadspaEffect/calf/veal")

Cause: the submodule `plugins/LadspaEffect/calf/veal` had its own HEAD at `06056c33dd` while the branch records
`789d0faf9f`. Its index tree (`git write-tree`) and the tree of `789d0faf9f^{tree}` were both `2763d43e7e`, and
`git diff` inside it was empty, so no file content differed: only the HEAD pointer. I ran
`git -C plugins/LadspaEffect/calf/veal reset --soft 789d0faf9f` (EXIT=0; moves HEAD only, touches no files),
after which `git status --short` is empty. Nothing in the fix changed; product code is still commit `686dcbd511`.

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-106.r2/logs`:

| Step | Command | EXIT |
|---|---|---|
| build, fix applied | `cmake --build build --target LinkAudioStreamTest -j4 > build-1.log` | 0 |
| run, fix applied | `cd build/tests && ctest -R LinkAudioStream --output-on-failure > test-1.log` | 0 |
| revert | `git show 686dcbd511 --format= -- src/core/LinkAudioStream.cpp > fix.patch && git apply -R fix.patch` | 0 |
| build, reverted | `... > build-2.log` | 0 |
| run, reverted | `ctest -R LinkAudioStream ... > test-2.log` | 8: only `receiveOnALanBindNeedsAPeer` failed (29 passed, 1 failed) |
| re-apply | `git apply fix.patch` | 0 |
| build, re-applied | `... > build-3.log` | 0 |
| run, re-applied | `ctest -R LinkAudioStream ... > test-3.log` | 0 |
| gates | `feature_check.py <worktree> > gates-1.log` | 0, all PASS |

(The fix was already committed, so the patch for 4b was taken from the commit, not from `git diff`.
The helper issued the reverted build and test in one parallel block; the reverted run failed only the new test, so
it ran the reverted binary.) The flaky `pcmStreamsWhileLinkSyncIsActive` did not fail in round 2.
The round-1 Self-check answers above still apply.

Delegation (round 2): Haiku ran the first red/green attempt (stopped, because the patch was empty after the fix was committed) and then the revert, rebuild, test, re-apply sequence from commit `686dcbd511`; I read its diff state and exit codes against the logs. The submodule fix and the gates I did myself.

## Round 3 (sent back: a LAN receiver with peer `0.0.0.0` still accepted any source)

Cause: `LinkAudioSocket.cpp` treats `m_peerAddress == 0` as "no source filter", so the peer literal `0.0.0.0`
(which parses fine) filters nothing, exactly like an empty peer. Commit `583b8af0a7` (QA) closed it in `configure()`.
Round 3 builds on that commit and does the following, in commit `8bfa99dad5`:

1. **One shared predicate.** `receivesFromAnyHostOnTheNetwork(const AudioStreamConfig&)` (declared next to
   `AudioStreamConfig` in `include/LinkAudioStream.h`, defined in `src/core/LinkAudioStream.cpp`): receive on,
   peer empty or `0.0.0.0`, bind outside 127/8. It fails closed: an unparseable peer counts as absent and an
   unparseable bind counts as non-loopback. `refusalOf` (configure) uses it.
2. **Socket layer fails closed too.** `LinkAudioStream::openSocket` (`src/core/LinkAudioSocket.cpp:134`, helper
   `refusedAsReceiveFromAnyHost`) calls the same predicate and returns false with an error before `networkReady`
   or `bind`, so the socket cannot be opened as a receive-from-anyone LAN endpoint even if `refusalOf` is bypassed.
   (The helper keeps `openSocket` at CCN <= 10; the first draft was CCN 11 and failed the complexity gate.)
3. **Tests** (`tests/src/core/LinkAudioStreamTestParts1.h`, declared in `LinkAudioStreamTest.cpp`):
   `receiveOnALanBindNeedsAPeer` (empty peer on 0.0.0.0; peer `0.0.0.0` on 0.0.0.0; peer `0.0.0.0` on 192.168.1.20: all
   refused, nothing running), `loopbackReceiveStaysOpenWithoutAPeer` (127.0.0.2 with empty peer and with peer
   `0.0.0.0` still accepted and running), `theSocketLayerNeverOpensAReceiveFromAnyLanEndpoint` (calls `openSocket`
   through a new `LinkAudioStreamTestAccess::open` seam, which exists in the test only and calls a member that
   exists on the base: refuses empty and `0.0.0.0` peers on a 0.0.0.0 bind). No packets, sleeps or threads.
4. **Docs.** `docs/LINK-AUDIO.md` covers the unspecified peer, the re-check, and the residual risk below.

### Residual risk (explicit, accepted): the source port is not checked

With a peer named, a datagram from any source port on that IP is accepted (`LinkAudioSocket.cpp:173` compares the IP
only). A send-only peer binds port 0 (`LinkAudioSocket.cpp:143`), so its source port is ephemeral and cannot be
configured; pinning one would drop legitimate packets. Anyone who can spoof or share the peer's IP, or who is the
peer, can still inject. The protocol has no encryption or authentication (`docs/LINK-AUDIO.md`, "LAN only").
Loopback with no usable peer also still accepts any local sender: it is the default and not network-reachable.

### Commands (final HEAD `8bfa99dad5`; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-106.r3/logs`)

| Step | Command | EXIT |
|---|---|---|
| build zene (header changed) | `cmake --build build --target zene -j4 > build-1.log` | 0 |
| build test | `cmake --build build --target LinkAudioStreamTest -j4 > build-2.log` / `build-3.log` | 0 / 0 |
| run, final HEAD | `cd build/tests && ctest -R LinkAudioStream --output-on-failure > test-3.log` | 0 |
| revert product files | `git diff e7d694fc07 HEAD -- include/LinkAudioStream.h src/core/LinkAudioStream.cpp src/core/LinkAudioSocket.cpp > fix.patch && git apply -R fix.patch` | 0 |
| build, reverted | `cmake --build build --target LinkAudioStreamTest -j4 > build-4.log` | 0 (compiles: the test uses only base APIs) |
| run, reverted | `ctest -R LinkAudioStream --output-on-failure > test-4.log` | 8: `Totals: 30 passed, 2 failed`; failing: `receiveOnALanBindNeedsAPeer` (`Parts1.h:156`), `theSocketLayerNeverOpensAReceiveFromAnyLanEndpoint` (`Parts1.h:183`) |
| re-apply | `git apply fix.patch` | 0 |
| build, re-applied | `... > build-5.log` | 0 |
| run, re-applied | `ctest -R LinkAudioStream ... > test-5.log` | 0 (100% passed) |
| gates | `feature_check.py <worktree> > gates-1.log` then `gates-2.log` | 1 (complexity: `openSocket` CCN 11, fixed by the helper) then 0, all PASS |

Not run: `ControlLinkCommandsTest`/`ControlLinkInterop` (the `link.audio_*` command tests live in `LinkAudioStreamTest`,
which passed; I did not look for a second consumer of `openSocket`: it is reached only from `configure`, per the
round-1 check). No test was weakened.

### Self-check (round 3)

* **Red/green:** reverted product files: exit 8, two failing test functions named above; final HEAD: exit 0 (table).
* **Deterministic:** `configure()`/`openSocket()` refusals only; the accepted cases bind 127.0.0.2 on an OS-picked port;
  no packets, sleeps, threads or clocks.
* **Complete:** both entry points to a receive socket (`configure` -> `refusalOf`, and `openSocket`) use one
  predicate; the control commands go through `configure`. Peer empty, `0.0.0.0`, and a LAN-address bind are covered.
* **No collateral:** the config is runtime-only (not saved); loopback binds (empty peer or `0.0.0.0`) and any
  receive with a real peer, and send-only on any bind, behave as before. Nothing on the audio thread changed.
* **Other findings:** a pre-existing untracked `Testing/` directory was mentioned by the reviewer; `git status` is clean here
  (it is presumably ignored), nothing to commit. `commands_snapshot.json` still says "give a LAN address" without the
  peer requirement (left: moves the canary).

Delegation (round 3): Haiku ran the green build and test (zene and LinkAudioStreamTest), then the full revert, rebuild, test, re-apply, rebuild, test proof against `8bfa99dad5`; I read the logs' totals. The code, test design, gates and report are mine.
