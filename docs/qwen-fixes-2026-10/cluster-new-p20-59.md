FIXED

# Cluster new-p20-59: a missing or mistyped packet beat is accepted as beat zero

## Verdict

FIXED. `readPacketFields` converted `beat` with `toDouble(0.0)` and then checked only that the result was finite, so an announcement with no `beat` field - or a `beat` that was a string, null or a boolean - arrived as the number 0.0 and was accepted. Such a packet was then stored and, when its revision was newer, adopted: `adopt` sets `m_anchorBeat = packet.beat + transitBeats` (`src/core/LinkSync.cpp:363`), which drags the shared timeline back to the start of the session. The field is now read by `readBeat`, which requires a JSON number before converting and then checks the value, so a packet without a usable beat is unusable rather than a packet at beat zero.

## Evidence

- **The defect.** At `HEAD:src/core/LinkSyncWire.cpp:91`, `parsed.beat = object.value(QStringLiteral("beat")).toDouble(0.0);`. `QJsonValue::toDouble(defaultValue)` returns `0.0` for a missing field and for a field of another type (Qt 6.12 docs, `qjsonvalue.html`: "Returns this value converted to a double"; the default is returned when the value is not a double). The only check on the value was `std::isfinite(parsed.beat)` at `HEAD:src/core/LinkSyncWire.cpp:103`, and `std::isfinite(0.0)` is true.
- **The contract it breaks.** The same function's own contract, `HEAD:src/core/LinkSyncWire.cpp:74-80`: "a beat that is not finite ... make[s] an announcement UNUSABLE rather than partially read: a peer that half-announces is not half in the session." A missing beat is exactly a half-announcement.
- **What adoption does with it.** `LinkSyncEngine::handleDatagram` (`src/core/LinkSync.cpp:388-397`) is the only wire path: `decodePacket` at `:391`, `observePacket` at `:395`. `observePacket` remembers the peer and calls `adopt` when the revision is newer (`src/core/LinkSync.cpp:326-343`); `adopt` assigns `m_anchorBeat = packet.beat + transitBeats` (`:363`). So a beatless packet with a newer revision and a valid tempo moves this instance's session beat to about zero.
- **Reproduced, not reasoned about:** `logs/test-1-red.log` (`EXIT=8`) and the final `logs/test-11-red-reversed-merged.log` (`EXIT=1`) show the new test failing against the unmodified codec with "an announcement with no beat was read as beat zero".

## The fix

`src/core/LinkSyncWire.cpp` (product change, 3 hunks, one function added):

- `readBeat` (`:79-88`): reads `beat` as a `QJsonValue`, refuses it when `!value.isDouble()` (`:82`), converts only then (`:86`), and returns whether the value is finite (`:87`). `QJsonValue::isDouble()` is true for every JSON number, integers included, because the parser stores numbers as doubles; it is false for a missing field, a string, null and a boolean.
- `readPacketFields` (`:108-111`): `if (!readBeat(object, &parsed.beat)) { return false; }` replaces the unconditional `toDouble(0.0)`.
- The now-redundant `&& std::isfinite(parsed.beat)` is removed from the `usable` expression at `:120-123` (the value is validated inside `readBeat`), and the function's contract comment at `:90-97` says "a beat that is missing, is not a number, or is not finite".

No header changed. Nothing on the audio thread: `decodePacket` runs on the UI thread from the transport's `QSocketNotifier` (`docs/LINK-SYNC.md` section 3.2; the call chain is `LinkSync.cpp:155` -> `handleDatagram` -> `decodePacket`). No allocation, lock, wait, log or signal was added to any render or process path, and no control command or undo step was added.

## Regression test

`tests/src/core/ControlLinkCommandsTest.cpp`, `aPacketWithoutAUsableBeatIsIgnored` (line 514), with the helper `packetWith` (line 137) that replaces or removes one field of an encoded announcement. The test takes the codec's own encoding of a valid packet (`packetFrom("peer-beatless", 9, 128.0)`: a newer revision and a valid tempo, i.e. one that WOULD be adopted) and checks four shapes: `beat` removed, `beat: null`, `beat: "7.5"`, `beat: true` - each must decode to false. The positive control in the same test re-inserts `beat: 7.5` and requires it to decode with `decoded.beat == 7.5`, so the refusal is about the value and not a codec that refuses everything.

Why it is deterministic: no sleeps, sockets, threads or wall clock. The packet is built in memory at fixed values, and only the `beat` field is altered; `decodePacket` is a pure function of the bytes. The clock enters only as the packet's own `sentUs`, which the test copies from the encoder.

## Test matrix

