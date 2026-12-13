FALSE-POSITIVE

# Cluster new-p23-54 — runOnUiThread() "ignores whether invokeMethod() actually queued the call"

## Decision

`ControlRegistry::runOnUiThread()` does discard the `bool` at `src/core/ControlRegistry.cpp:228`, but the
outcome the finding describes cannot occur here, and the typed failure it asks for is already the value the
function returns.

**(a) The seed is the typed failure the finding asks for, and only survives when the functor did not run.**
`src/core/ControlRegistry.cpp:219-230` is the whole function:

```
   221  QCoreApplication* app = QCoreApplication::instance();
   222  if (app == nullptr || QThread::currentThread() == app->thread())
   223  {
   224      return fn();
   225  }
   226
   227  ControlResult out = ControlResult::failure(ControlErrorKind::Busy, QStringLiteral("the UI thread did not run the command"));
   228  QMetaObject::invokeMethod(app, [&fn, &out]() { out = fn(); }, Qt::BlockingQueuedConnection);
   229  return out;
```

`out` is initialised **before** the call with the typed, explained failure for exactly the "not run" case
(`ControlResult::failure` sets `ok = false`, the kind and the message, `:96-103`). The queued lambda then
overwrites it with the handler's own result (`out = fn()`, `:228`), and `dispatch` returns that value to the
client verbatim (`:274`). So the two cases the finding says are indistinguishable are *different values*:
a reply that says `busy` + "the UI thread did not run the command" is produced only when the functor never
ran (that string occurs nowhere else in the repository — fff `grep`, one hit: `src/core/ControlRegistry.cpp:227`),
while a handler that ran and failed writes its own kind and message into `out` (a `refused`/`invalid_args`/
`busy`-with-its-own-text reply from `runHandler`, or the exception frame's result at `:282-296`). The lambda
is a catch-all (`:282-296`), so `fn()` cannot unwind past the assignment.

**(b) On this path `invokeMethod` has no reachable `false`, and a busy/absent event loop is not one.**
The functor overload returns false only for a null receiver; the only other `false`-shaped outcome is the
same-thread blocking case, which does not fail at all here — it blocks. Measured on this box with Qt 6.12.0
(`logs/probe-invoke-3.log`, four modes, one process each):

| Mode | Situation | Result |
|---|---|---|
| `null` | null receiver, blocking | returned **false** (exit 0) — excluded by the `app == nullptr` test at `:222` |
| `cross` | worker → app object, loop running | returned **true**, functor ran on the app thread (exit 0) |
| `busy` | worker → app object, **no event loop running yet** (the finding's "when") | worker blocked, then the call returned **true** and ran on the app thread (exit 0) — it waits, it does not fail |
| `same` | blocking call from the receiver's own thread | **never returned**; the process was still blocked when the 20 s cap expired (timeout exit 124) — excluded by the thread test at `:222` |

That matches the documented contract: for this overload `invokeMethod` "returns true if the function could be
invoked", and `Qt::BlockingQueuedConnection` delivers like a queued call "except that the current thread will
block until the event is delivered" (Qt 6 docs, `qmetaobject.html`, `invokeMethod` — read this session with the
Qt documentation tool). An event loop that is not accepting queued calls therefore delays the call; it cannot
make `invokeMethod` return false.

**(c) There is nothing a "check the bool" fix could return that the code does not already return.**
The error vocabulary is closed and on the wire (`include/ControlRegistry.h:48-64`): `busy` is the kind for
"could not be carried out now", and the message already names the exact condition. Adding a check at `:228`
would at most reword the message for a branch that cannot be taken — an untestable change (no seam can make a
non-null receiver in another thread fail), which is why this report claims no RED/GREEN.

The seeded result is not a later repair, either: `git log -S 'the UI thread did not run the command'` returns
only `795c207ea6 feat(control): one command registry + opt-in JSON-RPC control socket`, the commit that added
the function. The code has never had a different behaviour here, so the verdict is FALSE-POSITIVE, not
ALREADY-FIXED.

## Verification

| Check | Exact command | Result |
|---|---|---|
| Qt behaviour probe (build) | `g++ -std=c++20 -fPIC -o $TMPDIR/qinvoke-probe $TMPDIR/qinvoke-probe.cpp $(pkg-config --cflags --libs Qt6Core)` | **BUILD_EXIT=0** (`logs/probe-invoke-3.log`) |
| Qt behaviour probe (run) | `timeout 30 $TMPDIR/qinvoke-probe null` / `cross` / `busy`; `timeout 20 $TMPDIR/qinvoke-probe same` | **MODE_null_EXIT=0, MODE_cross_EXIT=0, MODE_busy_EXIT=0, MODE_same_EXIT=124** (blocked; that is the case `:222` removes) — `logs/probe-invoke-3.log` |
| Registry family builds | `cmake --build build --target ControlRegistryTest ControlRegistryDisplayTest ControlRegistryNestingTest ControlRegistryObserverTest -j4` | **EXIT=0** (`logs/build-1.log`) |
| Registry family tests | `ctest -R ControlRegistry --output-on-failure` (run from `build/tests`) | **EXIT=0**, 4/4 passed (`logs/test-1.log`) |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **EXIT=0**, `RESULT: PASS` (`logs/feature-check-1.log`) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-54` | **EXIT=0**, `RESULT: PASS - submit` — no FAIL item, five ASK items answered in the Self-check below (`logs/submit-check-2.log`; the pre-amend run of the same command, `logs/submit-check-1.log`, was also EXIT=0 PASS) |
| Regression RED/GREEN and step 4b | Not applicable: FALSE-POSITIVE, no product fix and no product file changed. Steps 3, 4, 4b are the fix path (procedure step 2 sends a not-real finding to step 6). | No RED or GREEN result is claimed. |

Feature-gate table (`logs/feature-check-1.log`, exit 0):

| Gate | Result |
|---|---|
| fork-sources | PASS (exit 0) |
| all-sources-reproduce | PASS (exit 0) |
| no-upstream-regression | PASS (exit 0) |
| check-namespace | PASS (exit 0) |
| no-tautology | PASS (exit 0) |
| doc-figures | PASS (exit 0) |
| complexity | PASS (no new item in your files) |
| file-length | PASS (no new item in your files) |

## Self-check

- **Regression test FAILS with the product change reverted, PASSES with it (exit codes).** Not applicable; the
  verdict is FALSE-POSITIVE and no product file changed, so there is nothing to revert. The evidence is the
  code and the measured contract instead: `src/core/ControlRegistry.cpp:219-229` plus the four probe runs in
  `logs/probe-invoke-3.log` (exit 0 / 0 / 0 / 124).
- **The test is deterministic (no wall-clock timing, sleeps or races).** No test was added, so no timing enters
  the repository. The probe is diagnostic, not a test: its `busy` mode uses `QThread::msleep(300)` only to widen
  an ordering that is guaranteed anyway (the worker cannot finish before the app loop starts, because it is
  blocked in `invokeMethod`), and its `same` mode reports "still blocked" at a cap rather than a failure.
- **The fix is at the cause and complete: every caller and sibling checked.** There is no fix. The function has
  one caller, `dispatch` (`src/core/ControlRegistry.cpp:274`), which returns its value unchanged; the marshalled
  lambda is the catch-all at `:282-296`. Siblings that hand a call to another thread: `ControlServerWin32.cpp:644`
  checks its queued post (`:666`), while `ControlEventHub.cpp:168`, `ControlServerEvents.cpp:61`,
  `TaskCenter.cpp:82`, `RenderQueue.cpp:431/478` and `StemJobManager.cpp:426-477` fire queued notifications
  without checking — none of those can turn a *command* into a wrong success or an unexplained failure.
- **No collateral damage: old projects and saved data load as before; no limit or check that other callers must
  exceed.** No production or serialisation code changed (diff is this report only). The area's own tests are
  green on this branch: `ctest -R ControlRegistry` exit 0, 4/4.
- **If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.** Code:
  `src/core/ControlRegistry.cpp:227` seeds `Busy` + "the UI thread did not run the command" *before* the call and
  `:228` overwrites it with the handler's result; the string is produced nowhere else in the repository (fff
  `grep`, one hit). Contract: Qt 6 `invokeMethod` on the functor overload returns true when the function could be
  invoked and `BlockingQueuedConnection` blocks until delivery (`qmetaobject.html`), measured here as `null` →
  false, `cross`/`busy` → true, `same` → blocked (exit 124). Closed error vocabulary: `include/ControlRegistry.h:48-64`.

## Other findings

- `runOnUiThread()` has no deadline: a UI thread that is wedged, or an app loop that has stopped, leaves a
  non-UI caller blocked in `invokeMethod` indefinitely (visible in the `same` mode of the probe, exit 124, and
  the wait in `busy` mode). That is a latent hang, a different finding from this one; closing it needs a timed
  hand-off plus a typed failure, which is a design change, not a `bool` check.
- The fire-and-forget `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` calls listed in the self-check
  also ignore the return value. With a non-null receiver the functor overload has no reachable `false`, so
  they drop nothing; `ControlEventHub.cpp:168` passes `QCoreApplication::instance()` and can legitimately get
  `false` before the app object exists, but the call is a notification by design.
