FALSE-POSITIVE

# cluster new-p10-421 — "A malformed message header can stop the receive loop"

Finding: `src/3rdparty/ableton-link/link/include/ableton/discovery/UdpMessenger.hpp:278` —
header parsing outside the error handling, `listen(tag)` only after parsing and dispatch, so a
truncated or invalid header is claimed to make `parseMessageHeader` throw and leave the
listener unarmed.

## Verdict

The claimed mechanism does not exist in the vendored Link 4.1 tree, and the claimed consequence
does not happen either. Nothing in the product was changed.

1. **`parseMessageHeader` cannot throw for a truncated or invalid header.**
   `src/3rdparty/ableton-link/link/include/ableton/discovery/v1/Messages.hpp:148-168`: the header
   is zero-initialised at `:153`; the only deserialisation is at `:164-165`, inside the guard at
   `:161-162` (`distance(bytesBegin, bytesEnd) >= 8 + sizeInByteStream(header)`, i.e. the full
   protocol header plus the full 20-byte header, *and* the 8 protocol bytes match). A datagram
   that fails either test skips the parse and returns the zeroed header with `bytesBegin`
   unchanged at `:167`.
   The only throw in the deserialiser chain is the short-range `range_error` at
   `src/3rdparty/ableton-link/link/include/ableton/discovery/NetworkByteStreamSerializable.hpp:115-117`
   (raised when `distance(begin, end) < sizeof(T)`; `deserializeContainer` at `:369-384` only
   stops on an exhausted range), and the guard above is exactly the condition that makes it
   unreachable: `sizeInByteStream(MessageHeader<NodeId>)` is 1 + 1 + 2 + 8 = 12 bytes, matching
   the 12 bytes the four `Deserialize` calls consume.
2. **The dispatch that follows cannot throw on a malformed header either.**
   `UdpMessenger.hpp:279` parses, `:283` compares the (zeroed) header against the local node id
   and group 0, `:289-303` switches on `messageType`. A malformed header carries
   `messageType == v1::kInvalid == 0`, so it takes `default:` at `:301-302` (one `info` log line)
   and reaches the unconditional `listen(tag)` at `:305`.
   The branches that do work are guarded: `receivePeerState` catches `std::runtime_error` around
   `NodeState::fromPayload` and the peer handler (`UdpMessenger.hpp:313-326`), and `sendPeerState`
   catches `UdpSendException` (`:247-259`).
3. The re-arm is real work, not a given: every `receive()` arms exactly one
   `async_receive_from` (`src/3rdparty/ableton-link/link/include/ableton/platforms/asio/Socket.hpp:58-66`),
   so the listener would indeed stop if a throw skipped `listen(tag)`. That is why the probe
   below measures it instead of assuming it.

The same shape holds in the sibling parser used by the other two receive loops
(`link/v1/Messages.hpp:115-135`, called from `PingResponder.hpp:102` and
`Measurement.hpp:144`), and in Carla's own vendored copy
(`plugins/CarlaBase/carla/source/modules/hylia/link/ableton/discovery/v1/Messages.hpp:143-164`):
all three zero the header and skip the parse when the datagram is short or the protocol magic is
wrong. There is no second site to fix.

## Probe (executable evidence)

A standalone probe compiled against the vendored headers drives both claims. It is kept as
`logs/probe-p10-421.cpp` (scratch, not a product test file) and was run from `$TMPDIR`.

- Part 1 calls `ableton::discovery::v1::parseMessageHeader<ableton::link::NodeId>` directly on
  nine malformed datagrams: empty, 1 byte, protocol header only (8), truncated (12 and 19),
  a bad protocol header (20), a full header with type 250, a full header with type 0 (kInvalid),
  and 512 bytes of `0xFF`.
- Part 2 instantiates the real `ableton::discovery::UdpMessenger` with a fake `Interface`
  (records every `receive()`), a fake `IoContext`/`Timer`, a fake `NodeState` and a peer sink,
  then feeds each malformed datagram through the handler the messenger armed and counts
  re-arms. No sockets, no threads, no clock, no sleeps.