| Behaviour | Covered by | Result in this run |
|---|---|---|
| Normal path: a numeric beat still decodes with its value | `aPacketWithoutAUsableBeatIsIgnored` positive control | PASS with the fix (`test-10-green-merged.log`, `test-12-green-restored-merged.log`) |
| Failure: `beat` missing, null, a string, or a boolean is refused | `aPacketWithoutAUsableBeatIsIgnored` | FAIL without the fix (`test-11-red-reversed-merged.log`, `EXIT=1`); PASS with it (`test-12-green-restored-merged.log`, `EXIT=0`) |
| Adoption path: the refused packet never reaches `adopt` | `handleDatagram` returns at `LinkSync.cpp:391-394` when `decodePacket` is false; the test's packet has a newer revision, so it would have been adopted | Covered by the code path, not by a second test |
| Exhaustion / limits | Not applicable: the decoder is stateless and the peer table is fixed-size (`MaxPeers`), unchanged by this fix | - |
| Reconfiguration (disable/enable, tempo change) | Existing `reEnablingKeepsTheSharedBeat`, `adoptionPlacesTheSharedBeatPhase` | PASS (`test-13-ctest-restored.log`) |
| Audio-thread constraints | No audio-path file touched; the decoder is a UI-thread function of the transport | Verified by diff, not by a test |
| Qt 5.15 / MSVC portability | `QJsonValue::isDouble` (Qt 5.0), `std::isfinite` (`<cmath>`, already included); no POSIX or Qt-6-only API | Built here with Qt 6.12 / GCC 16 |

## Commands and exit codes

Every command below was run in this session and its exit code read from the named log. The worktree is `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-59`; `L` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-59.r1/logs`.

| Step | Command | Log | EXIT |
|---|---|---|---|
| red build (tests + no product change) | `cmake --build build --target ControlLinkCommandsTest -j4` | `build-1-red.log` | 0 |
| red run (two then-separate tests) | `cd build/tests && ctest -R '^ControlLinkCommandsTest$' --output-on-failure` | `test-1-red.log` | 8 (expected red) |
| green build | `cmake --build build --target zene ControlLinkCommandsTest -j4` | `build-2-green.log` | 0 |
| green run | `cd build/tests && ctest -R '^ControlLinkCommandsTest$' --output-on-failure` | `test-2-green.log` | 0 |
| green, named | `cd build/tests && ./ControlLinkCommandsTest aPacketWithoutABeatIsIgnored aPacketWithANonNumericBeatIsIgnored` | `test-2b-green-named.log` | 0 |
| family build (4 missing binaries) | `cmake --build build --target LinkPhaseLockTest LinkAudioStreamTest LinkAudioCodecTest AbletonLinkSessionTest -j4` | `build-3-family.log` | 0 |
| family run | `cd build/tests && ctest -R '^(ControlLinkCommandsTest\|ControlLinkSync\|ControlLinkInterop\|LinkAudioCodecTest\|LinkPhaseLockTest\|LinkAudioStreamTest\|AbletonLinkSessionTest)$' --output-on-failure` | `test-4-family.log` | 8 (only `AbletonLinkSessionTest` SEGFAULT; pre-existing, see Other findings) |
| patch written | `git diff -- src/core/LinkSyncWire.cpp > $L/fix.patch` | (recorded in `test-10-green-merged.log`) | 0 |
| patch reversed | `git apply -R $L/fix.patch` | (recorded in `test-10-green-merged.log`) | 0 |
| reversed build | `cmake --build build --target ControlLinkCommandsTest -j4` | `build-7-reversed-merged.log` | 0 |
| reversed run (final test) | `cd build/tests && ./ControlLinkCommandsTest aPacketWithoutAUsableBeatIsIgnored` | `test-11-red-reversed-merged.log` | 1 (expected red) |
| patch restored | `git apply $L/fix.patch` | shell output, `FORWARD_APPLY_EXIT=0` | 0 |
| restored build | `cmake --build build --target zene ControlLinkCommandsTest -j4` | `build-8-restored-merged.log` | 0 |
| restored run (final test) | `cd build/tests && ./ControlLinkCommandsTest aPacketWithoutAUsableBeatIsIgnored` | `test-12-green-restored-merged.log` | 0 |
| restored ctest | `cd build/tests && ctest -R '^ControlLinkCommandsTest$' --output-on-failure` | `test-13-ctest-restored.log` | 0 |
| final family | `cd build/tests && ctest -R '^(ControlLinkCommandsTest\|ControlLinkSync\|ControlLinkInterop\|LinkAudioCodecTest\|LinkPhaseLockTest\|LinkAudioStreamTest)$' --output-on-failure` | `test-14-family-final.log` | 0 (4 passed, 2 skipped - host multicast) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-2.log` | 0 (`RESULT: PASS`) |
| gates, first attempt | same command, before the test merge | `gates-1.log` | 1 (`file-length`: the test file reached 504 code lines) |

