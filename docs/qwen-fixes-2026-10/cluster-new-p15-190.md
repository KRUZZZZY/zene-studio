FALSE-POSITIVE

## The finding

Luna's patrol, BUG 10 (`src/core/ScriptEngine.cpp:421` historically):

> The apply pump drains commands on the `runOnWorker()` caller thread; there is no dispatch
> or assertion ensuring that caller owns the engine objects.
> When: If a script is started from a JSON-RPC or other worker thread, a read-triggered flush
> or automatic apply mutates track and model objects from that thread.
> Fix: Marshal command application to the engine's owning thread and wait for the result there.

## What the code actually does (read this session)

The pump applies on the calling thread **because the calling thread is the apply side**, and
the one surface that accepts foreign threads - the JSON-RPC control socket - marshals the
command onto the UI thread *before* any script starts. No product path calls the script API
from a thread that does not own engine state.

1. **The pump is the designed handshake and the caller is the apply side.**
   - `src/core/ScriptEngine.cpp:395-400`: only a caller that *is* the worker thread runs
     inline (no pump). Every other caller enters the pump.
   - `src/core/ScriptEngine.cpp:418-429`: "The apply side owns engine state. While the script
     runs, serve its flushCommandsForRead() requests here instead of letting the worker
     mutate the engine". `applyCommands()` is called at `:426` on that caller.
   - `src/core/ScriptEngine.cpp:433-436`: the automatic apply after the run runs on the same
     caller (`processCommands()`).
   - `src/core/ScriptEngine.cpp:736-753` (`flushCommandsForRead`): "Off the worker (or in the
     re-entrant inline case, where no pump exists) the caller is the apply side and may apply
     directly."
   - `include/ScriptEngine.h:287-291` documents the model: the queue "is applied at a safe
     point by processCommands()"; `:523-528` names the state "Apply-side pump ... on the
     apply-side thread".
   - `include/ScriptClock.h:14-17` states the product contract for the live-coding path:
     "each fire runs through ScriptEngine::runString ... on the worker thread, **with the
     engine apply side pumped on the calling (control) thread**".

2. **The dispatch the finding says is missing exists at the surface that admits foreign
   threads.** A JSON-RPC line never reaches a handler on the socket thread:
   - `src/core/ControlServer.cpp:565`: every wire line becomes `m_registry->invoke(...)`.
   - `src/core/ControlRegistry.cpp:274`: every command handler is wrapped in
     `runOnUiThread(...)`; `:219-230` runs inline only when the caller *is* the application
     thread and otherwise marshals there with `Qt::BlockingQueuedConnection`.
   - `include/ScriptClock.h:148-150` states the same guarantee from the consumer side: "the
     command handlers ... (the registry guarantees handlers run on the UI thread)".
   So a `script.run` issued from a socket/accept thread runs its handler - and therefore
   `runOnWorker()` and its pump - on the UI thread, not on the thread that issued it.

3. **Every product caller of the script API is that control thread** (complete list, checked
   with fff over `src/`; no Lua binding calls `runFile`/`runString` - the bindings only
   `enqueue()` commands and `flushCommandsForRead()`):
   - `src/core/ControlCommandsScript.cpp:224` (`runFile`) and `:230` (`runString`), inside the
     `script.run` handler registered at `:443`; its own description says "the engine apply
     side pumped on the UI thread" (`:448`). Reached through (2).
   - `src/gui/MainWindow.cpp:378-382`: the Project > Run Script menu item and its Ctrl+Shift+R
     shortcut send the same `script.run` command; the comment there is "engine mutations are
     applied on this (GUI) thread when the run finishes".
   - `src/core/main.cpp:1667`: the `--run-script` CLI action, on the main thread before the
     event loop.
   - `src/core/ScriptClock.cpp:386` (fire) with the `QTimer` created on the control thread at
     `:247-260`.
   A script cannot start a script either: `m_running` (`src/core/ScriptEngine.cpp:379-386`)
   refuses a nested run as `Busy` before any thread choice is made.

4. **The invariant is already guarded by tests in this tree, and they pass** (logs below):
   `tests/src/core/ScriptEngineTest.cpp:593-610` (`testApplyRunsOnApplySideThread`: the apply
   runs on the caller and never on the worker) and
   `tests/src/core/ScriptStabilisationTest.cpp:303-368`
   (`luaErrorIsSurvivedAndTheEngineStaysUsable`: the same contract holds after three failure
   paths, `:366`).

