FIXED

# cluster new-p20-63 — LV2 worker replies can be read before their payload is written

## Verdict: REAL, fixed at both ends of the record

A worker reply is one record: a 4-byte size header followed by exactly that many payload
bytes. `Lv2Proc::run()` — the audio render path — drains that record queue every period:

- `src/core/lv2/Lv2Proc.cpp:409` — `m_worker->emitResponses();` inside `Lv2Proc::run()`, i.e.
  on the audio thread, once per render period.
- `src/core/lv2/Lv2Worker.cpp:163` — `respond()` (the `LV2_Worker_Respond_Function` the worker
  thread calls) queued the header with one `m_responses.write()` and the payload with a second
  one. Before this change the two writes were lines 174 and 175 of this file (`fix.patch` holds
  the exact pre-change text).
- `src/core/lv2/Lv2Worker.cpp:270` — `emitResponses()` read the header, then read the declared
  number of payload bytes, and called `work_response()` with whatever it got, without checking
  that many bytes were published yet.
- `src/3rdparty/ringbuffer/include/ringbuffer/ringbuffer.h` (`ringbuffer_t::write_func`) stores
  `w_ptr` after the first half of a record that wraps the buffer end, before the second half is
  copied — so even a single ring-buffer `write()` publishes a wrapping record in two visible
  steps. This is why the consumer, not the producer alone, is the place the completeness check
  has to live.

The failure is not theoretical, and it does not stop at stale bytes:

- `ringbuffer_reader_t::read(range)` returns a **zero-length** sequence when
  `read_space() < range`, and `seq_base::copy()` copies nothing and returns false —
  `emitResponses()` ignored that return value, so `work_response()` was handed
  `m_response.data()` still holding the **previous** reply's bytes (or zeros).
- The old loop then did `read_space -= sizeof(size) + size` on a `std::size_t` that was now
  smaller than the subtrahend: the counter wraps, the loop condition stays true while the ring
  buffer is empty, and the audio thread spins forever calling `work_response()` with a stale
  size and a stale buffer. That is an unbounded loop on the render path.

Reproduced deterministically (see RED below): a bare header for 8 bytes followed by a complete
4-byte reply arrives at the plug-in as **one 8-byte reply** whose payload is the next record's
header plus its payload — `Actual (uut.log.replies[0].size): 8, Expected: 4`.

## The fix

`src/core/lv2/Lv2Worker.cpp` (two hunks, 32 lines changed, no header change):

1. `emitResponses()` (`:270-300`) now peeks the size header without consuming it and consumes
   the record only when `read_space() >= sizeof(size) + size`, i.e. only when the whole declared
   payload is published. An incomplete record is left in the ring buffer for the next period;
   nothing is delivered and no read pointer is advanced. The loop is bounded by the buffer
   (`read_space() < ring size`, so `size < 32764 < m_response.size() = 32768`: the copy cannot
   overrun the scratch buffer), and the manual `read_space -= ...` bookkeeping that could
   underflow is gone — each iteration requeries `read_space()`.
   The same expression now also delivers a **zero-length** reply as soon as its header is
   there (`read_space() >= 4 + 0`), where the old `read_space > sizeof(size)` held it until
   another reply arrived.
2. `respond()` (`:174`) refuses a reply whose payload it does not have
   (`size != 0 && data == nullptr` → `LV2_WORKER_ERR_UNKNOWN`) instead of queueing a header
   nothing will ever complete. Without this, the completeness check in (1) would leave that
   header at the head of the queue for ever and every later reply would be blocked behind it.
   The free-space check and its `LV2_WORKER_ERR_NO_SPACE` are unchanged, and the payload write
   is now `if(size)` (the `size && data` conjunction cannot be reached with `size > 0` any more).

Sibling check (the request path, `scheduleWork()` → `workerFunc()`): it uses the same two-write
shape but is **not** affected — the producer posts `m_sem` only after the payload write and the
worker thread reads only after `m_sem.wait()`, so a request is never observed half-published.
Its `readSpace <= sizeof(size) { continue; }` guard has a separate, unrelated consequence for
zero-length requests (see Other findings), which this unit does not change.

Realtime: the change adds one 4-byte `peak()` and two integer comparisons per record and removes
`work_response()` calls; no allocation, free, lock, wait or log enters `emitResponses()`.

Collateral: no persistence, no command, no undo, no signature. The only new refusal is a reply
with `size > 0` and no payload; nothing in this tree reaches `respond()` except the
`staticWorkerRespond` function pointer given to a plug-in's `work()`
(`src/core/lv2/Lv2Worker.cpp:76`, `:218`, `:245`), and no in-tree plug-in fixture calls it with
a null payload. Old projects are untouched — nothing here is saved.

## The regression test

