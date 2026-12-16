FALSE-POSITIVE

# cluster new-p23-109 — "conditionally-enabled futex mutex never wakes waiters on unlock"

**Reported:** `src/3rdparty/ableton-link/asio/include/asio/detail/futex_slim_mutex.hpp`, `unlock()` at
line 80. The finding's `~80` has not moved; its `file` field says `futex_slim_mutex.h`, but the file is
`.hpp`.

**Claim under test:** `unlock()` reads `if (state_.fetch_sub(1, std::memory_order_release) != 1)`; the
finding says that "when the mutex was contended (state 2), fetch_sub yields 1, so the condition is
false, the state is left at 1, and no futex wake is issued, deadlocking waiters".

## Verdict: FALSE-POSITIVE

`std::atomic::fetch_sub` returns the value the object held **before** the subtraction, not after
(cppreference `https://en.cppreference.com/w/cpp/atomic/atomic/fetch_sub`: "The value immediately
preceding the effects of this function in the modification order of `*this`"). A contended unlock
therefore returns **2**, not 1. `2 != 1` is true, so the branch runs: the subtraction moves the state
2 → 1, the `store(0)` moves it to 0, and `futex_wake()` issues `FUTEX_WAKE_PRIVATE`
(`futex_slim_mutex.hpp:80-84`, `:99-103`).

The `!= 1` test *is* the "a waiter is present" test. The state encoding is
`0 = unlocked, 1 = locked with no waiters, 2 = locked with waiters` (`:110-113`), and every thread that
decides to block first publishes 2 with `exchange(2)` (`:61-75`), so an unlock that reads anything
other than 1 always has a waiter to release. The finding inverts the predicate: `== 1` would be the
version that skips the wake exactly when waiters exist.

The finding's proposed replacement, `if (state_.exchange(0, release) == 2) futex_wake();`, is
behaviourally identical for every reachable state (from 1: exchange returns 1, no wake, ends at 0;
from 2: exchange returns 2, wake, ends at 0). It would swap correct code for equivalent correct code,
and it would also break the vendored file's byte identity with upstream asio, which this tree relies on.

Evidence read on this branch in this session:

| # | Evidence |
|---|---|
| 1 | `futex_slim_mutex.hpp:78-85` — `unlock()`: `if (state_.fetch_sub(1, std::memory_order_release) != 1) { state_.store(0, std::memory_order_release); futex_wake(); }`. |
| 2 | `futex_slim_mutex.hpp:99-103` — `futex_wake()` is a real `::syscall(SYS_futex, futex_addr(), FUTEX_WAKE_PRIVATE, 1, 0, 0, 0)`. |
| 3 | `futex_slim_mutex.hpp:110-113` — the state encoding the finding misreads: `0 = unlocked, 1 = locked with no waiters, 2 = locked with waiters`. |
| 4 | `futex_slim_mutex.hpp:61-75` — `lock()` publishes 2 with `exchange(2)` before it waits, so every waiter leaves "2" behind for the unlocker's RMW to read. |
| 5 | Contract for item 1: `fetch_sub` returns the pre-subtraction value — `https://en.cppreference.com/w/cpp/atomic/atomic/fetch_sub`. |
| 6 | The file is a byte-identical copy of upstream asio 1.38.2. `MANIFEST.tsv:110` pins `chriskohlhoff/asio@8806a6803cde7054c3049d3666d3ec36786568c5` blob `1bc1fd77cc48af1169cc5cecb3181ca8eae35ec0`, and `git hash-object` prints exactly that. The upstream file fetched at that commit (`https://raw.githubusercontent.com/chriskohlhoff/asio/8806a6803cde7054c3049d3666d3ec36786568c5/include/asio/detail/futex_slim_mutex.hpp`) carries the same `unlock()`. `README.lmms:66` lists the four deliberate local modifications; this file is not one of them. |
| 7 | Sibling: `atomic_slim_mutex.hpp:74-82` uses the same `fetch_sub(1) != 1` shape with `state_.notify_one()`, so the pattern is asio's design for both slim mutexes (`futex_slim_mutex.hpp:116`, `atomic_slim_mutex.hpp:94` are the only two `conditionally_enabled_mutex` specialisations), not a fork typo. The tree's older asio copy under `plugins/CarlaBase/.../hylia/link/asio` has only the generic `conditionally_enabled_mutex` and no `futex_slim_mutex`, so there is no third copy to keep in sync. |
| 8 | Callers: `slim_mutex.hpp:36-37` typedefs `slim_mutex = futex_slim_mutex` under `ASIO_HAS_FUTEX`, and `epoll_reactor.hpp:53` typedefs `conditionally_enabled_mutex<slim_mutex> mutex` — the specialisation in the same header, whose `unlock()` (`futex_slim_mutex.hpp:240-245`) forwards to the code above. |
| 9 | The code ships in this build: `src/CMakeLists.txt:321-327` builds `core/AbletonLinkSession.cpp` against `ableton_link`; `build/CMakeCache.txt` has `WANT_ABLETON_LINK:BOOL=ON`; that translation unit's command in `build/compile_commands.json` carries `-DASIO_STANDALONE=1` and the vendored asio include path, the same configuration in which `config.hpp:971-980` defines `ASIO_HAS_FUTEX`. |

## Executable proof

Three throwaway programs in this run's log folder; no product file was touched. They use the vendored
header unmodified, compiled with the same include path and `-DASIO_STANDALONE=1` the product uses.

### 1. Deterministic: which branch does a contended unlock take?

`ev1-fetchsub.cpp` has no threads, no sleeps and no clock: it evaluates the exact expression from
`unlock()` against a state of 1 and a state of 2.

```
state_before=1 fetch_sub_returns=1 state_after=0 store0_and_futex_wake=SKIPPED
state_before=2 fetch_sub_returns=2 state_after=1 store0_and_futex_wake=TAKEN
```

The contended case returns 2 and takes the wake branch — the opposite of the finding's premise.

### 2. The real vendored mutex under 4-thread contention

`ev2-contention.cpp` includes `asio/detail/futex_slim_mutex.hpp` from the worktree and runs
4 threads × 200 000 contended `lock()`/`unlock()` pairs with a 120 s watchdog that would `_Exit(3)`
on a stall:

```
ASIO_HAS_FUTEX=1 threads=4 iterations_each=200000 counter=800000 expected=800000 OK
```

### 3. The futex syscalls actually issued

There is no `strace` on this box, so `ev3-futexcount.c` interposes `syscall(2)` for the demo process
only (`LD_PRELOAD`) and counts the two ops:

```
[futex-count] FUTEX_WAIT=48140 FUTEX_WAKE=82854
ASIO_HAS_FUTEX=1 threads=4 iterations_each=200000 counter=800000 expected=800000 OK
```

Waiters both block (48 140 `FUTEX_WAIT_PRIVATE`) and are woken (82 854 `FUTEX_WAKE_PRIVATE`), and the
workload completes. "Never wakes waiters" is refuted executably, not only by reading the code.

## Commands and exit codes

All from this session; `LOG=/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-109.r1/logs`,
`WT=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-109`.

| # | Command | Observed | Exit |
|---|---|---|---|
| 1 | `cd $WT/src/3rdparty/ableton-link && git hash-object asio/include/asio/detail/futex_slim_mutex.hpp` | `1bc1fd77cc48af1169cc5cecb3181ca8eae35ec0` = the `MANIFEST.tsv:110` upstream blob sha | 0 |
| 2 | `g++ -std=c++20 -O1 -pthread -o "$LOG/ev1-fetchsub" "$LOG/ev1-fetchsub.cpp"` | built | 0 |
| 3 | `g++ -std=c++20 -O1 -pthread -I "$WT/src/3rdparty/ableton-link/asio/include" -DASIO_STANDALONE=1 -o "$LOG/ev2-contention" "$LOG/ev2-contention.cpp"` | built | 0 |
| 4 | `gcc -std=c11 -O1 -shared -fPIC -o "$LOG/libfutexcount.so" "$LOG/ev3-futexcount.c" -ldl` | built | 0 |
| 5 | `"$LOG/ev1-fetchsub" > "$LOG/evidence-1.log" 2>&1` | the two lines in proof 1 | 0 |
| 6 | `timeout 200 "$LOG/ev2-contention" > "$LOG/evidence-2.log" 2>&1` | the line in proof 2 | 0 |
| 7 | `LD_PRELOAD="$LOG/libfutexcount.so" timeout 200 "$LOG/ev2-contention" > "$LOG/evidence-3.log" 2>&1` | the two lines in proof 3 | 0 |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py "$WT"` | gate table below (`logs/gates-1.log`) | 0 |
| 9 | Web fetches | upstream asio file at the pinned commit; `fetch_sub` return-value contract (URLs in the table above) | n/a |

Gate table (`logs/gates-1.log`):

```
feature-check kads-new-p23-109 (base 8e48d6bd3, 0 changed files; logs in .../build/feature-check)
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

Re-run on the committed tree (`logs/gates-2.log`): the same eight PASS rows with `1 changed files`
(this report) and `RESULT: PASS`, `EXIT_GATES=0`.

## Why there is no product change and no new test

The verdict is FALSE-POSITIVE: the reported behaviour does not exist, so there is no product change to
make, nothing to revert, and no RED/GREEN pair to produce. A repository regression test is also the
wrong instrument here: what is correct is upstream asio's byte identity and a contended wake-up, and a
test of the latter needs threads and a stall window, which the brief forbids in the suite. Nothing was
added to `tests/`, no test was skipped or weakened, and no control command or registration entry
changed. `git diff` for this job is this report only.

## Self-check

| ASK | Answer |
|---|---|
| The regression test FAILS with the product change reverted and PASSES with it (exit codes). | No product change: this commit touches only `docs/`. There is nothing to revert. The refutation is instead executable and single-shot: `ev1-fetchsub` exits 0 and prints `state_before=2 fetch_sub_returns=2 … store0_and_futex_wake=TAKEN` (`evidence-1.log`), and the contention run exits 0 with `counter=800000 expected=800000 OK` and `FUTEX_WAKE=82854` (`evidence-2.log`, `evidence-3.log`). |
| The test is deterministic: no wall-clock timing, sleeps or races. | Proof 1 is a single-threaded program with no sleeps and no clock: it evaluates the exact expression `state_.fetch_sub(1) != 1` for states 1 and 2. Proofs 2 and 3 are contention demonstrations, not the decision basis: they use a watchdog only to turn a hypothetical stall into a non-zero exit code, and they corroborate what proof 1 and the code already establish. |
| The fix is at the cause and complete; every caller and sibling was checked. | No fix was made. The whole family was walked anyway: `futex_slim_mutex.hpp:78-85` (reported), its only caller `conditionally_enabled_mutex<futex_slim_mutex>::unlock()` (`:240-245`), the `slim_mutex` typedef that selects it (`slim_mutex.hpp:36-37`), the reactor that uses it (`epoll_reactor.hpp:53`), and the sibling `atomic_slim_mutex.hpp:74-82` — all consistent with the same 0/1/2 protocol, none changed. |
| No collateral damage; old projects and saved data still load as before. | No product file, data, save format or command was touched, so old projects and saved data are bit-for-bit unaffected. Nothing in this job adds a limit or a check. |
| If ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it. | `futex_slim_mutex.hpp:80-84`: `fetch_sub` returns the pre-subtraction value, so a contended unlock (state 2) returns 2, `2 != 1` is true, and `state_.store(0)` + `futex_wake()` run; the state contract at `:110-113` and the waiter's `exchange(2)` at `:61-75` show that "not 1" means "waiters present". Contract citation: `https://en.cppreference.com/w/cpp/atomic/atomic/fetch_sub`. Corroboration: the file is byte-identical to upstream asio 1.38.2 (`MANIFEST.tsv:110`, `git hash-object`) and the contended run issues 82 854 `FUTEX_WAKE_PRIVATE` and completes. |

## Other findings

- The finding's `file` field names `futex_slim_mutex.h` while the file is `futex_slim_mutex.hpp`, and
  its proposed change would be a behavioural no-op against the current code — a sign it was written
  from a summary rather than from the file.
- `README.lmms:58-64` documents a loop that verifies every vendored file against `MANIFEST.tsv`
  (`git hash-object` == the recorded upstream blob sha), but none of the eight gates in
  `feature_check.py` runs it, so an edit to a vendored asio/Link header would pass the gate table.
  Narrow follow-up worth queuing (not done here, out of scope): wire that loop into a gate script, and
  keep the four deliberate local modifications listed in `README.lmms:66-95` as its documented
  exception list. I checked this one file by hand and it matches.