Result: `RESULT: all invariants held (0 failing checks)`, exit 0 — part 1 reports
`no throw: type= 0 ... consumed=0` for every short/garbage datagram, and part 2 reports
`returned normally ... arms 2 -> 3` for all eight datagrams, including `kResponse` with no
payload (the `receivePeerState` catch) and `kAlive` with no payload.

## Why there is no regression test and no product change

Definition-of-done item 2 requires a test that fails without the fix. Here the described
failure cannot be produced: a test asserting "a malformed datagram leaves the listener armed"
passes on today's code (see the probe), so it would be a test that proves nothing, and a
defensive `try`/`catch` around `:279` would be unreachable code in a vendored third-party
header. Report-only closure is the honest outcome; the evidence a reviewer can re-run is the
probe whose output is in `logs/003-probe-run.log`.

## Commands run (copied from the logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-421.r1/logs`)

```sh
g++ -std=c++20 -O0 -g -pthread \
  -I<worktree>/src/3rdparty/ableton-link/link/include \
  -I<worktree>/src/3rdparty/ableton-link/asio/include \
  -DASIO_STANDALONE=1 -DASIO_NO_TYPEID=1 -DASIO_VERSION_NAMESPACE=zene_link_asio_1_38_2 \
  -DLINK_PLATFORM_UNIX=1 -DLINK_PLATFORM_LINUX=1 \
  "$TMPDIR/probe-p10-421/probe.cpp" -o "$TMPDIR/probe-p10-421/probe" > logs/002-probe-build.log 2>&1
# EXIT=0   (logs/001-probe-build.log is the first attempt, EXIT=1: my probe's peer sink was not
#           const-callable; fixed before the run, no product file involved)

"$TMPDIR/probe-p10-421/probe" > logs/003-probe-run.log 2>&1
# EXIT=0, last line: RESULT: all invariants held (0 failing checks)
```

## Gates (procedure step 5)

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/004-feature-check.log 2>&1`
— **EXIT=1**, no table: the wrapper's baseline step is refused by this lane's git shim before it
prints anything.

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12). Stage explicit paths and commit on your own branch only.
...
subprocess.CalledProcessError: Command '[... 'checkout', '-q', '--detach', '23cd3568...']' returned non-zero exit status 97.
EXIT=1
```

I did not bypass the shim and did not write into `gate-baselines/` (that would be re-anchoring a
gate). Instead I ran the eight commands `feature_check.py` runs, directly, and recorded each
exit code (`logs/005-gates-direct.log`, one log per gate):

| gate | command | exit |
| --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 |
| check-namespace | `tests/scripted/check-namespace` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 |
| complexity | `bash tests/complexity-gate.sh --check` | 2, then 0 |
| file-length | `bash tests/file-length-gate.sh --check` | 0 |

`complexity` exited 2 with `complexity-gate: lizard is not installed — run: pip install lizard`
(`logs/005-gate-complexity.log`); lizard was missing on this box, so I installed the pinned 1.25.1
into a throwaway venv under `$TMPDIR` (no system change) and re-ran it:

```sh
PATH="$TMPDIR/lizard-venv/bin:$PATH" PYTHONPATH="$TMPDIR/lizard-venv/lib/python3.14/site-packages" \
  bash tests/complexity-gate.sh --check > logs/006-complexity-gate.log 2>&1
# EXIT=0, "PASS (check mode: no regressions; baseline not written)", 0 REGRESSION lines
```

This branch changes one Markdown report and no source file, so neither ratchet can list an item
in a file it changed. The same eight commands were run again after the report was committed, with
lizard on `PATH`, and every one exited 0 (`logs/007-gates-after-commit.log`):

