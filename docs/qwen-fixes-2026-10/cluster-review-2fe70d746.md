ALREADY-FIXED

# Cluster review-2fe70d746: remote audio message path emitted a synchronous warning

## Finding
Commit 2fe70d746 added a `qWarning()` to `RemotePlugin::processMessage()` for an out-of-range
`IdChangeInputOutputCount`. `processMessage()` also runs on the audio thread (process() pumps client
messages while it waits for a period), and a log there allocates and locks.

## Verdict: ALREADY-FIXED on this branch
Commit 181fab2901 ("fix(rework 2fe70d746): the audio-path refusal of a bad channel count still logged")
removed that log. It is an ancestor of HEAD (`git merge-base --is-ancestor 181fab2901 HEAD` -> EXIT=0).
HEAD is 34b5e30a24. No product code is changed in this job.

Code at HEAD:
- `src/core/RemotePlugin.cpp:1187-1203`: the out-of-range branch stores the counts in atomics
  (`m_refusedInCount`, `m_refusedOutCount`), sets `m_refusalPending` and `m_deferredWork`, and sets
  `m_failed = true` (`:1202`). It does not log, and the bounds check (`count < 0 || count > MaxChannelsPerAudioBuffer`)
  and the refusal still apply.
- `src/core/RemotePlugin.cpp:1074-1081`: `reportRefusedChannelCounts()` writes the warning once
  (`m_refusalPending.exchange(false)`).
- It is called only from main-thread paths: the 10 ms `m_deferredTimer` -> `applyDeferredClientRequests()`
  (`:203`, `:719`), the destructor (`:213`), `updateAudioBuffer()` (`:962`) and `processFinished()` (`:1028`).
- Siblings in the same function are already deferred on the audio path: retired ids (`:1160-1171`),
  incomplete messages (`refuseIncompleteMessage`, `:1086-1102`), `IdDebugMessage` (fixed slot), and
  non-blocking replies (`m_pendingReplyLost`).

Regression tests already on the branch (`tests/src/core/RemotePluginAudioPortsTest.cpp`):
- `refusedChannelCountsAllocateNothing` (`:938`): a negative and an oversized count. The test counts
  allocations and installs a Qt message handler, and asserts 0 allocations and 0 warnings.
- `refusedChannelCountIsReportedOnceFromTheMainThread` (`:964`): the deferred warning is written exactly once.
- `refusedOutOfRangeChannelCountFailsTheHostInstance` (`:882`): the refusal fails the instance, and process()
  renders silence.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/review-2fe70d746.r1/logs)
- `cmake --build build --target zene RemotePluginAudioPortsTest RemotePluginClientE2ETest -j4 > build-1.log 2>&1` -> EXIT=0
- `cd build/tests && ctest -R '^(RemotePluginAudioPortsTest|RemotePluginClientE2ETest)$' --output-on-failure > test-1.log 2>&1`
  -> EXIT=0 ("100% tests passed out of 2")
- `./RemotePluginAudioPortsTest refusedChannelCountsAllocateNothing refusedChannelCountIsReportedOnceFromTheMainThread refusedOutOfRangeChannelCountFailsTheHostInstance outOfRangeChannelCountMessagesAreRefused > test-2.log 2>&1`
  -> EXIT=0 ("Totals: 6 passed, 0 failed, 0 skipped")

Mutation check. It shows that the existing test catches a synchronous log on this path.
`mutation.patch` adds one line in the refusal branch:
`qWarning() << "MUTATION: synchronous log on the refusal path" << inCount << outCount;`
- `git apply mutation.patch` -> EXIT=0
- `cmake --build build --target zene RemotePluginAudioPortsTest -j4 > build-2.log 2>&1` -> EXIT=0
- `./RemotePluginAudioPortsTest refusedChannelCountsAllocateNothing > test-3.log 2>&1` -> EXIT=1
  (`FAIL! ... Actual (allocations): 6, Expected (std::uint64_t{0}): 0`, RemotePluginAudioPortsTest.cpp(957))
- `git apply -R mutation.patch` -> EXIT=0. After it, `git status --short` printed nothing.
- `cmake --build build --target zene RemotePluginAudioPortsTest -j4 > build-3.log 2>&1` -> EXIT=0
- `./RemotePluginAudioPortsTest refusedChannelCountsAllocateNothing > test-4.log 2>&1` -> EXIT=0 ("Totals: 3 passed, 0 failed")
- `ctest -R '^RemotePluginAudioPortsTest$' --output-on-failure > test-5.log 2>&1` -> EXIT=0

Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1`
-> EXIT=0. The table shows PASS for fork-sources, all-sources-reproduce, no-upstream-regression,
check-namespace, no-tautology, doc-figures, complexity and file-length (RESULT: PASS).

The QWARN lines in the passing logs come from the main-thread report in `~RemotePlugin` (`:213`), which
runs after the counted window closes. The test asserts 0 warnings inside that window.

Not verified here: the concurrency between the audio thread and the main-thread reporter was not tested
with TSan, which does not run on this box. By design, the pending flag and the counts are std::atomic,
and the reporter runs only on the main thread.

Delegation: Haiku (1) built zene plus the RemotePlugin test targets and ran the ctest family and the four
named test functions. Haiku (2) ran the mutation red/green cycle (apply, build, run, reverse, build, run,
ctest). I read the code and the results, made the decision and wrote this report. Sonnet and DeepSeek were
not used because nothing needed to be engineered: no product code changed.

## Self-check
- **The regression test fails without the fix and passes with it.** This job changed no product code:
  the fix is 181fab2901, which is already in HEAD. I ran the existing test against a mutation that puts
  the synchronous log back. With the mutation, `./RemotePluginAudioPortsTest refusedChannelCountsAllocateNothing`
  gave EXIT=1 (allocations 6 vs 0, test-3.log). With the mutation reversed, the same command gave EXIT=0
  (test-4.log), and the ctest family gave EXIT=0 (test-5.log).
- **The test is deterministic.** It calls `processMessage()` directly on the test thread. Its seams are the
  allocation probe (`lmms::test::tlCountAllocations`/`tlAllocationCount`) and an installed
  `QtMessageHandler` (`countWarnings`). The inputs are fixed (-1/2 and 2/100000). There is no client
  process, timer, sleep or wall clock.
- **The fix is at the cause and complete.** The log was removed at its source (`RemotePlugin.cpp:1187-1203`).
  I checked every caller of the deferred reporter (`:203`/`:719` timer, `:213` dtor, `:962` updateAudioBuffer,
  `:1028` processFinished), and all of them run on the main thread. The sibling audio-path refusals in
  `processMessage()` (retired ids `:1160-1171`, incomplete messages `:1086-1102`, IdDebugMessage, lost
  replies) are already deferred.
- **No collateral damage.** This job changes no product code or saved data. The bounds check
  `[0, MaxChannelsPerAudioBuffer]` and the refusal (`m_failed = true`, `:1202`) are unchanged, and
  in-range counts follow the same path as before (`outOfRangeChannelCountMessagesAreRefused` passes).
- **Code that shows ALREADY-FIXED.** `src/core/RemotePlugin.cpp:1187-1203` has no logging on the refusal
  branch. `src/core/RemotePlugin.cpp:1074` holds the deferred main-thread report. Commit 181fab2901 is
  an ancestor of HEAD (EXIT=0).

## Other findings
None.
