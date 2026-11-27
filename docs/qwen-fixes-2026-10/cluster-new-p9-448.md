FALSE-POSITIVE

# Cluster new-p9-448 — "Scale and keymap pointers are unsafe across concurrent tuning commands"

The finding says `SessionTuning::m_scale`, `m_keymap` and `m_masterEnabled` race
because two tuning commands (a scale load and a keymap load, or a master toggle and a
master query) can run at the same time. They cannot. Every caller that touches those
fields runs on the one UI thread. The control registry sends every command handler to
that thread and waits for it there; the Microtuner dialog is a QWidget on that thread;
undo/redo closures run from `control.undo` (a command) or Ctrl+Z (the GUI). The audio
thread reads none of these fields. So no two control-side accesses can overlap, the
shared_ptr that `loadScaleFile` dereferences cannot be swapped in the middle of
`buildTable`, and the flag cannot be read while it is being written. Nothing was
changed in product code.

## Evidence (this branch, read this session)

**Commands always run on the UI thread.**
- `include/ControlRegistry.h:108`: "The single command registry (SPEC A11). Handlers always run on the UI thread."
- `src/core/ControlRegistry.cpp:219-229` `runOnUiThread()`: if the caller is not the
  `QCoreApplication` thread, it runs `fn` through
  `QMetaObject::invokeMethod(app, ..., Qt::BlockingQueuedConnection)`. If the caller is
  that thread (or there is no app object), it runs `fn` right there. Either way only one thread runs handlers.
- `src/core/ControlRegistry.cpp:271-274` `dispatch()`: every command handler goes through
  `runOnUiThread(...)` with no exceptions. Both the socket path (`invoke`, :238) and the
  in-process path go through `dispatch`. On Windows the server uses one thread per client
  (`src/core/ControlServerSocket.cpp:473`), and those threads still reach handlers only through this marshal.
- The direct `command->handler(...)` calls in `src/core/ControlCommandsNoteAcross.cpp:130`,
  `ControlCommandsRecordTools.cpp:69` and `ControlCommandsSessionPerform.cpp:267` sit
  inside other handlers, so they are already on the UI thread. None of them is an `mts.*` verb.

**Every writer and control-side reader of the three fields goes through that path or the GUI.**
- Command callers: `src/core/ControlCommandsMts.cpp:94-104` (`fullState`: `scale()`,
  `keymap()`, `mtsEspJson()`), `:137-151` (undo/redo closures: `setState`, `setBuiltFrom`),
  `:192` (`loadScaleFile`), `:227` (`loadKeymapFile`), `:277`/`:296` (`setNoteFrequency`),
  `:318-339` (`masterSet`: `mtsMasterEnabled()`, `setMtsMaster()`, and its undo closures).
  All of these are registered `mts.*` handlers, so `dispatch` runs them on the UI thread.
- GUI callers: `src/gui/MicrotunerConfig.cpp:447` (`feedScale`) and `:493` (`feedKeymap`)
  are in the dialog's applyScale/applyKeymap. QWidgets run only on the GUI thread.
- I searched every caller of `loadScaleFile`, `loadKeymapFile`, `setMtsMaster`,
  `mtsMasterEnabled`, `feedScale`, `feedKeymap`, `setBuiltFrom`, `mtsEspJson`,
  `setNoteFrequency`, `publishToMtsEsp` and `commit(next` under `src/` (fff multi_grep). The search
  found only the sites above plus the definitions in `src/core/SessionTuning*.cpp`.
  `publishToMtsEsp` (which reads `m_masterEnabled` and `m_source`) is private and is called only from
  `commit()` (`src/core/SessionTuning.cpp:295`) and `setMtsMaster()` (`src/core/SessionTuningMtsEsp.cpp:106`).

**The audio thread never reads these fields.**
- `src/core/NotePlayHandle.cpp:680-684` calls only `isActive()` and `noteToFreq()`. Both are
  header-inline readers of the three-slot table ring (`include/SessionTuning.h:102-124`) and
  never touch `m_scale`, `m_keymap`, `m_source` or `m_masterEnabled`.
- `include/SessionTuning.h:24-30` states the design: "the audio thread only ever calls
  isActive() and noteToFreq() ... Every writer runs on the control/UI thread."

