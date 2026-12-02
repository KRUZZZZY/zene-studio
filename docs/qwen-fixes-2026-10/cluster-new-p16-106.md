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

(see the submit_check answers appended below, if any were asked)

## Other findings

* `tools/mcp-zene-control/zene_control/commands_snapshot.json` (and `ControlCommandsLinkAudio.cpp:166`) describe
  `bind_address` as "give a LAN address to reach another machine" without saying a peer is now needed. Left alone:
  editing the description moves the ControlCommandsSnapshot canary.
* `plugins/LadspaEffect/calf/veal` showed as modified before this session; not mine, not committed.
* `pcmStreamsWhileLinkSyncIsActive` flake, see above.

Delegation: Haiku ran the RED build+test, then the GREEN/revert/re-apply build+test sequence (two starts; the first stopped at the flaky failure); I read the diffs and logs' exit codes.
