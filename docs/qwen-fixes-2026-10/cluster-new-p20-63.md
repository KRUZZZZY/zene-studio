FIXED

# cluster new-p20-63 — LV2 worker replies can be read before their payload is written

Round 2. Round 1 was sent back on two points — the regression did not fail when the
completeness check alone was removed, and the new header peek decoded a wrapped header with
the vendored `copy()`, which reads past the ring allocation. Both are fixed below, with the
reviewer's own experiment reproduced.

## Verdict: REAL

`Lv2Proc::run()` — the audio render path — drains the worker reply queue every period
(`src/core/lv2/Lv2Proc.cpp:409`). `respond()` queues a reply's 4-byte size header and its
payload with two separate ring-buffer writes (`src/core/lv2/Lv2Worker.cpp:163`), and the ring
buffer publishes a record that wraps the buffer end in two halves
(`ringbuffer_t::write_func` stores `w_ptr` after the first half). So `emitResponses()`
(`:274`) can see a header whose declared payload is not published yet, and a record's bytes
can straddle the buffer end.

Two independently reachable defects in that read path:

1. **Completeness.** Reading a header without checking that its payload is published hands
   `work_response()` stale bytes. Reproduced: with the completeness check removed and only a
   header published, the plug-in receives a reply that was never completed
   (`test-nogate-2.log`: `aReplyPausedAfterItsHeaderIsHeldBackUntilItIsComplete` fails with
   `uut.log.replies.empty() returned FALSE`, same for the mid-payload pause).
2. **Ring boundary.** The vendored `seq_base::copy()` sizes its first segment with
   `ringbuffer_reader_base::read_space_1()`
   (`src/3rdparty/ringbuffer/src/lib/ringbuffer.cpp:161`), which returns the whole range
   whenever `read_ptr + range` does not overflow and never clamps at the buffer end. A
   sequence that wraps is therefore read past the data it holds (and past the allocation)
   and its wrapped part is never read. Reproduced against round 1's code:
   `test-red-3.log` — `aReplyWhoseHeaderWrapsTheRingEndIsDecoded`,
   `aReplyWhosePayloadWrapsTheRingEndArrivesIntact` and
   `aRequestWhosePayloadWrapsTheRingEndReachesWorkIntact` all fail on that code
   (`Totals: 8 passed, 3 failed`).

## The fix (`src/core/lv2/Lv2Worker.cpp`, 1 product file)

1. **`copySequence()`** (anonymous namespace): copies a ring-buffer sequence following the
   wrap, using only what a sequence already exposes — `second_half_ptr()` is the start of the
   ring, `first_half_ptr()` the read position, `get_size()` the ring length — so the two runs
   are copied exactly and nothing is read past the ring. `memcpy` only; no allocation, no
   lock, no logging. It replaces every `seq.copy()` in this class.
2. **`emitResponses()`** (`:274`): peek the header with `copySequence`, consume the record
   only when `read_space() >= sizeof(size) + size`, then consume the header and copy the
   payload with `copySequence`. The loop requeries `read_space()` each iteration, so it cannot
   underflow and cannot spin. The same expression also delivers a zero-length reply as soon as
   its header is there (`read_space() >= 4 + 0`; the old `read_space > sizeof(size)` held it
   until another reply arrived).
3. **`workerFunc()`** (`:214`): the sibling request path read its header and payload with the
   same broken helper; it now uses `copySequence` too (same record layout, same wrap). The
   request/reply handshake is unchanged (the semaphore still orders a request behind its
   payload write).
4. **`respond()`** (`:174`): a reply whose payload the producer does not have
   (`size != 0 && data == nullptr`) is refused with `LV2_WORKER_ERR_UNKNOWN` instead of
   queueing a header nothing can complete; the free-space check and `NO_SPACE` are unchanged
   and the payload write is now `if(size)`.

What completeness means here is a byte count, and that is exactly enough: there is one writer
and it publishes header then payload back to back, so no other record's bytes can appear
between them and an incomplete record is always at the end of the published region. A byte
stream cannot tell an interrupted record from a short one followed by another, and nothing
here pretends otherwise — a first version of this round's suite asserted that distinction,
failed against the *correct* code, and was removed rather than turned into a requirement the
wire format cannot meet (`test-red-1.log` is that run).

Realtime: `emitResponses()` adds a `memcpy`-based two-run copy and integer comparisons and
removes callbacks in the torn case; no allocation, free, lock, wait or log. `workerFunc()` is
the worker thread. Collateral: no persistence, no command, no undo, no signature; the only
new refusal is a reply with `size > 0` and no payload, and nothing in this tree reaches
`respond()` except `staticWorkerRespond` (`:76`, `:218`, `:245`).

