FIXED

# Cluster new-p14-287 — Output limits do not limit streamed script output

**Verdict: FIXED** (`src/core/ScriptConsole.cpp`, `include/ScriptConsole.h`).

## 1. The bug is real, and where it is

The finding says `logMessage` emits and streams every message after
`CaptureBuffer::append` has reached its line or character limit. At the branch base
(`8e48d6bd35`) the function was:

```
111: void ScriptEngine::logMessage(const QString& message)
112: {
113:     bool reportCaptureLimit = false;
114:     {
115:         QMutexLocker locker(&m_stateMutex);
116:         reportCaptureLimit = m_logCapture.append(m_logMessages, message);
117:     }
118:     emit logged(message);
119:     // The console is the part a script author sees while debugging: without it
120:     // a print() only lands in the capture buffer above, which nothing renders.
121:     ScriptConsole::streamLine(message);
122:     if (reportCaptureLimit) { ... notice ... }
128: }
```

`append` returns `false` for **two different reasons** — the line was captured, or
the buffer was already full (`src/core/ScriptConsole.cpp:62-65`: `if (m_limitReached)
{ return false; }`). `logMessage` could not tell them apart, so lines
`:118` (`emit logged`) and `:121` (`ScriptConsole::streamLine`, the `qInfo` that
reaches Qt's message handler) ran unconditionally. The retained buffer was capped;
the streamed copy was not.

Measured on the untouched tree (log `test-1-red.log`): a script printing **5000**
short lines put **5002** `lua:` messages through the installed Qt message handler
(5001 from that run — 5000 lines plus the notice — and 1 from a follow-up run),
while the capture buffer held 4096 entries (4095 lines + the notice; line cap
`CaptureLineLimit = 4096`, `src/core/ScriptConsole.cpp:47`). So the 905 lines the
buffer refused were still written to Qt's log — and what that streamed copy holds
is bounded only by the instruction budget, not by the capture limit: a script
allowed 5,000,000 instructions can push tens of thousands of refused lines past
the limit, each one up to the 1 MiB a single `print()` may assemble. That is the
flood the limit exists to stop.

## 2. The fix (at the cause)

`src/core/ScriptConsole.cpp:111-138` now asks the buffer whether it has already
dropped a line, under the same `m_stateMutex` it already takes, and returns before
emitting or streaming when it has:

```
117-120:     // Read before the append: the line that trips the limit is still
             // output, the notice follows it, and nothing after the notice is.
121:         streamMessage = !m_logCapture.limitReached();
122:         reportCaptureLimit = m_logCapture.append(m_logMessages, message);
...
124:     if (!streamMessage) { return; }
```

`include/ScriptConsole.h:60-62` exposes that one bit
(`bool limitReached() const { return m_limitReached; }`); the flag itself is the
existing `m_limitReached` (`include/ScriptConsole.h:70`), set once at the first
dropped line (`src/core/ScriptConsole.cpp:76`) and cleared only by a new run
(`reset()`, `src/core/ScriptConsole.cpp:57`, called from
`ScriptEngine::runOnWorker`).

Behaviour, stated exactly:

* the line that trips the limit is still emitted and streamed, then the notice is
  emitted and streamed once — that is the "stop after the first truncation
  notice" the finding asks for;
* nothing after the notice is emitted or streamed;
* a later run resets the budget and streaming resumes;
* `emit logged` and `streamLine` stop together, so the signal and the Qt log stay
  in step with each other and with the retained buffer.

**Callers and siblings checked.** `logMessage` is the only producer for both
outputs: callers are the Lua `print` (`src/core/ScriptEngine.cpp:289`), `LuaLog`
info/warn/error/write (`src/core/ScriptBindings.cpp:1123-1138`) and the two
"queue full" refusals (`src/core/ScriptBindings.cpp:573`,
`src/core/ScriptDawBindings.cpp:649`) — all script-side or apply-side, all now
stop at the notice like the buffer does. `CaptureBuffer::append` has no other
caller. `ScriptConsole::streamLine` has no caller outside `logMessage`
(`grep` of the tree). The consumer of `logged` (tests only) sees the same
sequence. No persistence, project format, undo step or control command is touched:
`git diff --stat` is 3 product lines in the header, 10 in the `.cpp`.

## 3. The regression test

`tests/src/core/ScriptStabilisationTest.cpp:308`
(`streamedOutputStopsAtTheCaptureLimit`), in the file that owns the console
contract and already carries the `LogCapture` message-handler seam.

It prints 5000 lines, then runs a second script, and asserts:

* premise: the retained buffer ends with
  `ScriptConsole::CaptureBuffer::truncationNotice()` — the limit really was hit;
* the Qt handler saw exactly `captured.size() + 2` `lua:` messages (every retained
  line, the line that tripped the limit, the notice, plus the second run's line) —
  4098 with the fix, 5002 without it;
* the engine's `logged` signal fired the same number of times (counted with a
  `DirectConnection` slot and a `std::atomic<int>`, so the count is exact on the
  emitting worker thread, no event loop, no sleep, no wall clock);
* the truncation notice was streamed exactly once and the last streamed line is
  the second run's, which proves the budget resets.

Determinism: the seam is the product's own `qInstallMessageHandler` path and its
`logged` signal; the numbers are the capture buffer's, reported by the product.
No timers, sleeps, threads of the test's own, or injected clocks.

## 4. Commands and exit codes (this session)

Log folder:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-287.r1/logs`.
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-287`.

RED (test added, product unchanged):

```
cmake --build <wt>/build --target ScriptStabilisationTest -j4 > logs/build-1-red.log 2>&1
  EXIT=0
cd <wt>/build/tests && ctest -R ScriptStabilisation --output-on-failure > logs/test-1-red.log 2>&1
  EXIT=8
  FAIL!  : ScriptStabilisationTest::streamedOutputStopsAtTheCaptureLimit() Compared values are not the same
     Actual   (static_cast<int>(console.size())): 5002
     Expected (expected)                        : 4098
  Totals: 15 passed, 1 failed, 0 skipped
```

GREEN (fix applied), product + every script-family test target rebuilt because
`include/ScriptConsole.h` changed:

```
cmake --build <wt>/build --target zene ScriptDawEffectsTest ScriptBindingsTest
  ScriptCommandBridgeTest ScriptDawBindingTest ScriptDawRemovalUndoTest
  ScriptDawModelRegistrationTest ScriptDawQueueFullTest ScriptDawPairReservationTest
  ScriptDawModelUndoStepTest ScriptEngineTest ScriptImportTest ScriptClockTest
  ScriptMemoryBudgetTest ScriptStabilisationTest -j4 > logs/build-2-green.log 2>&1
  EXIT=0
cd <wt>/build/tests && ctest -R "ScriptStabilisation|ScriptEngine|ScriptBindings|ScriptImport|ScriptMemoryBudget|ScriptClock|ScriptCommandBridge|ScriptDaw" --output-on-failure > logs/test-2-green.log 2>&1
  EXIT=8
  13/15 passed; ScriptStabilisationTest PASSED.
  ScriptEngineTest and ScriptMemoryBudgetTest FAILED for reasons outside this
  change — see "Other findings" and the reversed run below, where both fail
  identically without the product patch.
```

4b — prove the test catches the bug:

```
git diff -- include/ScriptConsole.h src/core/ScriptConsole.cpp > logs/fix.patch
  EXIT=0  (40 lines)
git apply -R logs/fix.patch
  EXIT=0
cmake --build <wt>/build --target ScriptStabilisationTest ScriptEngineTest ScriptMemoryBudgetTest -j4 > logs/build-3-reversed.log 2>&1
  EXIT=0
cd <wt>/build/tests && ctest -R "ScriptStabilisation|ScriptEngine|ScriptMemoryBudget" --output-on-failure > logs/test-3-reversed.log 2>&1
  EXIT=8
  ScriptStabilisationTest: FAIL — 5002 vs 4098 (same numbers as the RED run)
  ScriptEngineTest, ScriptMemoryBudgetTest: FAIL, byte-identical reasons to the
  GREEN family run
git apply logs/fix.patch
  EXIT=0
cmake --build <wt>/build --target ScriptStabilisationTest -j4 > logs/build-4-restored.log 2>&1
  EXIT=0
cd <wt>/build/tests && ctest -R ScriptStabilisation --output-on-failure > logs/test-4-restored.log 2>&1
  EXIT=0  (1/1 passed)
```

Gates:

```
FEATURE_CHECK_LOG_DIR=logs/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > logs/feature-check-1.log 2>&1
  EXIT=0
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
  PASS no-tautology / doc-figures
  PASS complexity   "no new item in your files"
  PASS file-length  "no new item in your files"
  RESULT: PASS
```

## 5. Test matrix

| Path | Proof | Result |
|---|---|---|
| Normal, under the limit | `consoleOutputReachesTheLoggingPath` — 3 lines, each streamed once | PASS (`test-2-green.log`) |
| Exhaustion, line cap | `streamedOutputStopsAtTheCaptureLimit` — 5000 lines printed, 4095 retained + notice, console gets 4097 from that run | PASS with fix, FAIL without (`test-3-reversed.log`) |
| Exhaustion, character cap | `ScriptEngineTest::testLogCaptureIsBoundedPerRun` — two 600000-char lines, one retained + notice; same `m_limitReached` flag, so the same guard applies | PASS |
| Reconfiguration, new run | the new test's second run: `print('streaming resumed')` reaches the console exactly once | PASS |
| Failure path | `failedScriptOutputStopsAtTheFailure` — output before a Lua error still streams | PASS |
| Console disabled | `consoleStreamingIsSwitchable` | PASS |
| Audio thread | `ScriptEngine::audioThreadTick` (`src/core/ScriptEngine.cpp:635-639`) is the only audio-thread entry: two relaxed atomic reads, no `logMessage`. The change adds one `bool` read and one branch on the script/apply-side path, under the mutex that was already there. | read |
| Platforms | plain C++20 `bool` accessor and one early return: no Qt-6-only API, no `windows.h`, no `std::filesystem`. Same code compiles for Qt 5.15 / MSVC. | by inspection |

## 6. Self-check

**"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
Reverted (`git apply -R logs/fix.patch`, EXIT=0), rebuilt (`build-3-reversed.log`,
EXIT=0), ran (`test-3-reversed.log`): **EXIT=8**, `streamedOutputStopsAtTheCaptureLimit`
fails with `Actual 5002`, `Expected 4098`. Restored (`git apply logs/fix.patch`,
EXIT=0), rebuilt (`build-4-restored.log`, EXIT=0), ran (`test-4-restored.log`):
**EXIT=0**, 1/1 passed. The RED-first run before any product edit is
`test-1-red.log`, EXIT=8, same numbers.

**"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."**
Seams: the real `qInstallMessageHandler` capture (`LogCapture`, already in the
file) and the engine's `logged` signal on a `Qt::DirectConnection` with a
`std::atomic<int>` counter. Both are driven by the product's own synchronisation:
`runString()` blocks until the run finishes, so every emission happened before
the assertions. No clock, no sleep, no timeout, no thread hand-off of the test's
own, no injected timestamp. The expected count is derived from the product's own
buffer (`captured.size() + 2`), not from a hard-coded 4096, so it adapts if the
line cap is ever changed — and the premise assertion (`buffer ends with the
notice`) fails loudly if 5000 lines stop being enough to reach the limit.

**"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."**
Cause: `logMessage` could not distinguish "captured" from "already limited"
(`src/core/ScriptConsole.cpp:116` at base, `append`'s early `return false` at
`:62-65`). Callers of `logMessage`: Lua `print`
(`src/core/ScriptEngine.cpp:289`), `LuaLog::info/warn/error/write`
(`src/core/ScriptBindings.cpp:1123-1138`), the two queue-full refusals
(`src/core/ScriptBindings.cpp:573`, `src/core/ScriptDawBindings.cpp:649`) — all
now stop at the notice, which is what the capture buffer already did, so the two
outputs agree instead of diverging. Siblings checked: `CaptureBuffer::append`
(only caller is `logMessage`), `CaptureBuffer::reset` (clears the flag, so a new
run streams again — tested), `ScriptConsole::streamLine` (no caller outside
`logMessage`), the `logged` signal (only tests connect to it). The header change
is an inline accessor with no layout change; every target that includes
`ScriptConsole.h` was rebuilt (`zene` plus the 14 script-family test targets,
`build-2-green.log` EXIT=0).

**"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."**
Nothing on the persistence path is touched: no `Song`, `DataFile`, project,
undo or control-command file is in the diff. No new limit is introduced — the
existing capture limit is only *applied* to the second output that was ignoring
it. Output before the limit is unchanged, and the line that trips the limit is
still shown: a caller under the limit (the normal debugging case) sees exactly
what it saw before, which the existing `consoleOutputReachesTheLoggingPath`,
`failedScriptOutputStopsAtTheFailure` and `consoleStreamingIsSwitchable` slots
confirm on this build. `ScriptEngineTest::testLogCaptureIsBoundedPerRun` still
passes, so the retained buffer's contents and reset behaviour are unchanged.

**"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."**
Not applicable — verdict FIXED; the pre-fix code is quoted in §1 from
`git show 8e48d6bd35:src/core/ScriptConsole.cpp` lines 111-128.

## Other findings (not fixed here)

1. **`ScriptEngineTest::testInstrumentParameterReadWrite` fails in this build tree**
   (`test-2-green.log`): `The plugin "tripleoscillator" wasn't found or could not be
   loaded! Reason: "Plugin not found."`, then `instrument->displayName()` is `dummy`.
   `build/plugins/TripleOscillator/` contains only its CMake scaffolding — the plugin
   binary was never built in this tree (the tree was configured and `zene` built).
   Not caused by this change: it fails identically with the product patch reverted
   (`test-3-reversed.log`).
2. **`ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion`
   fails in this environment** (`test-2-green.log`): `realloc(nullptr, SIZE_MAX)` is
   expected to return null (`tests/src/core/ScriptMemoryBudgetTest.cpp:265`) and does
   not on this host. Untouched by this change and identical in the reversed run
   (`test-3-reversed.log`).
3. `docs/LUA-API-STABILISATION.md` §4 item 7 still describes the console as
   streaming every `print()`/`lmms.log()` line unconditionally. True up to the
   capture limit; left alone here to keep the diff to the bug.