`tests/src/core/Lv2WorkerResponseTest.cpp` (new, 235 lines, registered in `tests/CMakeLists.txt`
behind `if(LMMS_HAVE_LV2)`, `tests/fork-sources.txt` and `tests/all-sources.txt`; no skip
anywhere — the target simply is not built by a build without LV2, mirroring the header itself).
Replies are queued with the same `respond()` call the worker thread makes and drained with
`emitResponses()`, both on the test thread: no thread, sleep or timing takes part in any
assertion.

Test matrix:

| path | slot | without the fix | with the fix |
|---|---|---|---|
| failure (the finding's record) | `aReplyWithoutItsPayloadIsNeverQueued` | FAIL: the next reply arrives as an 8-byte reply | PASS: refused (`ERR_UNKNOWN`), next reply arrives alone and intact |
| failure (empty payload) | `anEmptyReplyIsDeliveredWithoutWaitingForAnother` | FAIL: 0 replies delivered | PASS: one 0-byte reply |
| normal | `everyCompleteReplyArrivesOnceInOrder` | PASS | PASS: three replies, once each, in order, re-drain adds none |
| exhaustion | `aReplyThatDoesNotFitIsRefused` | PASS | PASS: `NO_SPACE` for a 64-byte and a 0-byte reply on a full ring, nothing half-queued, both queued replies intact |

Audio-thread constraint: the test drives the reader synchronously; the fix adds no allocation or
lock to `emitResponses()`. Supported platforms: only `std::`, `QtTest`, `LmmsSemaphore.h` and
`Lv2Worker.h`; no POSIX-only API, no Qt-6-only API.

Not covered by the test, stated rather than hidden: the *transient* torn state (a real worker
thread paused between the two writes, or a record split at the ring-buffer wrap) cannot be
injected from a test without a product test seam, and a seam added by this patch would be deleted
by the 4b revert, so the test would stop compiling instead of failing. What the test pins is the
contract the seam would have exercised: no incomplete record is ever left in the queue by the
producer, and a record is delivered only when its declared length is complete. The reader-side
gate itself is reasoned, not executed, by this test.

## Commands and EXIT codes (all logs in the run's logs folder)

Reproduce RED on the unfixed product, then GREEN with it — 4b, run against the final test file:

| step | command | exit | log |
|---|---|---|---|
| fix patch | `git diff HEAD -- src/core/lv2/Lv2Worker.cpp include/Lv2Worker.h > .../fix.patch` | 0 | `fix.patch` (63 lines) |
| revert | `git apply -R .../fix.patch` | 0 | — |
| build | `cmake --build build --target zene Lv2WorkerResponseTest -j4` | 0 | `build-11-red.log` |
| test | `ctest -R Lv2WorkerResponseTest --output-on-failure` (from `build/tests`) | **8** | `test-red-3.log` |
| re-apply | `git apply .../fix.patch` | 0 | — |
| build | `cmake --build build --target zene Lv2WorkerResponseTest -j4` | 0 | `build-12-green.log` |
| test | `ctest -R 'Lv2WorkerResponseTest\|WorkerAltStackTest\|Lv2StateTest\|Lv2MidiHandoffTest' --output-on-failure` | **0** | `test-green-4.log` |

`test-red-3.log` (unfixed product): `FAIL! aReplyWithoutItsPayloadIsNeverQueued ...
Actual (uut.log.replies[0].size): 8, Expected (uint32_t(sizeof(payload))): 4` and
`FAIL! anEmptyReplyIsDeliveredWithoutWaitingForAnother ... Actual (replies.size()): 0,
Expected: 1`; `Totals: 4 passed, 2 failed`. `test-green-4.log`: `4/4` passed.
`test-green-3.log` is the same run before the revert (exit 0), `test-red-2.log` an earlier
revert round (exit 8).

Family and gates:

| step | command | exit | log |
|---|---|---|---|
| family | `ctest -R 'Lv2StateTest\|Lv2MidiHandoffTest\|WorkerAltStackTest\|Lv2WorkerResponseTest\|Lv2InstrumentKeyRegressionTest\|WorkerAltStackRegistration'` | 0 (6/6) | `test-family-2.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-2.log` |

`gates-2.log`:

```
feature-check kads-new-p20-63 (base 8e48d6bd3, 6 changed files; ...)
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

(`gates-1.log` is the same run before `git add` of the new test file: `fork-sources` and
`all-sources-reproduce` failed only because the recipe `git ls-files` cannot derive a path that
is not in the index yet; `EXIT=1`.)

Registration: the new test file in `tests/CMakeLists.txt` + `tests/fork-sources.txt` +
`tests/all-sources.txt`; the changed inherited product file in `tests/upstream-modifications.txt`
(cluster new-p20-63), all in this commit. The build tree reconfigures through `make`'s
`cmake_check_build_system` rule (`build-2-reconfig.log`, exit 0) — a bare `cmake -S . -B build`
is refused by the lane guard (`configure-1.log`, exit 97).

## Self-check

Answers to the five ASK items of `submit_check.py` (`submit-1.log`, `RESULT: PASS - submit`):

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Reverted (`git apply -R .../fix.patch`, exit 0) → `build-11-red.log` exit 0,
   `ctest -R Lv2WorkerResponseTest` **exit 8** (`test-red-3.log`: `Totals: 4 passed, 2 failed`,
   the two failures being the finding's record and the zero-length reply). Re-applied
   (`git apply .../fix.patch`, exit 0) → `build-12-green.log` exit 0, the same test plus its
   family **exit 0** (`test-green-4.log`, 4/4). Both runs use the committed test file and the
   commit's product code other than the reverted hunks.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** No thread, sleep or
   timer takes part: `respond()` is driven from the test thread (the same call the worker thread
   makes, through the same public function) and `emitResponses()` is called synchronously, so
   the record state under test — a header with no payload behind it — is *injected by argument*
   (`respond(8, nullptr)`), not by timing. The ring is filled to a computed byte count for the
   exhaustion case (32004 + 763 of its 32767 usable bytes), so even the `NO_SPACE` boundary is a
   value, not a race. The worker object's thread is alive but idle and is joined by the
   destructor.
3. **The fix is at the cause and complete: every caller and sibling checked.** Callers of
   `emitResponses()`: one, `Lv2Proc::run()` (`Lv2Proc.cpp:409`). Callers of `respond()`: one,
   `staticWorkerRespond` (`Lv2Worker.cpp:76`), reached from a plug-in's `work()` at `:218` and
   `:245`; the inline (`s_inlineWorkDepth != 0`) branch delivers straight to `work_response()`
   and is unchanged. Sibling record path `scheduleWork()` → `workerFunc()`: same two writes but
   semaphore-ordered (the post happens after the payload write, the worker reads only after
   `m_sem.wait()`), so it is not affected and is left unchanged. The wider type the size flows
   into (`std::size_t` arithmetic, `m_response` of `bufferSize()` = 32768) was checked: with the
   completeness gate a record can be at most `read_space()` < ring size 32768, so `size` <
   32764 and the copy stays inside `m_response`. `LocklessRingBuffer`'s reader API
   (`read_space`, `peak`, `read`, `copy`) is used as documented; no other consumer of the
   response ring exists.
4. **No collateral damage.** Nothing here is saved or loaded: no schema, save format, command,
   undo step or signature changed, so old projects load exactly as before. The free-space limit
   and `LV2_WORKER_ERR_NO_SPACE` are unchanged; the one new check (`size && !data` →
   `LV2_WORKER_ERR_UNKNOWN`) rejects only a reply that could never be delivered, and no in-tree
   caller produces it (`staticWorkerRespond` is the only route). The family that exercises the
   worker, its thread launch, state restore and the MIDI handoff passes 6/6
   (`test-family-2.log`).
5. **ALREADY-FIXED / FALSE-POSITIVE item: not applicable.** The verdict is FIXED, so no such
   claim is made; the REAL evidence is `Lv2Proc.cpp:409`, `Lv2Worker.cpp:163`/`:270` and the RED
   failure in `test-red-3.log`.

Also unchecked here, stated rather than hidden: no TSan run (local TSan does not run on this
box, per the brief); the transient torn-record interleaving is reasoned from the ring-buffer
code, not executed (see "Not covered by the test" above).

Realtime, undo and commands: `emitResponses()` still allocates, frees, locks, waits and logs
nothing (it does strictly less work and one fewer callback in the torn case); no control command
was added, so the ControlCommandsSnapshot canary is untouched; undo is not involved. Registration
and gates: the table above (`gates-3.log`, exit 0, 7 changed files, report included).

## Other findings

1. **A reply that wraps the ring-buffer end is copied from the wrong memory (vendored library).**
   `src/3rdparty/ringbuffer/src/lib/ringbuffer.cpp` `ringbuffer_reader_base::read_space_1()`
   returns `range` whenever `read_ptr + range >= read_ptr`, instead of clamping at the buffer
   end, so `seq_base::copy()` of a sequence that wraps reads past the allocation and never reads
   the wrapped part. Reachable today from `Lv2Worker::emitResponses()` for any reply longer than
   the space left before the 32768-byte buffer end. Evidence: the first version of my test
   contained exactly that case and failed with matching 12760-byte prefix and diverging tail
   (`build/tests` run recorded in `test-red-1.log`); I removed the case rather than encode a
   vendored-library defect as expected behaviour. Not fixed here (vendored tree, separate cause;
   the fix would have to read the record through `seq_base::operator[]` or clamp the halves).
2. **A zero-length `schedule_work()` request is dropped.** `Lv2Worker::workerFunc()` does
   `if (readSpace <= sizeof(size)) { continue; }`, so a queued request with `size == 0` (a legal
   nudge in the LV2 worker spec) consumes the semaphore token and never reaches `work()`.
   Unrelated to the reply path (the request side is semaphore-ordered); left unchanged.