## The regression test (`tests/src/core/Lv2WorkerResponseTest.cpp`, 9 slots)

The interruption is injected, never raced: a `LMMS_TESTING` seam
(`include/Lv2Worker.h`, `queueResponseBytesForTesting()` /
`responseBufferSizeForTesting()`, compiled out of the shipped build, committed separately as
`6e0e083fed` so the 4b revert cannot delete it) writes raw reply bytes through the producer's
own write path and reports the ring size. The request-path slot uses a semaphore handshake to
wait for `work()`. No sleep, timer or wall-clock assertion anywhere.

| path | slot | without the fix | with the fix |
|---|---|---|---|
| failure: paused after the header | `aReplyPausedAfterItsHeaderIsHeldBackUntilItIsComplete` | FAIL (delivers a reply never completed) | PASS |
| failure: paused mid-payload | `aReplyPausedMidPayloadIsHeldBackUntilItIsComplete` | FAIL (same) | PASS |
| ring boundary: header | `aReplyWhoseHeaderWrapsTheRingEndIsDecoded` | FAIL (decodes bytes past the ring) | PASS |
| ring boundary: payload | `aReplyWhosePayloadWrapsTheRingEndArrivesIntact` | FAIL (copies past the ring) | PASS |
| ring boundary: request payload | `aRequestWhosePayloadWrapsTheRingEndReachesWorkIntact` | FAIL | PASS |
| normal | `everyCompleteReplyArrivesOnceInOrder` | PASS | PASS |
| empty reply | `anEmptyReplyIsDeliveredWithoutWaitingForAnother` | PASS (round 1: FAIL) | PASS |
| exhaustion | `aReplyThatDoesNotFitIsRefused` | PASS | PASS |
| producer guard | `aReplyWithNoPayloadIsRefusedNotQueued` | PASS | PASS |

Matrix: normal path (three replies, once each, in order, re-drain adds none), failure (two
pauses), exhaustion (`NO_SPACE` for a 64-byte and a 0-byte reply on a full ring, nothing
half-queued), ring boundary (header, payload, request payload), audio-thread constraint (the
reader is driven synchronously; the fix adds no allocation), platforms (only `std::`,
`QtTest`, `LmmsSemaphore.h`, `Lv2Worker.h`; no POSIX-only or Qt-6-only API; registered behind
`if(LMMS_HAVE_LV2)` in `tests/CMakeLists.txt`, so a build without LV2 does not build it and no
test skips).

## Commands and EXIT codes (logs in `.../runs/new-p20-63.r2/logs`)

The reviewer's experiment — completeness check alone removed from the final code:

| step | command | exit | log |
|---|---|---|---|
| edit | completeness line replaced by a comment (kept in `gate-removed.patch`) | — | `gate-removed.patch` |
| build | `cmake --build build --target Lv2WorkerResponseTest -j4` | 0 | `build-10-nogate.log` |
| test | `ctest -R Lv2WorkerResponseTest --output-on-failure --timeout 60` (from `build/tests`) | **8** | `test-nogate-2.log` |
| restore | `cp .../Lv2Worker.fixed.cpp src/core/lv2/Lv2Worker.cpp && sha256sum -c fixed.sha` | 0 | `fixed.sha` (`OK`) |

`test-nogate-2.log` (final 9-slot suite): `FAIL! aReplyPausedAfterItsHeaderIsHeldBackUntilItIsComplete`,
`FAIL! aReplyPausedMidPayloadIsHeldBackUntilItIsComplete`,
`FAIL! aReplyWhoseHeaderWrapsTheRingEndIsDecoded`; `Totals: 8 passed, 3 failed`, in 2 ms.

4b — the whole product change reverted, then restored, against the final test file:

| step | command | exit | log |
|---|---|---|---|
| fix patch | `git diff -- src/core/lv2/Lv2Worker.cpp include/Lv2Worker.h > .../fix.patch` | 0 | `fix.patch` (101 lines) |
| revert | `git apply -R .../fix.patch` | 0 | — |
| build | `cmake --build build --target zene Lv2WorkerResponseTest -j4` | 0 | `build-8-red.log` |
| test | `ctest -R Lv2WorkerResponseTest --output-on-failure --timeout 120` | **8** | `test-red-3.log` |
| re-apply | `git apply .../fix.patch` | 0 | — |
| build | `cmake --build build --target zene Lv2WorkerResponseTest -j4` | 0 | `build-9-green.log` |
| test | `ctest -R 'Lv2StateTest\|Lv2MidiHandoffTest\|WorkerAltStackTest\|Lv2WorkerResponseTest\|Lv2InstrumentKeyRegressionTest\|WorkerAltStackRegistration' --output-on-failure` | **0** | `test-green-5-family.log`, re-run on the committed code as `test-green-6-final.log` (6/6, 0) |

