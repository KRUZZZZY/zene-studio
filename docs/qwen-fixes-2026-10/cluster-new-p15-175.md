ALREADY-FIXED

Cluster: new-p15-175 — "Refused channel counts may never be reported while the plugin stays open"
Verdict: ALREADY-FIXED on this branch (tests added; no product change needed).

## Evidence

The reported defect: the `IdChangeInputOutputCount` refusal branch set
`m_refusalPending` but not `m_deferredWork`, so the main-thread timer
(`applyDeferredClientRequests`) returned without reporting it; the warning
only surfaced at the next buffer update, process exit, or destruction.

That was fixed by cluster new-p12-212 (commit `a553549be1`, present on this
branch — `git log --all --oneline -S 'm_deferredWork.store(true)'` shows it):

- `src/core/RemotePlugin.cpp:1232-1233` — the refusal now does
  `m_refusalPending.store(true); m_deferredWork.store(true);`
- `src/core/RemotePlugin.cpp:718-719` — `applyDeferredClientRequests()` clears
  `m_deferredWork` and calls `reportRefusedChannelCounts()` before
  `reportDeferredClientRequests()`.
- `src/core/RemotePlugin.cpp:202-204` — the 10 ms `m_deferredTimer` is
  connected to `applyDeferredClientRequests()` and started in the constructor
  (stopped only in the destructor, `src/core/RemotePlugin.cpp:212`).
- `include/RemotePlugin.h:176-183` — the contract of
  `reportRefusedChannelCounts()` names `applyDeferredClientRequests()` as a
  caller.
- `tests/upstream-modifications.txt:6150-6151` — the new-p12-212 header and
  source entries already describe exactly this deferral.

Sibling audit (every deferred field and its `m_deferredWork` writer):
- refused counts: `src/core/RemotePlugin.cpp:1232-1233` → reported at `:719`.
- retired ids: `:1192-1193` → `reportDeferredClientRequests()` `:758-764`.
- arity refusals: `:1121-1123` → `:765-772`.
- lost reply: `:1307-1308` → `:753-757`.
- count change: `:1249-1252` → `:727-735`.
- debug text: `:1265-1271` → `:773-779`.
- MIDI overflow: `:799` → `:745-752`.
- lost connection: `:545-546` → `:721-725`.

Every deferred diagnostic sets `m_deferredWork`, and every one is drained by
`applyDeferredClientRequests()` on the main thread. No sibling gap remains.

## Regression tests added