## Runtime probe of the finding's own scenario (temporary, reverted)

Code reading alone could miss a second entry point, so I drove the exact scenario the finding
describes through the real entry point a foreign thread uses. A temporary slot
(`ControlAutomationScriptTest::probeForeignThreadRunAppliesOnControlThread`, added to
`tests/src/core/ControlAutomationScriptTest.cpp` + `...Parts2.h`) issued
`ControlRegistry::instance()->invoke("script.run", {path: data/scripts/create-pattern.lua})`
from a `std::thread`, kept the control thread's event loop running
(`QCoreApplication::processEvents`), then compared `ScriptEngine::lastApplyThread()` with the
control thread.

Result (`test-4-probe-alone.log`, run alone, exit 0):

```
QINFO  : ...::probeForeignThreadRunAppliesOnControlThread() probe: issued from thread 0x 0x7fa2980013f0 applied on "Qt mainThread" current "Qt mainThread"
PASS   : ControlAutomationScriptTest::probeForeignThreadRunAppliesOnControlThread()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 560ms
```

The issuing thread was a foreign one; the engine state was mutated on the control thread. The
probe files were then restored byte-for-byte from a backup: `git status --porcelain` and
`git diff` are both empty afterwards (checked), and the test binary was rebuilt from the
restored source (`build-4-reverted.log`, exit 0).

## Why the suggested fix is not applied

- There is no call to fix: the marshalling it asks for already happens one layer up, at the
  only place a foreign thread can enter (`ControlRegistry::runOnUiThread`). Adding a second
  handshake inside `runOnWorker()` would change no observable behaviour on any product path
  and could not be covered by a regression test that fails now.
- Waiting for the owning thread inside the pump is also the wrong direction for a script run
  that is dispatched *from* a thread the UI thread is blocked on: the registry's
  `BlockingQueuedConnection` is exactly what keeps that free of deadlock. The current design
  (caller applies, worker waits on `m_applyDone`) is the deadlock-free one.
