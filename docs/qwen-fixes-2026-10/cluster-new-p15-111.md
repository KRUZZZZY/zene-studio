FALSE-POSITIVE

cluster new-p15-111: "A malformed Link datagram can escape the parser"
(`src/3rdparty/ableton-link/link/include/ableton/link/Measurement.hpp:144`).

The call is indeed outside a `try` (that part of the finding is accurate), but the function it
calls is total: it throws for no datagram the receive path can deliver. `parseMessageHeader`
parses only when the range holds the 8-byte protocol header **and** the 1-byte message type, and
the deserialiser's only throw is the length check that this guard makes unreachable. Every other
datagram yields a value-initialised `MessageHeader{0}`, which the handler already treats as
invalid and discards. The payload parse the finding points at as the model is already inside
`try`/`catch (const std::runtime_error&)`, and `std::range_error` (the payload throw) derives from
`std::runtime_error`.

The file is not fork-modified: `git hash-object` of it is `876142e330b0210b9a517f2623d87c36bef2b31d`,
the blob `src/3rdparty/ableton-link/MANIFEST.tsv:577` records for Ableton Link 4.1
`@9c9091275e70`, i.e. the code is upstream's own defensive-parser design, unchanged.

## Evidence

| Where | What it shows |
| --- | --- |
| `src/3rdparty/ableton-link/link/include/ableton/link/Measurement.hpp:144` | the call the finding names, outside `try` (as reported). |
| `.../ableton/link/v1/Messages.hpp:115-135` | `parseMessageHeader` returns a value-initialised `MessageHeader` (line 119) unless `std::distance >= minMessageSize` **and** the protocol header matches (lines 127-132); it never parses a short range. |
| `.../ableton/link/v1/Messages.hpp:42-48,57-67` | `MessageHeader` holds one field, `MessageType messageType` = `uint8_t`; `MessageHeader::fromNetworkByteStream` reads exactly that one byte. With the 8-byte protocol header, `minMessageSize` = 9. |
| `.../ableton/discovery/NetworkByteStreamSerializable.hpp:111-118` | the only throw in the primitive deserialiser (`range_error`, a `std::runtime_error`) fires when `distance(begin, end) < sizeof(T)`; for the header that is 1 byte at offset 8, which the 9-byte guard guarantees. |
| `.../ableton/link/Measurement.hpp:209-214` | the existing discard branch for anything that is not a Pong: `debug(mLog) << "Received invalid message from "` then return. |
| `.../ableton/link/Measurement.hpp:155-172` | the Pong payload parse is inside `try`; `catch (const std::runtime_error& err)` logs "Failed parsing payload, caught exception" and returns. |
| `.../ableton/platforms/asio/Socket.hpp:86-92` | the async receive handler only invokes the message handler for `!error && numBytes > 0 && numBytes <= MaxPacketSize`, so the range is always 1..512 bytes of the receive buffer - never empty, short or reversed. |
| `.../ableton/discovery/v1/Messages.hpp:148-170` | the discovery sibling has the same guarded parser (no-throw for short input). |
| `.../ableton/link/PingResponder.hpp:104-124` | the other Pong handler consumes the same parser; unchanged by the fork. |

## Reproduction (run this session)

The driver `measurement-parse-driver.cpp` (in the log folder) includes the vendored
`ableton/link/Measurement.hpp` and drives the real `Measurement<Clock, IoContext>::Impl::operator()`
with twelve datagrams through an injected I/O context: no sockets, no threads, a fixed clock
(`micros()` = 1 000 000), a timer whose `async_wait` never fires, and an `async()` that runs posted
handlers inline - so an exception escaping the handler comes straight back to `main()` and is
printed as `ESCAPED`. It also records the handler's own log lines, so the branch taken is visible.

Build (toolchain flags copied from `src/3rdparty/ableton-link/CMakeLists.txt:25-52`):

```
g++ -std=c++20 -O0 -g -pthread -w -DASIO_STANDALONE=1 -DASIO_NO_TYPEID=1 \
  -DASIO_VERSION_NAMESPACE=zene_link_asio_1_38_2 -DLINK_PLATFORM_UNIX=1 -DLINK_PLATFORM_LINUX=1 \
  -I /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-111/src/3rdparty/ableton-link/link/include \
  -I /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-111/src/3rdparty/ableton-link/asio/include \
  /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-111.r1/logs/measurement-parse-driver.cpp -o /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-111.r1/logs/measurement-parse-driver > /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-111.r1/logs/build-driver-5.log 2>&1
EXIT=0
```

Run:

```
/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-111.r1/logs/measurement-parse-driver > /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-111.r1/logs/test-driver-3.log 2>&1
EXIT=0
```

```
constructor sends: 1 (the initial ping), callbacks: 0
ok   empty datagram                                       bytes=0   sends=0 callbacks=0 discard=yes payload-error=no
ok   one byte                                             bytes=1   sends=0 callbacks=0 discard=yes payload-error=no
ok   seven bytes of the protocol header                   bytes=7   sends=0 callbacks=0 discard=yes payload-error=no
ok   exactly the protocol header, no message-type byte    bytes=8   sends=0 callbacks=0 discard=yes payload-error=no
ok   eight bytes of garbage                               bytes=8   sends=0 callbacks=0 discard=yes payload-error=no
ok   protocol header and a Ping (30 bytes short of a Pong) bytes=9   sends=0 callbacks=0 discard=yes payload-error=no
ok   protocol header and an unknown message type          bytes=9   sends=0 callbacks=0 discard=yes payload-error=no
ok   a Pong with no payload at all                        bytes=9   sends=0 callbacks=1 discard=no payload-error=no
ok   a Pong whose payload is three bytes                  bytes=12  sends=0 callbacks=0 discard=no payload-error=caught
ok   a Pong with a payload entry claiming 4 GiB           bytes=17  sends=0 callbacks=0 discard=no payload-error=caught
ok   a Pong for another session                           bytes=73  sends=0 callbacks=1 discard=no payload-error=no
ok   a well-formed Pong for this session                  bytes=73  sends=1 callbacks=0 discard=no payload-error=no
PASS: 0 failing case(s); no exception escaped the measurement handler
```

