FIXED

`ThreadPool::enqueue` rejected callbacks that take a copied argument by non-const lvalue reference,
because the stored argument tuple was handed to `std::apply` as an rvalue. The fix passes the stored
arguments back in the category each one was enqueued with whenever the callable does not accept them
as rvalues; every call that compiled before keeps the exact all-rvalue invocation it had.

## Verdict evidence (code, this branch)

- Before this fix, `include/ThreadPool.h:57` (at `e2517b5418~1`) derived `ReturnType` from
  `std::apply(std::declval<CallableReference>(), std::declval<ArgumentTuple&&>())` and the task closure
  invoked `std::apply(fn, std::move(args))` (or `std::apply(std::move(fn), std::move(args))` when the
  callable itself was an rvalue), so every stored element reached the callable as
  `T&&`. A callback declared `(int&)` cannot bind that, and `std::apply` performs the INVOKE inside its
  body, so the failure is a hard error, not a substitution failure: the translation unit does not
  compile.
- The regression came in with `22e0e8a6c8` ("Port ThreadPool task forwarding fix (cluster
  new-p10-413-port)"), which replaced the old `std::apply(fn, args)` (lvalue tuple; move-only
  arguments could not be moved) with the rvalue tuple. `git show 22e0e8a6c8 -- include/ThreadPool.h`
  shows both the removed `std::apply(fn, args)` line and the added `std::move(args)` one, which is why
  `enqueue([](int& n) { return ++n; }, value)` compiled before that commit and not after it.
- Reproduction on the unfixed tree (log `01-build-red.log`, exit 2):
  `error: no matching function for call to '__invoke(ThreadPoolTest::enqueuesLvalueReferenceArgument()::<lambda(int&)>, std::__tuple_element_t<0, std::tuple<int> >)'`
  and `error: no type named 'type' in 'struct std::__invoke_result<<lambda(int&)>, int>'`.
- Callers checked (only product user, so no caller depends on the old rvalue category):
  `src/gui/FileSearchJob.cpp:57` (`m_task = ThreadPool::instance().enqueue(std::move(fn));`, no
  arguments), `src/gui/FileBrowser.cpp:73` and `src/core/ThreadPool.cpp:24` include the header but do
  not call `enqueue`. `tests/src/core/ThreadPoolTest.cpp:52` is the only other translation unit.

## The fix

- `include/ThreadPool.h:57-60` — `ReturnType` now comes from `invokeStored<Args...>` over the stored
  tuple as an lvalue, so the deduction matches the invocation that will actually happen.
- `include/ThreadPool.h:66-76` — the task closure calls `invokeStored<Args...>(fn, args, ...)` with the
  same callable category as before (`fn` lvalue or `std::move(fn)`).
- `include/ThreadPool.h:111-135` — new private helpers:
  - `invokeStored` (`:123-135`): if the callable is invocable with every stored element as an rvalue it
    applies the tuple exactly as the buggy code did (`std::apply(fn, std::move(args))`, line 128), so
    mutable / move-only / ref-qualified callables and move-only arguments are untouched. Otherwise each
    element is passed back through `StoredArgumentForward` (line 133).
  - `StoredArgumentForward<Arg, Stored>` (`:115-118`): an element enqueued as an lvalue is passed as a
    **mutable lvalue of the stored copy** (`Stored&`, not `Arg`) when the stored type still has that
    category, otherwise as an rvalue — so a copied argument from a `const int` lvalue reaches an `int&`
    parameter (the copy in the tuple is the pool's own, never the caller's object), a mixed call
    (`int&` plus `std::unique_ptr`) binds the reference and still moves the pointer, and an argument
    that decayed on storage (a string literal to `const char*`) keeps the rvalue it has today.
    Round 1 forwarded `Arg` here, which kept the source `const` and rejected `const int` lvalues; see
    "Round 2 correction" below.
- `include/ThreadPool.h:40` — `#include <utility>` for `std::index_sequence` / `std::forward`.
- No change to `src/core/ThreadPool.cpp`: the queue, the worker loop, the drain-on-shutdown behaviour
  and the exception path are untouched, and `enqueue` still takes the same lock and push as before.

## Test matrix