**The supposed bad interleavings cannot happen.**
- `loadScaleFile` reads `*m_keymap` at `src/core/SessionTuningScala.cpp:404` and assigns
  `m_scale` at :409. `loadKeymapFile` reads `m_scale` at :453 and assigns `m_keymap` at :458.
  `feedScale`/`feedKeymap` do the same at `src/core/SessionTuning.cpp:404-408` and `:420-426`.
  Each of these is one synchronous call on the UI thread. `buildTable` (`SessionTuning.cpp:197`)
  is pure arithmetic and does not spin an event loop, so a second command cannot run inside it and
  replace `m_keymap` partway through.
- `setMtsMaster` (`SessionTuningMtsEsp.cpp:89-112`) and `mtsEspJson`/`mtsMasterEnabled`
  (`:114-123`, `include/SessionTuning.h:205`) run only from `mts.*` handlers, which are serialised as above.

**Why commit() has a mutex anyway.** `m_writeMutex` (cluster 5313, `src/core/SessionTuning.cpp:248-296`, lock at :256)
protects how the writer claims and publishes ring slots while the audio thread reads them
lock-free. It is the writer-versus-reader protocol, not evidence that two control
threads write at once (`docs/qwen-fixes-2026-10/cluster-5313.md`). The finding takes it as
evidence that control-side writers run concurrently. They do not.

Note that I did not run TSan; it does not work on this machine. This verdict comes from reading the
threading design and the callers listed above.

## Commands and EXIT codes

No product code changed, so there was no build, regression test or 4b proof. The gate runs:

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-448 > .../logs/01-feature-check.log 2>&1; echo EXIT=$?` | 0 | `01-feature-check.log` |
| 2 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-448 new-p9-448 > .../logs/02-submit-check.log 2>&1; echo EXIT=$?` | 0 (`RESULT: PASS - submit`; every mechanical item PASS) | `02-submit-check.log` |

Feature-check table (copied from `01-feature-check.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS,
complexity PASS (no new item in your files), file-length PASS (no new item in your files); `RESULT: PASS`.

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-448.r1/logs/`.

## Self-check

- **Does the regression test fail without the fix and pass with it?** Not applicable. The verdict is
  FALSE-POSITIVE and no product code changed, so there is no fix to revert (no `fix.patch`, no 4b run).
- **Is the test deterministic?** Not applicable; no test was added. A test cannot show this race because
  the contract rules out two control threads. A test that wrote from two threads would be exercising a
  caller that does not exist in the product.
- **Is the fix at the cause and complete, with every caller and sibling checked?** There is no fix. I did
  check every caller of the control-side API (the Evidence section lists them). All of them are `mts.*`
  handlers, which run on the UI thread through `ControlRegistry::dispatch` (`src/core/ControlRegistry.cpp:271-274`),
  or the Microtuner dialog on the GUI thread (`src/gui/MicrotunerConfig.cpp:447,493`).
- **Any collateral damage to old projects or saved data?** None. The diff is this report only, so loading and
  saving are unchanged.
- **For an ALREADY-FIXED or FALSE-POSITIVE verdict, which code or contract shows it?** The contract is that
  handlers always run on the UI thread (`include/ControlRegistry.h:108`, enforced at
  `src/core/ControlRegistry.cpp:219-229,271-274`), and that the audio thread reads only the table ring
  (`include/SessionTuning.h:24-30,102-124`; `src/core/NotePlayHandle.cpp:680-684`). The fields the finding
  names are touched only at `src/core/SessionTuning.cpp:399-433`, `src/core/SessionTuningScala.cpp:404-462` and
  `src/core/SessionTuningMtsEsp.cpp:89-127`, and every one of those is reached only from the callers above.

Delegation: Haiku ran the feature_check gate (log 01) and the submit_check (log 02) and sent back the exit codes and tables.
Sonnet was unavailable this session. DeepSeek was not used: the rest was the diagnosis itself (reading the
threading contract and the callers), which I did, and no product code or test was written.

## Other findings

- `include/ControlRegistry.h:163-168`: the doc comment for `runOnUiThread` ("Queue \p fn onto the UI
  thread and wait for its result.") now sits above `runningHandlers()` instead of the function it
  describes. This is cosmetic and I left it alone.