```
EXIT=0  fork-sources  (bash tests/fork-sources-gate.sh)
EXIT=0  all-sources-reproduce  (bash tests/all-sources-reproduce.sh)
EXIT=0  no-upstream-regression  (bash tests/no-upstream-regression-gate.sh)
EXIT=0  check-namespace  (tests/scripted/check-namespace)
EXIT=0  no-tautology  (bash tests/no-tautology-gate.sh)
EXIT=0  doc-figures  (python3 tests/doc-figures-gate.py)
EXIT=0  complexity  (bash tests/complexity-gate.sh --check)
EXIT=0  file-length  (bash tests/file-length-gate.sh --check)
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  There is no product change and no regression test: the finding's failure cannot be reproduced,
  so no test can fail on today's code (see "Why there is no regression test"). What replaces the
  red/green pair is the probe: `logs/002-probe-build.log` EXIT=0 and `logs/003-probe-run.log`
  EXIT=0, whose assertions are exactly the ones a fix would have to satisfy.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probe injects
  everything: the datagram bytes, a fake `Interface` that invokes the armed handler inline, a
  fake `Timer` whose `async_wait` never fires, and a fixed node id. No socket, thread, sleep or
  clock is used.
- **The fix is at the cause and complete: every caller and sibling checked.** Nothing was
  changed. The siblings of the claimed defect were read and agree:
  `discovery/v1/Messages.hpp:148-168` (the messenger), `link/v1/Messages.hpp:115-135` (the
  `PingResponder.hpp:102` and `Measurement.hpp:144` receive loops), and Carla's separate vendored
  copy at `plugins/CarlaBase/.../discovery/v1/Messages.hpp:143-164` — all of them treat a short
  or magic-less datagram as an absent header instead of an exception.
- **No collateral damage.** No file in `src/`, `include/` or `plugins/` was touched, so no saved
  project, session or data format changes and no limit or check was added.
- **If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.**
  `src/3rdparty/ableton-link/link/include/ableton/discovery/v1/Messages.hpp:161-167` (the guard
  and the zeroed-header return), `NetworkByteStreamSerializable.hpp:115-117` (the only throw, and
  why it is unreachable), `UdpMessenger.hpp:301-305` (the `default:` branch and the unconditional
  re-arm), and the executed probe in `logs/003-probe-run.log`.
- **Gates row.** `feature_check.py` itself exits 1 in this lane because `base_listings()` runs
  `git -C .../gate-baselines/tree checkout -q --detach <base>`, which the lane git shim refuses
  with exit 97 (`logs/004-feature-check.log`, quoted above). The same eight gates run directly
  and all pass (`logs/005-gates-direct.log`, `logs/006-complexity-gate.log`). Fixing this needs
  the shim policy or `feature_check.py`'s baseline step to change — not something a bug lane may
  do, and seeding `gate-baselines/<sha>.json` by hand would be re-anchoring a gate.
  `submit_check.py` reports exactly this as its one FAIL — `FAIL  gates (feature_check.py)`,
  `RESULT: FAIL - 1 item(s) to fix before submitting`, EXIT=1
  (`logs/008-submit-check.log`); every other row of that check is PASS.

## Other findings

- `feature_check.py` cannot run in a Bunny lane as shipped: its baseline step needs
  `git checkout --detach` inside `gate-baselines/tree`, which `bunny/shims/git` denies (exit 97).
  Every lane inherits this; the cache has no entry for commit `23cd3568d9` and none has been
  written since 2026-11-05.
- `lizard` is not installed on this machine, so `tests/complexity-gate.sh --check` exits 2 until
  it is on `PATH` (pinned 1.25.1 used here from a scratch venv).
- Remaining exception paths out of `UdpMessenger::Impl::operator()` exist but are not this
  finding and are not reachable from a malformed header: a handler that throws something other
  than `std::runtime_error` at `UdpMessenger.hpp:321`/`:334` would skip the re-arm at `:305`,
  and `sendResponse`'s `ipV6Endpoint(*mInterface, to)` at `:263` assumes the datagram's address
  family matches the interface's. Neither is exercised by the vendored `PeerGateway` handlers,
  which only update a timeout vector or call the observer.