| Path | Case | Where it is covered |
|---|---|---|
| Normal | nullary callable, mutable callable, move-only capture, move-only argument, rvalue- and lvalue-qualified callables | `ThreadPoolTest` (`enqueuesMutableCallable`, `enqueuesMoveOnlyCallable`, `enqueuesMoveOnlyArgument`, `enqueuesRvalueQualifiedCallable`, `enqueuesLvalueQualifiedCallable`) — all still pass |
| The bug | copied argument taken by non-const lvalue reference: compiles, receives the stored copy as an lvalue, caller's variable untouched | new `enqueuesLvalueReferenceArgument` (`tests/src/core/ThreadPoolTest.cpp:176-182`) |
| The bug, mixed pack | `int&` plus move-only `unique_ptr` in one call: reference binds, pointer is still moved | new `enqueuesLvalueReferenceAndMoveOnlyArgument` (`:199-207`) |
| The bug, const source (round 2) | argument copied from a `const int` lvalue reaching an `int&` parameter: compiles, mutates the pool's copy only | new `enqueuesConstLvalueCopyByReference` (`:186-193`) |
| The bug, const source in a mixed pack (round 2) | `const int` lvalue plus a move-only `unique_ptr` in one call | new `enqueuesConstLvalueCopyAndMoveOnlyArgument` (`:196`) |
| Failure | callable throws: exception reaches the caller through `future::get()`, worker stays usable | `throwingTaskCompletesItsFutureAndKeepsThePoolUsable` — unchanged and passing |
| Exhaustion / reconfiguration | zero worker request, zero hardware concurrency (child process), partial worker startup failure (pthread interposition child), destruction draining queued tasks | `zeroWorkerRequestStillRunsTasks`, `zeroHardwareConcurrencyStillRunsTasks`, `partialStartupFailureStopsStartedWorkers`, `destructionDrainsQueuedTasks` — unchanged and passing |
| Other call shapes (no collateral damage) | lvalue to by-value, `std::string&&`, `const&`, string literal (decayed array), move-only rvalue, nullary, reference-returning callable, `std::future<int&>` result type | scratch compile check `logs/call-shapes-check.cpp`: green `logs/13-call-shapes-green.log` exit 0; with the fix reverted `logs/14-call-shapes-red.log` exit 1 fails **only** on the two lvalue-reference lines, so nothing else changed category |
| Audio thread | `enqueue` is called only from `src/gui/FileSearchJob.cpp` (GUI); the diff adds no allocation, lock, wait, I/O or logging, and the dispatch is `if constexpr` (compile time) | `src/gui/FileSearchJob.cpp:57`, `include/ThreadPool.h:111-134` |
| Platforms | plain C++20 (function template with a leading pack, `std::remove_cvref_t`, `std::index_sequence`), no Qt and no OS API in the header | built here with GCC 16.2.1. MSVC/macOS not built locally — see Self-check |

Dependencies confirmed before editing: the test target exists and is registered (`tests/CMakeLists.txt:937`,
`ENABLE_EXPORTS`/`CMAKE_DL_LIBS` at `:2890-2893`), the test source is registered in
`tests/fork-sources.txt:3154`, and the header is registered in `tests/upstream-modifications.txt`.

## Regression test

`tests/src/core/ThreadPoolTest.cpp:174-207`, four slots:

- `enqueuesLvalueReferenceArgument` — `enqueue([](int& number) { return ++number; }, value)` returns 42
  and leaves the caller's `value` at 41.
- `enqueuesLvalueReferenceAndMoveOnlyArgument` — `enqueue([](int&, std::unique_ptr<int>) {...}, value,
  std::make_unique<int>(2))` returns 42.
- `enqueuesConstLvalueCopyByReference` — the same call with `const auto value = 41;` (the round-2 case):
  returns 42 and leaves the caller's const variable at 41.
- `enqueuesConstLvalueCopyAndMoveOnlyArgument` — the `const int` lvalue beside `std::make_unique<int>(2)`
  in one call: returns 42.

Deterministic: no sleep, no wall clock, no race. The assertion is the value the callback returns from
the stored copy; the pool's `future::get()` is the only synchronisation. All four slots are compile-time
contracts as well, which is why each RED stage is a compile failure.

## Round 2 correction

Round 1 forwarded the *enqueued* type (`Arg`), so an argument copied from a `const int` lvalue was handed
back as `const int&` while the stored element is a plain mutable `int`. A callback declared `(int&)` could
not bind that, which the reviewer reproduced as
`error: no matching function for call to 'invoke(<lambda(int&)>, const int&)'` (this session's
`new-p14-335.r2/logs/01-build-red.log`, exit 2). It is the same defect family as the reported one and it
compiled before `22e0e8a6c8`: the pre-port code applied the tuple as an lvalue, and `std::get` on a
`std::tuple<int>` yields `int&` — mutable, because the tuple holds the pool's own copy, never the caller's
object.