The first 4b cycle (`build-4-reversed.log` 0, `test-5-red-reversed.log` 2, `build-5-restored.log` 0, `test-7-green-restored.log` 0, `test-8-green-restored-ctest.log` 0) used the two tests before they were merged, and `test-6-ableton-reversed.log` (`EXIT=139`) is the pre-existing Ableton crash without this change. They are kept in the log folder; the proof for the test that ships is the `*-merged` cycle above.

## Self-check

Answers to the five ASK items `submit_check.py` prints for a bug fix.

1. **The regression test fails reverted and passes restored.** `test-11-red-reversed-merged.log` is `EXIT=1` with `FAIL! : ControlLinkCommandsTest::aPacketWithoutAUsableBeatIsIgnored() ... "an announcement with no beat was read as beat zero"`, produced by `git apply -R $L/fix.patch` + rebuild (`build-7-reversed-merged.log`, `EXIT=0`, which recompiled `src/core/LinkSyncWire.cpp` - the log names the object file). `test-12-green-restored-merged.log` is `EXIT=0` after `git apply $L/fix.patch` (`FORWARD_APPLY_EXIT=0`) and `build-8-restored-merged.log` (`EXIT=0`). The first red run, before the fix existed, is `test-1-red.log` (`EXIT=8`).
2. **Deterministic.** No wall-clock timing, sleeps, sockets or threads: the test encodes a packet in memory with fixed fields, applies one typed field change, and calls the pure static `LinkSyncEngine::decodePacket`. The only clock value is the packet's `sentUs`, taken from `packetFrom`, which copies the encoder's own stamp.
3. **At the cause and complete.** The cause was reading a required field through a defaulting accessor; `readBeat` (`src/core/LinkSyncWire.cpp:79-88`) checks the JSON type first and the value second, and `readPacketFields` refuses before any field is stored (`:108-111`). Callers and siblings checked: `decodePacket` has exactly one product caller, `handleDatagram` (`src/core/LinkSync.cpp:391`), reached only from the transport receiver at `:155`; `observePacket` (`:326`) takes a typed `LinkPeerPacket`, so no JSON defaulting applies on that path and its timestamp plausibility check is unchanged. In the same decoder the other fields keep their behaviour: `tempo` defaults to 0.0 and is refused by `[MinSessionTempo, MaxSessionTempo]`; `sent_us` defaults to 0 and is refused by `> 0.0`; an empty `id` is refused; `revision` 0 is legitimate; `quantum` defaults to `DefaultQuantum`, which is a valid quantum and is never adopted (the quantum is this instance's own launch preference, `src/core/LinkSync.cpp:368-369`, `docs/LINK-SYNC.md:170`). The encoder still writes `beat` unconditionally (`src/core/LinkSyncWire.cpp:145`).
4. **No collateral damage.** The change is confined to the JSON packet decoder: no save/load element, no project data, no header and no control command changed, and no new limit was added. A beatless announcement cannot come from any build of this model - `encodePacket` has written `beat` since the codec's first commit (`git show c1fb542b11:src/core/LinkSyncWire.cpp`, `object.insert("beat", packet.beat)`), and `ProtoVersion` is still 1 - so two Zene instances (including 0.3/0.4 builds) keep syncing. `zene` and `ControlLinkCommandsTest` were rebuilt and relinked; the four runnable link tests still pass (`test-14-family-final.log`, `EXIT=0`) and all gates pass (`gates-2.log`, `EXIT=0`).
5. **ALREADY-FIXED / FALSE-POSITIVE.** Not the verdict, so this item does not apply. The verdict is FIXED; the defect is evidenced at `HEAD:src/core/LinkSyncWire.cpp:91` and `:103`, and the intended contract at `:74-80`.

Note on gate hygiene: the first gate run (`gates-1.log`) failed `file-length` because the new tests pushed `tests/src/core/ControlLinkCommandsTest.cpp` to 504 code lines. The two tests were merged into one (`aPacketWithoutAUsableBeatIsIgnored`) keeping all four refusal shapes and the positive control; the final file is 498 code lines and the gate passes. No assertion was dropped or weakened.

## Other findings

- `AbletonLinkSessionTest` segfaults on this host after its multicast `QSKIP` (`tests/src/core/AbletonLinkSessionTest.cpp:124-127` continues into `m_a->numPeers()` with a null session). It segfaults with this product change reverted too (`test-6-ableton-reversed.log`, `EXIT=139`), and the same host limitation is recorded in `docs/qwen-fixes-2026-10/cluster-3213.md`. Not caused by, and not fixed in, this cluster.
- `ControlLinkSync` and `ControlLinkInterop` are SKIPPED here (this host does not deliver a multicast datagram between two sockets), so the two-instance wire proof of this fix could not run. The codec-level test is the evidence.
- `quantum` in the same decoder still defaults a missing or mistyped field to `DefaultQuantum` (`src/core/LinkSyncWire.cpp:115`). That is a valid quantum and it is reported, never adopted, so it is stated here rather than changed.
