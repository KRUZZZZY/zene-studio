FALSE-POSITIVE

# new-p10-420: Repeated state broadcasts create additional permanent timer loops

## Verdict evidence (verified in this session)

The finding assumes every `broadcastState()` call adds an independent recurring
timer chain. The code holds exactly one timer and re-arms it, so repeated calls
replace the pending wait instead of accumulating loops:

- `src/3rdparty/ableton-link/link/include/ableton/discovery/UdpMessenger.hpp:340`
  — `Impl` holds a single `Timer mTimer;` (not a timer per call).
- `src/3rdparty/ableton-link/link/include/ableton/discovery/UdpMessenger.hpp:220-228`
  — each call first does
  `mTimer.expires_from_now(delay > milliseconds{0} ? delay : nominalBroadcastPeriod);`
  then `mTimer.async_wait([this](const TimerError e){ if (!e) { broadcastState(); } });`.
  The `if (!e)` guard means a cancelled wait never reschedules.
- `src/3rdparty/ableton-link/link/include/ableton/platforms/asio/AsioTimer.hpp:83-85`
  — `expires_from_now` delegates to `mpTimer->expires_after(...)` on the one
  underlying `asio::system_timer`.
- `src/3rdparty/ableton-link/asio/include/asio/detail/deadline_timer_service.hpp:220`,
  `:227-231` — `expires_at` begins with `std::size_t count = cancel(impl, ec);`
  and `expires_after` delegates to `expires_at`, cancelling the pending wait.
- `src/3rdparty/ableton-link/asio/include/asio/basic_waitable_timer.hpp:130-137`
  — bundled asio docs: `expires_after()` cancels any pending asynchronous waits;
  a cancelled wait's handler receives `asio::error::operation_aborted`.
- `src/3rdparty/ableton-link/link/include/ableton/platforms/asio/AsioTimer.hpp:99-104`
  — `async_wait` overwrites the single shared handler
  (`*mpAsyncHandler = std::move(handler);`) before registering the new wait, so
  even a cancelled completion dispatched after re-arming invokes the current
  handler with `operation_aborted`, which the `if (!e)` guard drops.
- Both in-tree IoContexts use that same timer type:
  `src/3rdparty/ableton-link/link/include/ableton/platforms/asio/Context.hpp:59`
  (`using Timer = asio::AsioTimer;`) and
  `src/3rdparty/ableton-link/link/include/ableton/platforms/esp32/Context.hpp:109`
  (`using Timer = ::ableton::platforms::asio::AsioTimer;`).

Sole external caller and siblings (all checked, all use the same single-timer
re-arm pattern, none accumulates chains):

- `src/3rdparty/ableton-link/link/include/ableton/discovery/PeerGateway.hpp:83`
  — `mMessenger->broadcastState();` in `updateState()` (plus the constructor's
  initial call at `UdpMessenger.hpp:107` and the recursive call at `:226`).
- `src/3rdparty/ableton-link/link/include/ableton/discovery/InterfaceScanner.hpp:74-83`
  — identical `expires_from_now` + `async_wait` + `if (!e)` pattern in `scan()`.
- `src/3rdparty/ableton-link/link/include/ableton/discovery/PeerGateway.hpp:170-178`
  — prune timer: `expires_at` + `async_wait` + `if (!e)`.
- `src/3rdparty/ableton-link/link/include/ableton/link/Measurement.hpp:115-134`
  — `cancel()` + `expires_from_now` + `async_wait` + `if (!e)`.
- `src/3rdparty/ableton-link/link/include/ableton/link/Sessions.hpp:186-195`
  — `expires_from_now` + `async_wait` + `if (!e)`.

No guard was added: a naive `bool scheduled` in `broadcastState()` would break
the 50 ms rate-limit re-arm (`UdpMessenger.hpp:208-214`, `:231`, where a
too-early call must move the wait to last+50 ms) and the schedule-before-send
exception resilience (`:216-219`). The vendored headers are byte-identical to
upstream, so a product patch here would also need manifest care for no gain.

## Deterministic proof (no sleeps, no threads, no wall-clock waits)

A scratch harness (not shipped; kept in the run tmp dir) drives
`ableton::platforms::asio::AsioTimer` on a manual `asio::io_context`, mimics
the `UdpMessenger.hpp:220-228` schedule step, and drains with `poll_one()`:

- Control: 3 independent `asio::system_timer`s expiring in the past → 3 success
  callbacks (the harness can see accumulation when it exists).
- Phase 1: 10 rapid `expires_from_now(60s)` + `async_wait` rounds on ONE
  `AsioTimer`, then drain → 9 `operation_aborted` deliveries, 0 successes.
- Phase 2: expire the single surviving wait (expiry in the past) → exactly
  1 success callback, 10 aborted deliveries total, 0 other errors.