Reading of the result: the eleven malformed shapes never throw; the seven short/garbage ones take
the "Received invalid message" discard branch, the two truncated-payload ones are caught by the
existing `catch` ("Failed parsing payload, caught exception: ..."), and the positive control (a
well-formed Pong for this session) sends exactly one reply ping, which proves the driver reaches
the real handler body.

Test matrix walked: normal path = well-formed Pong (reply sent); failure = truncated/garbage/wrong
protocol/unknown type (discarded, no throw); limit/exhaustion = a payload entry claiming 4 GiB
(`range_error` caught) plus the 512-byte `kMaxMessageSize` bound enforced at
`platforms/asio/Socket.hpp:88`; session reconfiguration = a Pong for another session (fail() path,
one callback, no reply); audio thread = not on the audio path (Link's I/O worker), no product code
changed; platforms = header-only, no platform-specific API, flags as the vendored CMake target sets
them (`LINK_PLATFORM_LINUX` on Linux, `LINK_PLATFORM_WINDOWS`/MSVC elsewhere).

## Why there is no regression test

A regression test for this finding would have to fail on the unmodified code, and nothing can make
it fail: the pre-fix handler cannot throw for any datagram the socket delivers, which is what the
run above shows (`EXIT=0` with the product files exactly as committed). Adding a defensive
`try`/`catch` around `parseMessageHeader` would be unreachable code - it could not be covered by
any test - and it would modify a vendored upstream file that is byte-identical to Ableton Link 4.1
for a defect that does not exist. So no product change was made, and the executable evidence for
the verdict is the driver run recorded above.

Existing coverage of the vendored tree (no product change, so nothing had to be rebuilt):
the `AbletonLink` ctest family was not built in this tree (`ctest -R AbletonLink` first reported
"Not Run" for all six, `EXIT=8`), so I built the one target that includes the vendored headers and
ran it:

```
cmake --build . --target AbletonLinkContextStopTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-111.r1/logs/build-1.log 2>&1   EXIT=0
cd build/tests && ctest -R '^AbletonLinkContextStopTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-111.r1/logs/test-2.log 2>&1   EXIT=0   (1/1 passed)
```

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-111 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-111.r1/logs/gates-1.log 2>&1
EXIT=0
```

```
feature-check kads-new-p15-111 (base 34b5e30a2, 0 changed files; logs in .../build/feature-check)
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

## Completion check

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-111 new-p15-111 \
  > /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-111.r1/logs/submit-check-1.log 2>&1
EXIT=0
```

```
PRE-SUBMIT CHECK for new-p15-111
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p15-111.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

## Self-check

- **Regression test fails reverted, passes restored.** Not applicable: the verdict is
  FALSE-POSITIVE and no product file changed, so there is nothing to revert. The executable check
  I ran passes on the unmodified code (`measurement-parse-driver`, `EXIT=0`, twelve datagrams,
  zero escapes) - that identity of result with and without a "fix" is exactly why the finding is
  not real. A test that asserts the handler throws would be the only RED test here, and it cannot
  be written against this code (evidence above).
- **Deterministic.** Yes: the driver injects the clock (`micros()` returns 1 000 000), the
  `IoContext` (`async` runs posted handlers inline), the timer (`async_wait` never fires), and the
  socket (sends are recorded, never performed). No sleeps, no threads, no wall-clock reads, no
  network. The `Measurement` timestamp is the injected constant.
- **Cause and completeness.** `Measurement.hpp:144` is the only `parseMessageHeader` call in that
  file; the same parser is used by `link/PingResponder.hpp:121` and
  `discovery/UdpMessenger.hpp:279`, and the discovery variant at `discovery/v1/Messages.hpp:148`
  carries the same guard. All four rely on the same no-throw contract, verified in one place
  (`link/v1/Messages.hpp:115-135`). No caller is inconsistent, so there is nothing to change.
- **No collateral damage.** No product, format, limit or realtime code changed; old projects and
  saved data are untouched, and `AbletonLinkContextStopTest` (the test that compiles the vendored
  Link headers) builds and passes in this tree (`EXIT=0`).
- **FALSE-POSITIVE evidence.** `src/3rdparty/ableton-link/link/include/ableton/link/v1/Messages.hpp:119`
  and `:127-132` (value-initialised header; the 9-byte guard), `.../ableton/discovery/NetworkByteStreamSerializable.hpp:117`
  (the only throw, unreachable past that guard), `.../ableton/link/Measurement.hpp:209-214`
  (discard branch) and `:155-172` (payload parse already inside `try`/`catch`).
- **Command files / sibling commands.** None changed; `ControlCommandsSnapshot` is untouched.

## Other findings

- `ctest -R AbletonLink` reports "Not Run" for the five other link test binaries in this build
  tree (`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-111.r1/logs/test-1.log`, `EXIT=8`): they are registered but were not built here. Build state,
  not a defect; I built and ran the one that includes the vendored headers.
- `parseMessageHeader` being no-throw is an unstated contract shared by four handlers
  (`Measurement`, `PingResponder`, `discovery::UdpMessenger`, and the discovery parser). If a
  future change ever makes it throw, all four would need a guard; today none does.