`tests/src/core/RemotePluginAudioPortsTest.cpp`:
- `refusedChannelCountIsReportedByTheDeferredDrain` (line 1142) — the named
  path: an out-of-range count (`-1/2`) logs nothing on the refusing thread,
  then `applyDeferredClientRequests()` (the timer's callback body) reports
  exactly one warning, leaves nothing for `reportRefusedChannelCounts()`, and
  the instance is failed.
- `malformedChannelCountIsReportedByTheDeferredDrain` (line 1166) — the
  malformed-argument sibling of the same refusal branch.

Both are registered in `tests/upstream-modifications.txt` (cluster
new-p15-175 line, appended). No product file is changed by this job.

Determinism: no wall clock, sleeps, or races. The timer is not waited on;
`applyDeferredClientRequests()` is called directly on the test thread, with
the client running state steered through the `CachedRunningState` friend
seam and `m_failed` cleared — the same seam the neighbouring tests use.
No skip is used.

## Red / green proof (step 4b)

The product change that already fixed this (new-p12-212) was reverted in a
scratch patch with exactly its two relevant hunks (the `m_deferredWork` set
at the refusal and the `reportRefusedChannelCounts()` drain call):

- `git diff -- src/core/RemotePlugin.cpp > .../logs/red-revert.patch` — EXIT=0
  (sha256 bea33e3c95f144867ef230e999b0f1973e87f5a83998d8bbe630255cc532a13e)
- `cmake --build build --target RemotePluginAudioPortsTest -j4` — EXIT=0
  (logs/build-2-red.log)
- `./RemotePluginAudioPortsTest refusedChannelCountIsReportedByTheDeferredDrain`
  — EXIT=1, FAIL: `Actual (reported): 0, Expected (1)` at
  `RemotePluginAudioPortsTest.cpp:1158` (logs/test-2-red.log,
  sha256 ffba92b583ee1026bdbe13047ec6c81a55a70597456adf16988b7af4136119c2).
  The warning only appeared after the test's own cleanup handler restore —
  i.e. at destruction, exactly as the finding describes.
- Restored (`git diff --stat` shows only the test file changed — EXIT=0),
  rebuilt — EXIT=0 (logs/build-3-green.log, logs/build-4.log).
- `./RemotePluginAudioPortsTest refusedChannelCountIsReportedByTheDeferredDrain malformedChannelCountIsReportedByTheDeferredDrain`
  — EXIT=0 (4 passed).
- `ctest -R RemotePluginAudioPorts --output-on-failure` from `build/tests`
  — EXIT=0 (logs/test-4.log, sha256
  98961f51bec6ee4dad5c9355cf6c24e4a5f9eb899e8b921fadd92d7acae3b576).

## Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-175`
  — EXIT=0 (logs/gates-1.log): fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity and file-length all PASS.

## Self-check

- "The regression test FAILS with your product change reverted and PASSES with it (exit codes)."
  This job adds no product change; the already-landed new-p12-212 product
  change was reverted in a scratch patch (`logs/red-revert.patch`): the new
  test FAILED with EXIT=1 (`reports 0, expected 1`), and PASSES with the
  product code restored (EXIT=0, logs/test-3-green.log, logs/test-4.log).
- "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."
  The 10 ms timer is never waited on. `applyDeferredClientRequests()` — the
  timer's slot — is called directly; the client-running state is steered via
  the `CachedRunningState` friend seam; the message is built in-process.
- "The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."
  The cause (missing `m_deferredWork` set + missing drain call) was fixed by
  new-p12-212. I audited every `m_deferredWork` writer and every deferred
  field (list in the Evidence section): all set the flag and all are drained
  by `applyDeferredClientRequests()`. The malformed-count sibling of the
  refusal branch got its own drain test.
- "No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."
  This job changes no product code and no saved data; the full
  `RemotePluginAudioPortsTest` suite passes (EXIT=0). No new limit or check
  is introduced here; the pre-existing range check is unchanged.
- "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."
  `src/core/RemotePlugin.cpp:1232-1233` (the flag is set),
  `src/core/RemotePlugin.cpp:718-719` (the drain reports it),
  `src/core/RemotePlugin.cpp:202-204` (the running timer), and
  `include/RemotePlugin.h:176-183` (the contract naming the drain as a
  caller). Commit `a553549be1` (cluster new-p12-212) introduced them.

## Commands run (with exit codes)

- `cmake --build build --target RemotePluginAudioPortsTest -j4` — EXIT=0 (logs/build-1.log; initial build, green)
- `ctest -R RemotePluginAudioPorts --output-on-failure` (from build/tests) — EXIT=0 (logs/test-1.log)
- `./RemotePluginAudioPortsTest refusedChannelCountIsReportedByTheDeferredDrain` — EXIT=0 (before revert)
- `git diff -- src/core/RemotePlugin.cpp > .../logs/red-revert.patch` — EXIT=0
- `cmake --build build --target RemotePluginAudioPortsTest -j4` (reverted) — EXIT=0 (logs/build-2-red.log)
- `./RemotePluginAudioPortsTest refusedChannelCountIsReportedByTheDeferredDrain` (reverted) — EXIT=1 (logs/test-2-red.log)
- restore + `git diff --stat` — EXIT=0 (only the test file changed)
- `cmake --build build --target RemotePluginAudioPortsTest -j4` — EXIT=0 (logs/build-3-green.log, logs/build-4.log)
- `./RemotePluginAudioPortsTest refusedChannelCountIsReportedByTheDeferredDrain malformedChannelCountIsReportedByTheDeferredDrain` — EXIT=0
- `ctest -R RemotePluginAudioPorts --output-on-failure` — EXIT=0 (logs/test-3-green.log, logs/test-4.log)
- `feature_check.py <worktree>` — EXIT=0 (logs/gates-1.log)

Local TSan does not run on this box; the race reasoning is in the code:
`m_refusalPending`/`m_refused*`/`m_deferredWork` are `std::atomic`, and the
drain runs on the main thread under `m_commMutex`.
