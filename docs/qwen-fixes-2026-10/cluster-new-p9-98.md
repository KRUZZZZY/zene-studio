FALSE-POSITIVE

# cluster new-p9-98: "The analyzer thread can outlive its processor or input buffer"

new-p9-98: FALSE-POSITIVE

Finding: `plugins/SpectrumAnalyzer/DataprocLauncher.h:52` stores non-owning pointers to the
`SaProcessor` and the `LocklessRingBuffer`, and the finding says nothing joins the thread before those
objects die. The finding asks for "an explicit stop-and-join shutdown path" on the owner. That path
already exists, and the owner's member layout guarantees the order.

## Evidence (file:line, read this session)

- The launcher has exactly one owner. A fff search for `DataprocLauncher` across the worktree finds it only
  as the member `plugins/SpectrumAnalyzer/Analyzer.h:192` (`DataprocLauncher m_processorThread;`).
  The other hits are the class itself, its CMake MOC entry, and the frozen upstream copy under
  `tests/reference/`.
- Both pointees are members of that same owner:
  `plugins/SpectrumAnalyzer/Analyzer.h:182` (`SaProcessor m_processor;`) and
  `plugins/SpectrumAnalyzer/Analyzer.h:194` (`LocklessRingBuffer<SampleFrame> m_inputBuffer;`).
  So the launcher, the processor and the buffer share one lifetime. A caller cannot destroy the
  processor or the buffer on their own; they die only when the `Analyzer` dies.
- The thread starts only after every member is built:
  `plugins/SpectrumAnalyzer/Analyzer.cpp:71` calls `m_processorThread.start();` in the constructor
  *body*. Lines 63 and 66 of the initializer list only store addresses; they dereference nothing.
- The owner already has a stop-and-join path, `plugins/SpectrumAnalyzer/Analyzer.cpp:80-85`:
  ```
  Analyzer::~Analyzer()
  {
  	m_processor.terminate();      // sets m_terminate, the loop condition at SaProcessor.cpp:105
  	m_inputBuffer.wakeAll();      // wakes waitForData() (LocklessRingBuffer.h:53, :79-85)
  	m_processorThread.wait();     // joins the worker
  }
  ```
  In C++ the destructor body runs to completion before any member is destroyed
  ([class.dtor]/14). So `wait()` returns, which means `run()` and `SaProcessor::analyze()` have
  returned (`DataprocLauncher.h:47-50`). Only then are `m_inputBuffer` (Analyzer.h:194),
  `m_processorThread` (:192) and `m_processor` (:182) destroyed. The worker therefore cannot
  dereference a freed processor or buffer.
- The QThread lifetime rule is also met. `~DataprocLauncher` (that is, `~QThread`) runs after
  `wait()` has returned, so the QThread is never destroyed while it is running.
- This is the inherited upstream design, unchanged in the fork: `tests/reference/SpectrumAnalyzer/Analyzer.cpp`
  has the same destructor (terminate / wakeAll / wait), and
  `diff tests/reference/SpectrumAnalyzer/DataprocLauncher.h plugins/SpectrumAnalyzer/DataprocLauncher.h`
  printed `SAME`.

The scenario in the finding ("unload or destroy the analyzer, processor, or buffer before `analyze()`
returns") cannot happen this way. Destroying the analyzer joins the worker first, and the processor
and buffer cannot be destroyed separately from the analyzer. No product code changed, so there is no
regression test (nothing to make red or green).

## Commands and EXIT codes

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, run by the
  DeepSeek delegate before this report existed (0 changed files): `EXIT=0`, `RESULT: PASS`
  (8/8 PASS). The delegate could not write to the log folder, which is read-only in its sandbox.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/01-gates.log 2>&1`
  with this report in place (1 changed file): `EXIT=0`, every row PASS (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity, file-length), `RESULT: PASS`.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-98 > logs/02-submit-check.log 2>&1`:
  `EXIT=0`, `RESULT: PASS - submit`. It left the five questions answered below.

(`logs/` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-98.r1/logs`.)

## Self-check

- The regression test fails without the product change and passes with it: not applicable. The
  verdict is FALSE-POSITIVE and no product code changed (the commit touches only this report), so
  there is no fix to revert and no regression test. The proof manifest uses `code-reference`
  artifacts instead.
- The test is deterministic: not applicable, because no test was added (see above).
- The fix is at the cause and complete: there is no fix. Callers and siblings were still checked. The fff
  search for `DataprocLauncher` shows one owner, `Analyzer.h:192`. The worker body is
  `DataprocLauncher.h:47-50` → `SaProcessor::analyze` (`SaProcessor.cpp:100-108`), and its exit
  condition is `m_terminate`, which `~Analyzer` sets (`Analyzer.cpp:82`).
- No collateral damage: no product file, project format or saved data changed. Only
  `docs/qwen-fixes-2026-10/cluster-new-p9-98.md` was added.
- The code that shows the false positive: `plugins/SpectrumAnalyzer/Analyzer.cpp:80-85` (terminate,
  wakeAll, then `m_processorThread.wait()` in the destructor body), together with the member layout
  `plugins/SpectrumAnalyzer/Analyzer.h:182,192,194` (processor, thread and buffer are all members of
  the same `Analyzer`, destroyed only after the destructor body has joined the thread) and the
  thread start at `Analyzer.cpp:71` (constructor body, after every member is built).

## Other findings (not fixed here; separate defects)

1. Possible shutdown hang (a lost wakeup), not a use-after-free. `SaProcessor::analyze`
   (`plugins/SpectrumAnalyzer/SaProcessor.cpp:105-108`) checks `m_terminate`, then `reader.empty()`, then
   calls `waitForData()`. `waitForData()` (`include/LocklessRingBuffer.h:79-85`) waits on a
   `QWaitCondition` using a function-local mutex that no other thread takes. If `~Analyzer` runs
   `terminate()` + `wakeAll()` after the worker has seen an empty buffer but before it enters
   `wait()`, the wakeup is lost. `m_processorThread.wait()` then blocks until the audio thread writes
   again, which it may never do once the effect has left the chain. The window is a few
   instructions wide. A fix would need a terminate-aware wait (for example, a flag checked under a
   mutex that both the waker and the waiter take), and that changes the shared `LocklessRingBuffer`
   header. That is out of scope for this finding.
2. `SaProcessor::m_terminate` (`plugins/SpectrumAnalyzer/SaProcessor.h:120`) is a plain `bool`. The GUI
   thread writes it (`SaProcessor.h:58`) and the worker reads it (`SaProcessor.cpp:105`). That is
   formally a data race; it should be `std::atomic<bool>`. Local TSan does not run on this box, so
   this conclusion comes from reading the code, not from a tool.

Delegation: DeepSeek ran the feature_check gate once (it reported EXIT=0, 8/8 PASS on the clean
tree, and could not write the log into the read-only log folder). Sonnet and Haiku were unavailable
this session (model rate limits). I did the diagnosis, the report and the commit myself.