- The re-entrant worker branch (`:395-400`) applies inline only for a call that arrives on the
  worker itself. Nothing in the product or in Lua calls `runFile`/`runString` there, and the
  `m_running` CAS refuses a nested run anyway.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-190.r1/logs`.

| # | Command | Log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target ScriptEngineTest ScriptStabilisationTest -j4` | build-1.log | 0 |
| 2 | `cd build/tests && ctest -R '^ScriptEngineTest$\|^ScriptStabilisationTest$' --output-on-failure` | test-1.log | 8 - only `testInstrumentParameterReadWrite` failed: `tripleoscillator` module not built in this tree yet ("Plugin not found", `ScriptEngineTest.cpp:645`); unrelated and pre-existing |
| 3 | `cmake --build build --target ControlAutomationScriptTest tripleoscillator -j4` | build-2-probe.log | 0 |
| 4 | `cd build/tests && ctest -R '^ControlAutomationScriptTest$' --output-on-failure` (first probe attempt) | test-2-probe.log | 8 - SEGFAULT in the probe's own `qInfo` line, which printed a `QThread*` after `join()` had destroyed the thread object. My probe's bug, not the product's |
| 5 | `cmake --build build --target ControlAutomationScriptTest -j4` (probe fixed) | build-3-probe.log | 0 |
| 6 | `cd build/tests && ctest -R '^ControlAutomationScriptTest$' --output-on-failure` | test-3-probe.log | 8 - the probe PASSED; the later slot `scriptRunRecordsAnHonestTransaction` then saw the project the probe had changed and reported `reversible: true` instead of `false` (state left by the probe, see Other findings) |
| 7 | `cd build/tests && ./ControlAutomationScriptTest probeForeignThreadRunAppliesOnControlThread` | test-4-probe-alone.log | 0 |
| 8 | restore the two probe files from backup, then `git status --short` / `git diff` | (this report) | both empty |
| 9 | `cmake --build build --target ControlAutomationScriptTest -j4` (reverted source) | build-4-reverted.log | 0 |
| 10 | `cd build/tests && ctest -R '^ScriptEngineTest$\|^ScriptStabilisationTest$\|^ControlAutomationScriptTest$' --output-on-failure` | test-5-family.log | 0 - `100% tests passed out of 3` |
| 11 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gate-1-feature_check.log | 0 - `RESULT: PASS`, all 8 rows PASS |
| 12 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check-submit2 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-190` | submit-2.log | 0 - `RESULT: PASS - submit`, no FAIL (`submit-1.log` was the same check before the Self-check rewrite: PASS, exit 0) |

## Registration and gates

No product file, test file or header is changed by this report; the only file added is this
record. Source-file registration lists (`tests/fork-sources.txt`,
`tests/upstream-modifications.txt`) cover `src/`, `include/`, `plugins/`, `tests/`, `tools/`
and `modules/` sources - this markdown record is outside their scan and needs no row, and the
fork-sources gate is run below to show it.

Gate output (feature_check.py, `gate-1-feature_check.log`, unpiped EXIT=0):

```
feature-check kads-new-p15-190 (base 8e48d6bd3, 1 changed files; logs in .../new-p15-190.r1/logs/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Self-check

The five ASK items `submit_check.py` prints for this unit are answered first (runs:
`submit-1.log` and `submit-2.log`, both `RESULT: PASS - submit`, EXIT=0, no FAIL); the
remaining checks follow.

**ASK 1 - "The regression test FAILS with your product change reverted and PASSES with it
(exit codes)."**
There is no product change, so no regression test and no `red_exit`/`green_exit` is claimed
in `proof.json`. The verdict is FALSE-POSITIVE: the code path the finding describes cannot be
reached by a product caller, so there is nothing to make fail first. What was run instead is
the finding's own scenario, driven through the entry point a foreign thread uses: the
temporary probe issued `script.run` from a `std::thread` and the engine applied on
`"Qt mainThread"` (test-4-probe-alone.log, exit 0). The probe was then reverted - `git
status --porcelain` and `git diff` both empty, the test binary rebuilt from the restored
source (build-4-reverted.log, exit 0) - and the tree's own guards of the same invariant pass
(test-5-family.log, exit 0, `100% tests passed out of 3`).

**ASK 2 - "The test is deterministic: no wall-clock timing, sleeps or races (name the seam
or injected values it uses)."**
The probe decided nothing with time: it started the caller thread, then looped
`QCoreApplication::processEvents(...)` while an `std::atomic<bool> finished` was false, joined
the thread, and compared `ScriptEngine::lastApplyThread()` with `QThread::currentThread()`.
The thread identities are the seam; no sleep and no timeout chooses the outcome (the
`processEvents` timeout only yields the loop). The guards it leans on
(`ScriptEngineTest::testApplyRunsOnApplySideThread`,
`ScriptStabilisationTest::luaErrorIsSurvivedAndTheEngineStaysUsable`) are identity comparisons
for the same reason. Local TSan does not run on this box, so the race argument is the design
one written above, not a TSan report.

**ASK 3 - "The fix is at the cause and complete: every caller and sibling of what you changed
was checked and stays consistent."**
Nothing is changed, and the call graph was walked completely before the verdict: every caller
of `runFile`/`runString` in `src/` - `ControlCommandsScript.cpp:224`, `:230`;
`main.cpp:1667`; `ScriptClock.cpp:386` - and each one is on the control/main thread (points 2
and 3 above). The siblings of the pump were checked as well: `processCommands()`
(`ScriptEngine.cpp:453-465`), `flushCommandsForRead()` (`:734-753`, which never applies on the
worker), the post-run auto-apply (`:433-436`), the nested-run refusal (`:379-386`) and the
read-only `audioThreadTick()` used by the audio thread; and the layer above, the socket
(`ControlServer.cpp:565`) and the registry (`ControlRegistry.cpp:219-230`, `:274`). No Lua
binding calls `runFile`/`runString` (they only `enqueue`/flush).

**ASK 4 - "No collateral damage: old projects and saved data still load as before, and any
limit or check you added does not hit other callers that legitimately exceed it."**
No product, data, schema, limit or check was touched: the commit adds this report and nothing
else (`git show --stat` = 1 file, 215 insertions in the first commit; the Self-check rewrite is
a second documentation-only commit).