Result (`logs/16-proof-run.log`): all 7 checks PASS, `ALL-PASS: failures=0`.
If the finding were real, phase 1/2 would show N success callbacks instead.

## Commands run (with EXIT codes, from logs in the run log folder)

- `g++ -std=c++20 -O0 -g -I…/ableton-link/link/include -I…/ableton-link/asio/include …/udp_timer_proof.cpp -pthread -o …/udp_timer_proof > logs/15-proof-build.log 2>&1` — EXIT=0
- `timeout 20 …/udp_timer_proof > logs/16-proof-run.log 2>&1` — EXIT=0 (all checks PASS)
- `cmake --build build --target AbletonLinkInteropTest -j4 > logs/17-interop-build.log 2>&1` — EXIT=0
- `ctest -R AbletonLinkInteropTest --output-on-failure > logs/18-interop-test.log 2>&1` (from `build/tests`) — EXIT=0 (`1/1 Test #754: AbletonLinkInteropTest Passed 20.16 sec`)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/19-feature-check.log 2>&1` — EXIT=0 (all PASS)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-420 > logs/20-submit-check.log 2>&1` — EXIT=0 (`RESULT: PASS - submit`, all items PASS; ASK items answered below).

No product files were changed (`git diff` is empty apart from this report), so
there is no fix to revert for a red/green cycle; the proof above is the
deterministic evidence that the claimed accumulation does not occur.

## Self-check

- Regression test FAILS without / PASSES with the product change: not
  applicable — FALSE-POSITIVE claim-only closure with zero product diff
  (submit_check.py:147-150). The deterministic harness instead proves the
  negative on unmodified code (logs/15-16, EXIT=0), and its control case
  (3 independent timers → 3 successes) shows it detects real accumulation.
- Deterministic test: yes — manual `io_context`, single thread, `poll_one()`
  draining, expiry-in-the-past timers; no sleeps, wall-clock waits or races.
  Seam: `ableton::platforms::asio::AsioTimer` used exactly as
  `UdpMessenger::Impl` uses it (`expires_from_now` + `async_wait` + `if (!e)`).
- Fix at the cause, callers/siblings consistent: no fix needed. Every caller
  (`UdpMessenger.hpp:107` ctor, `:226` recursion, `PeerGateway.hpp:83`) and
  every sibling (`InterfaceScanner.hpp:74-83`, `PeerGateway.hpp:170-178`,
  `Measurement.hpp:115-134`, `Sessions.hpp:186-195`) was checked; all share the
  single-timer re-arm + `if (!e)` pattern and stay consistent unchanged.
- No collateral damage: zero product diff; `AbletonLinkInteropTest` passed
  (logs/17-18, EXIT=0) proving discovery still works; feature_check PASS
  (logs/19, EXIT=0). No limit/check added, so no caller can be rejected;
  old projects/saved data untouched.
- ALREADY-FIXED/FALSE-POSITIVE code evidence: `UdpMessenger.hpp:220-228`,
  `:340`; `AsioTimer.hpp:83-85`, `:99-104`; `deadline_timer_service.hpp:220`,
  `:227-231`; `basic_waitable_timer.hpp:130-137`; `Context.hpp:59` (asio),
  `esp32/Context.hpp:109`.
- Undo/commands/realtime: nothing added to product code; no commands touched,
  nothing runs on the audio thread. The harness is scratch-only test evidence.
- GUI/portability: no GUI files changed; no new API used in product code.

## Other findings

- Expired-but-not-yet-dispatched edge: when `expires_after` cancels 0 waits
  (asio docs, `basic_waitable_timer.hpp:132-134`), the already-queued success
  completion invokes the current shared handler once with `!e`, which calls
  `broadcastState()` once; that call cancels the just-registered wait and
  registers exactly one new one. Still a single chain (traced in session).
- `AsioTimer::expires_from_now` discards asio's cancelled-count return
  (`AsioTimer.hpp:83-85`). Harmless for the two in-tree contexts (both
  `AsioTimer`), but a hypothetical custom `Timer` whose `expires_from_now`
  does not cancel pending waits would revive this finding. Not present in-tree.
- Concurrent `broadcastState()` calls from multiple threads would race on
  `mTimer`/`mLastBroadcastTime` and the shared `AsyncHandler`
  (`AsioTimer.hpp:102`). That is a separate thread-safety assumption (calls are
  serialized on the single Link io thread, `platforms/asio/Context.hpp:81-99`),
  not the loop-accumulation bug reported here; not changed in this unit.
- Harness artifact (scratch only): destroying `asio::system_timer`s on the
  same manually-polled `io_context` disturbed later `poll_one()` draining in
  this vendored asio build (intermediate logs/02, /10 failures). The final
  proof isolates the control timers on their own `io_context` (logs/15-16 PASS).