`test-red-3.log`: the three ring-boundary slots fail (`Totals: 8 passed, 3 failed`).
`test-green-5-family.log`: 6/6 passed. `test-green-4-slots.log` (binary run, with the fix):
`Totals: 11 passed, 0 failed`. `build-7-green.log`, `build-3-green.log`, `test-green-1.log`
are earlier green runs of the same suite.

Gates (`gates-1.log`, `EXIT=0`):

```
feature-check kads-new-p20-63 (base 8e48d6bd3, 9 changed files; ...)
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

Registration: the new test file in `tests/CMakeLists.txt`, `tests/fork-sources.txt`,
`tests/all-sources.txt`; the changed inherited files (`include/Lv2Worker.h`,
`src/core/lv2/Lv2Worker.cpp`) in `tests/upstream-modifications.txt` for the seam and the fix.
The lane build tree reconfigures through `make`'s `cmake_check_build_system` rule; a bare
`cmake -S . -B build` is refused by the guard (round 1 `configure-1.log`, exit 97).

## Self-check

1. **The regression FAILS with the product change reverted and PASSES with it.** Reverted:
   `build-8-red.log` exit 0, `ctest` **exit 8** (`test-red-3.log`, three ring-boundary slots).
   Restored: `build-9-green.log` exit 0, family **exit 0** (`test-green-5-family.log`); the committed code was rebuilt and re-run once more as `build-11-final.log` (0) and `test-green-6-final.log` (6/6, 0).
   Additionally, the reviewer's narrower experiment (completeness check alone removed) fails
   three interleaving/wrapped slots — `test-nogate-2.log`, exit 8 — so the suite now pins both
   halves of the fix independently.
2. **Deterministic.** No thread, sleep or timer in any assertion of the reply slots: the
   interruption is produced by `queueResponseBytesForTesting()` on the test thread (header
   published, payload published later), and the ring positions are computed from
   `responseBufferSizeForTesting()` (e.g. `ringSize - 2` leaves a 4-byte header split 2+2).
   The one request-path slot uses a counting-semaphore handshake with the worker thread
   (`probe.done.wait()`), not a sleep or a polling loop.
3. **Cause and siblings.** `copySequence()` is used by all three record reads in this class:
   the reply header peek, the reply payload, and the request header/payload in `workerFunc()`.
   Callers: `emitResponses()` has one (`Lv2Proc::run()`, `:409`); `respond()` has one
   (`staticWorkerRespond`, `:76`), with the inline branch unchanged. The wider types were
   checked: a consumed record is bounded by `read_space()` < ring size 32768, so `size` <
   32764 and both the scratch buffer (`m_response`, 32768) and `copySequence`'s two runs stay
   inside the ring.
4. **No collateral damage.** No save format, schema, command, undo step or signature changed;
   old projects load as before. The free-space limit and `NO_SPACE` are unchanged; the added
   refusal only rejects a reply that could never be delivered. Behaviour outside the bug is
   unchanged: the family that exercises the worker, its thread launch, state restore and the
   MIDI handoff passes 6/6.
5. **ALREADY-FIXED / FALSE-POSITIVE: not applicable** — the verdict is FIXED, and the REAL
   evidence is `Lv2Proc.cpp:409`, `Lv2Worker.cpp:163`/`:274`, `ringbuffer.cpp:161` and the RED
   runs above.

Stated, not hidden: no TSan run (local TSan does not run on this box); the interleaving is
injected through the seam rather than reproduced by two racing threads, which is the point of
the seam.

## Other findings

1. **The vendored ring-buffer copy is still wrong for wrapped sequences.** The product now
   works around `ringbuffer_reader_base::read_space_1()` (`src/3rdparty/ringbuffer/src/lib/ringbuffer.cpp:161`)
   in `Lv2Worker.cpp`; every other user of `seq_base::copy()` on a sequence that wraps
   (`RingBuffer`, `SampleFrameRingBuffer`, `RecordRingBuffer` users, ...) is unfixed. A
   narrowly scoped follow-up would clamp `read_space_1()`/`read_space_2()` at the buffer end
   in the vendored header and drop the workaround; it is not done here (vendored tree, outside
   this unit).
2. **A zero-length `schedule_work()` request is dropped.** `workerFunc()`'s
   `if (readSpace <= sizeof(size)) { continue; }` consumes the semaphore token for a request
   with `size == 0` and never reaches `work()`. Unrelated to this unit's defect; unchanged.