**ASK 5 - "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
intended contract that shows it."**
`src/core/ControlRegistry.cpp:219-230` and `:274` (every command, hence every script start,
is marshalled to the UI thread); `src/core/ControlServer.cpp:565` (every wire line goes
through the registry); `src/core/ScriptEngine.cpp:418-429` and `:736-753` (the pump applies on
the caller because the caller is the apply side); `include/ScriptClock.h:14-17` and `:148-150`
(the product states that contract: "the engine apply side pumped on the calling (control)
thread", "the registry guarantees handlers run on the UI thread");
`src/gui/MainWindow.cpp:378-382` (the menu/shortcut path states the same).

**Additional checks**

**Each new test FAILS with your product change reverted, then PASSES restored.**
Covered by ASK 1: no new test is claimed; the probe is described above and its log is in
`proof.json`.

**Every acceptance criterion is proven by a test you ran yourself.**
The finding carries no acceptance criteria. The criterion it implies - "a script started from
a worker thread must not mutate engine state there" - is proven by the probe above (applied on
`"Qt mainThread"`, issued from `0x7fa2980013f0`) and by
`ScriptEngineTest::testApplyRunsOnApplySideThread` (`ScriptEngineTest.cpp:593-610`) and
`ScriptStabilisationTest::luaErrorIsSurvivedAndTheEngineStaysUsable`
(`ScriptStabilisationTest.cpp:303-368`), both PASS in test-5-family.log (exit 0).

**ASK - Each edit is ONE undo step, and new/changed commands have an honest reversibility class.**
No edit and no command is added or changed; undo state is untouched.

**ASK - Nothing you added runs on the audio thread and allocates, frees, locks, waits, does I/O or emits a signal.**
Nothing was added on any thread. The audio thread's only script-engine entry,
`ScriptEngine::audioThreadTick()`, is untouched.

**ASK - Old projects still load and render as before; new data round-trips.**
No product, serialization or schema change; the diff is this report only.

**ASK - Completeness: walk each acceptance criterion through the REAL user path and the agent path.**
User path: Project > Run Script / Ctrl+Shift+R (`src/gui/MainWindow.cpp:381-382`) sends
`script.run`; the handler runs on the GUI thread through the registry, so the pump applies
there (`src/gui/MainWindow.cpp:378-380` states exactly that). Agent path: a control-socket
line (`ControlServer.cpp:565`) -> `ControlRegistry::dispatch` ->
`runOnUiThread` (`ControlRegistry.cpp:219-230`, `:274`) -> `script.run`
(`ControlCommandsScript.cpp:224/230`) -> `runOnWorker` on the UI thread. The probe drives the
agent path's entry point from a foreign thread and shows the apply landing on
`"Qt mainThread"`. Edge cases checked: the live-coding timer (`ScriptClock.cpp:247-260`,
`:386`) and the CLI `--run-script` (`main.cpp:1667`) are both on the control/main thread, and
a nested run is refused as `Busy` (`ScriptEngine.cpp:379-386`).

**ASK - The GUI test drives the visible control and checks the SAME registered command ran.**
No GUI file is changed, so no GUI test is claimed. The GUI entry point is covered by the code
reference `src/gui/MainWindow.cpp:381-382`, which registers the menu item/shortcut against the
same `script.run` command the probe drove.

**ASK - Qt 5.15 / MSVC / macOS portability.**
No code change, nothing to port.

**ASK - Sibling commands in the command files you changed.**
None: no `ControlCommands*`, `ControlRegistry` or `ControlReversibilityTable` file is changed.

## Other findings

- **Test isolation in `ControlAutomationScriptTest`:** `scriptRunRecordsAnHonestTransaction`
  expects `script.run` to report `reversible: false`, which is true only while the project is
  still empty: after a previous slot created a track/clip (my probe, or any future slot that
  edits the song), the pre-run snapshot succeeds and the same command honestly reports
  `reversible: true`. Reproduced in test-3-probe.log (exit 8). Not touched here (outside this
  finding's scope); a future unit could pin the transaction's expectation to the project state
  it depends on.
- **Not a race, by design, for the record:** while the pump runs, the control thread processes
  no other events, so no other engine edit can interleave with the applied commands; the
  worker parks on `m_applyDone` until the apply side finishes, so reads and mutations are
  serialized (the same argument recorded for cluster new-p12-228).