The correction is commit `b298fefc75` ("qa-fix(new-p14-335): pass copied const lvalues as mutable
storage"), one line in `include/ThreadPool.h:118`: the lvalue branch forwards `Stored&` instead of `Arg`.
The decision to treat the argument as an lvalue still comes from `Arg` (and the decay guard still excludes
a string literal), but the reference type comes from the stored element, which is what the callable
actually receives. Verified this session: RED at `01-build-red.log` exit 2 with that exact error, GREEN at
`04`/`05` (16 passed, 0 skipped, both const slots `PASS`), and the two const call sites are the only ones
the one-line revert breaks in the scratch shape check (`06`/`07`).

## Commands and exit codes, round 1 (log folder `new-p14-335.r1/logs`)

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| RED build (test added, header unfixed) | `cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-335 && cmake --build build --target ThreadPoolTest --parallel 4 > .../logs/01-build-red.log 2>&1` | 2 | `01-build-red.log` |
| RED test | `cd build/tests && ctest -R '^ThreadPoolTest$' --output-on-failure > .../logs/02-ctest-red.log 2>&1` | 8 | `02-ctest-red.log` (`Could not find executable .../build/tests/ThreadPoolTest`) |
| GREEN build | `cd <wt> && cmake --build build --target zene ThreadPoolTest --parallel 4 > .../logs/03-build-green.log 2>&1` | 0 | `03-build-green.log` |
| GREEN test | `cd build/tests && ctest -R '^ThreadPoolTest$' --output-on-failure > .../logs/04-ctest-green.log 2>&1` | 0 | `04-ctest-green.log` (1/1 passed) |
| GREEN verbose | `cd build/tests && ./ThreadPoolTest -v1 > .../logs/05-test-green-verbose.log 2>&1` | 0 | 14 passed, 0 failed, 0 skipped; both new slots `PASS` |
| Product patch | `cd <wt> && git diff -- include/ThreadPool.h > .../logs/fix.patch` | 0 | 69 lines, product file only |
| 4b RED apply | `cd <wt> && git apply -R .../logs/fix.patch` | 0 | header back to the unfixed text |
| 4b RED build | `cd <wt> && rm -f build/tests/ThreadPoolTest && cmake --build build --target ThreadPoolTest --parallel 4 > .../logs/06-build-red-after-revert.log 2>&1` | 2 | same `__invoke(<lambda(int&)>, int)` error |
| 4b RED test | `cd build/tests && ctest -R '^ThreadPoolTest$' --output-on-failure > .../logs/07-ctest-red-after-revert.log 2>&1` | 8 | `Could not find executable` |
| 4b GREEN apply | `cd <wt> && git apply .../logs/fix.patch` | 0 | fix restored |
| 4b GREEN build | `cd <wt> && cmake --build build --target zene ThreadPoolTest --parallel 4 > .../logs/08-build-green-after-reapply.log 2>&1` | 0 | `08-build-green-after-reapply.log` |
| 4b GREEN test | `cd build/tests && ctest -R '^ThreadPoolTest$' --output-on-failure > .../logs/09-ctest-green-after-reapply.log 2>&1` | 0 | 100% tests passed out of 1 |
| 4b GREEN verbose | `cd build/tests && ./ThreadPoolTest -v1 > .../logs/10-test-green-verbose-after-reapply.log 2>&1` | 0 | 14 passed, 0 skipped |
| Sibling shapes, fixed header | `g++ -std=c++20 -I include -Wall -Wextra -fsyntax-only .../logs/call-shapes-check.cpp > .../logs/13-call-shapes-green.log 2>&1` | 0 | no output, no warnings |
| Sibling shapes, fix reverted | `git apply -R .../logs/fix.patch; g++ -std=c++20 -I include -fsyntax-only .../logs/call-shapes-check.cpp > .../logs/14-call-shapes-red.log 2>&1; git apply .../logs/fix.patch` | 1 / 0 | only the two lvalue-reference call sites fail |
| Final build of every target including the header | `cd <wt> && cmake --build build --target zene ThreadPoolTest --parallel 4 > .../logs/16-build-final.log 2>&1` | 0 | `16-build-final.log` |
| Affected ctest family | `cd build/tests && ctest -R 'ThreadPool\|FileSearch' --output-on-failure > .../logs/19-ctest-family.log 2>&1` | 0 | 2/2 passed (`ThreadPoolTest`, `FileSearchJobTest`; the latter links the object built from `src/gui/FileSearchJob.cpp`, the only caller of `enqueue`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > .../logs/15-feature-check.log 2>&1` | 0 | `RESULT: PASS`, all eight gates PASS |

`logs/17-ctest-family.log` is the same ctest family run before `FileSearchJobTest` had ever been built on this tree; it reports that target `Not Run` (exit 8) because its binary did not exist yet. `logs/18` built it (exit 0) and `logs/19` is the valid run.

`logs/11-call-shapes-green.log` and `logs/12-call-shapes-green.log` are earlier runs of the same scratch
check that failed on two dereferences in my own scratch `return` expression (`*future.get()`), not in
the header; `logs/13` is the valid run.

Registration: `tests/upstream-modifications.txt` gained one entry for `include/ThreadPool.h` (the
inherited file this change touches) naming both new test slots; `tests/fork-sources.txt` already lists
`tests/src/core/ThreadPoolTest.cpp:3154`.

## Commands and exit codes, round 2 (log folder `new-p14-335.r2/logs`)

Round 2's product change is already committed (`b298fefc75`), so the 4b patch is the commit's own header
hunk rather than a working-tree diff.

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| Round-2 product patch | `cd <wt> && git diff b298fefc75~1 b298fefc75 -- include/ThreadPool.h > .../new-p14-335.r2/logs/fix.patch` | 0 | 13 lines, `include/ThreadPool.h` only |
| RED apply | `cd <wt> && git apply -R .../new-p14-335.r2/logs/fix.patch` | 0 | line 118 back to `Arg` |
| RED build (const slots present) | `cd <wt> && rm -f build/tests/ThreadPoolTest && cmake --build build --target ThreadPoolTest --parallel 4 > .../logs/01-build-red.log 2>&1` | 2 | `01-build-red.log`: `ThreadPool.h:132:43: error: no matching function for call to 'invoke(<lambda(int&)>, const int&)'` for both const slots |
| RED test | `cd build/tests && ctest -R '^ThreadPoolTest$' --output-on-failure > .../logs/02-ctest-red.log 2>&1` | 8 | `Could not find executable .../build/tests/ThreadPoolTest` |
| GREEN apply | `cd <wt> && git apply .../logs/fix.patch` | 0 | line 118 back to `Stored&` |
| GREEN build (`zene` + test) | `cd <wt> && cmake --build build --target zene ThreadPoolTest --parallel 4 > .../logs/03-build-green.log 2>&1` | 0 | `03-build-green.log` |
| GREEN test | `cd build/tests && ctest -R '^ThreadPoolTest$' --output-on-failure > .../logs/04-ctest-green.log 2>&1` | 0 | 100% tests passed out of 1 |
| GREEN verbose | `cd build/tests && ./ThreadPoolTest -v1 > .../logs/05-test-green-verbose.log 2>&1` | 0 | 16 passed, 0 failed, 0 skipped; both const slots `PASS` |
| Sibling shapes, fixed header | `g++ -std=c++20 -I include -Wall -Wextra -fsyntax-only .../logs/call-shapes-check.cpp > .../logs/06-call-shapes-green.log 2>&1` | 0 | 13 shapes (const and non-const lvalues, mixed, by-value, `T&&`, `const&`, literal, move-only, nullary, `future<int&>`) compile with no warnings |
| Sibling shapes, one-line revert | `git apply -R .../logs/fix.patch; g++ -std=c++20 -I include -fsyntax-only .../logs/call-shapes-check.cpp > .../logs/07-call-shapes-red.log 2>&1; git apply .../logs/fix.patch` | 1 / 0 | only the two `const int` -> `int&` call sites fail |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > .../logs/08-feature-check.log 2>&1` | 0 | `RESULT: PASS`, all eight gates PASS |

Registration: `tests/upstream-modifications.txt` gained one entry for `include/ThreadPool.h` in round 1
naming the two lvalue slots, and one in round 2 naming the const-lvalue correction and its two slots;
`tests/fork-sources.txt` already lists `tests/src/core/ThreadPoolTest.cpp:3154`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Round 1 (whole fix reverted): `git apply -R logs/fix.patch` (exit 0) → `cmake --build build --target
  ThreadPoolTest` exit **2** (`new-p14-335.r1/logs/06-build-red-after-revert.log`) → `ctest -R
  '^ThreadPoolTest$'` exit **8** (`07`, executable absent because the test cannot compile); restored:
  build exit **0** (`08`), `ctest` exit **0** (`09`, 1/1), `./ThreadPoolTest -v1` exit **0** with 14
  passed / 0 skipped (`10`), including `PASS: enqueuesLvalueReferenceArgument()` and
  `PASS: enqueuesLvalueReferenceAndMoveOnlyArgument()`.
  Round 2 (the const-lvalue correction reverted; `new-p14-335.r2/logs`): `git apply -R logs/fix.patch`
  (exit 0) → build exit **2** (`01-build-red.log`, `ThreadPool.h:132:43: error: no matching function for
  call to 'invoke(<lambda(int&)>, const int&)'` for `enqueuesConstLvalueCopyByReference` and
  `enqueuesConstLvalueCopyAndMoveOnlyArgument`) → `ctest` exit **8** (`02`); restored: build exit **0**
  (`03`, targets `zene` and `ThreadPoolTest`), `ctest` exit **0** (`04`, 1/1), `./ThreadPoolTest -v1`
  exit **0** with 16 passed / 0 skipped (`05`), including `PASS: enqueuesConstLvalueCopyByReference()`
  and `PASS: enqueuesConstLvalueCopyAndMoveOnlyArgument()`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The only synchronisation is
  `std::future::get()` on the returned task; the assertion is an integer the callback computes from the
  stored copy (`41 -> 42`, `40 + 2 = 42`). No timer, no sleep, no injected clock, no detached thread.
- **The fix is at the cause and complete: every caller and sibling checked.** Round 2 closed the one
  sibling the round-1 helper got wrong: the reference type now comes from the stored element, so a copy
  taken from a `const` lvalue is passed as a mutable lvalue (the pool's own copy) instead of `const T&`
  (`include/ThreadPool.h:118`), which is what the pre-port `std::apply(fn, args)` did for every element.
  The cause is still the rvalue tuple in `enqueue` itself; both corrections sit inside `enqueue`'s
  invocation path (`include/ThreadPool.h:57-60`, `:66-76`, `:111-135`) rather than at any call site. Callers: `src/gui/FileSearchJob.cpp:57` is the only
  product call (`enqueue(std::move(fn))`, no arguments) and still compiles; `zene` rebuilt from the
  changed header (exit 0). Siblings of the invocation: the callable's own category
  (lvalue/rvalue-qualified callables) is unchanged, the return type is still the callable's exact result
  type including references (scratch `static_assert(std::is_same_v<decltype(f), std::future<int&>>)`),
  the exception path is unchanged, and the other argument shapes are compiler-checked in round 1
  (`new-p14-335.r1/logs/13-call-shapes-green.log`, exit 0; `14-call-shapes-red.log` shows the shapes that
  were already legal) and again in round 2 with the const cases added
  (`new-p14-335.r2/logs/06-call-shapes-green.log`, exit 0; `07-call-shapes-red.log` fails only on the two
  `const int` -> `int&` sites).
- **No collateral damage.** No project, preset or saved data is involved: this is a compile-time
  contract of a header, and no file format, limit or check was added. Every call shape that compiled
  before still compiles with the identical invocation: the helper's first branch is textually the old
  `std::apply(..., std::move(args))` and is chosen whenever the callable is invocable with rvalues, and
  `14-call-shapes-red.log` (round 1) shows the sibling shapes were already legal before the fix. Round 2's
  one-line correction changes exactly one case: with it reverted, the const shapes
  `const int -> int&` and `const int + unique_ptr` are the only compile failures in
  `07-call-shapes-red.log`, while a const lvalue to by-value, `T&&`, `const&`, a string literal, a
  move-only rvalue, a nullary callable and a `std::future<int&>` result all still compile. Old projects
  are untouched — `ThreadPool` has no serializer and `zene` builds and links unchanged.
- **ALREADY-FIXED / FALSE-POSITIVE code evidence.** Not applicable: the verdict is FIXED, and the RED
  runs above show the defect on this branch.
- **Undo, commands and the audio thread.** No control command was added or changed (the
  ControlCommandsSnapshot canary is untouched: `git diff --name-only` lists only
  `include/ThreadPool.h`, `tests/src/core/ThreadPoolTest.cpp`, `tests/upstream-modifications.txt` and
  this report), no model or song state is touched, so undo depth is unchanged. `enqueue` is called from
  `src/gui/FileSearchJob.cpp:57` only; the diff adds no allocation, lock, wait, I/O, logging or signal to
  any audio-path function, and the branch selection is `if constexpr` (compile time), so nothing new runs
  during rendering.

## Other findings

- The finding's suggested fix ("preserve each argument's intended invocation category") on its own would
  have broken two shapes that compile today — an lvalue passed to a `T&&` parameter and a string literal
  passed to a `const char*` parameter — because it changes the category of arguments the callable already
  accepts as rvalues. That is why the helper asks the callable first and only falls back per argument.
- Not fixed here, out of scope: the header's `enqueue` still holds `m_runMutex` while pushing
  (`include/ThreadPool.h:96-99`), unchanged by this fix.
