FALSE-POSITIVE

# Cluster new-p16-165 — PhaseScopeTap snapshot check and concurrent rebase

## Finding

> `BUG 11: The Phase Scope snapshot check may accept a concurrent rebase where: src/core/PhaseScopeTap.cpp:100`
> `latest()` finishes with relaxed generation and reservation loads. A concurrent reset and push can overwrite ring slots while those loads still observe old values, allowing the reader to accept a mixed window on a weakly ordered platform.`

## Verdict evidence

The reader at `src/core/PhaseScopeTap.cpp:105` executes `std::atomic_thread_fence(std::memory_order_acquire)` immediately after the copy and before the final checks (`src/core/PhaseScopeTap.cpp:80-84` `isSnapshotCurrent`, and `:107` the `m_reserved` load). That makes the two relaxed loads sequenced-after the acquire fence, not ungated.

- **Fence-atomic synchronization** (C++ standard, [atomics.fences](https://eel.is/c%2B%2Bdraft/atomics.fences); cppreference [std::atomic_thread_fence](https://en.cppreference.com/cpp/atomic/atomic_thread_fence)): "An atomic operation A that is a release operation on an atomic object M synchronizes with an acquire fence B if there exists some atomic operation X on M such that X is sequenced before B and reads the value written by A or a value written by any side effect in the release sequence headed by A." A concurrent fresh push ends with `m_generation.fetch_add(1, std::memory_order_release)` at `src/core/PhaseScopeTap.cpp:76` (release RMW). If the reader's final relaxed generation load reads that value, it synchronizes with the acquire fence at `:105`: the slot writes sequenced-before the release bump happen-before everything sequenced-after the fence. So either the final load observes the bumped generation and `isSnapshotCurrent` refuses, or it observes the pre-push value only when the push's slot writes were not visible to the copy — the copy cannot contain new-generation frames the check missed. The `m_state` load in `isSnapshotCurrent` is `memory_order_acquire` anyway (`:82`).
- **`m_reserved` (:107)** is guarded the same way: the writer stores it relaxed at `:65`, then issues `atomic_thread_fence(release)` at `:66` before the slot stores. If the reader's copy reads a slot written after that store, fence-fence synchronization applies: the release fence is sequenced-before the slot writes, and the reader's slot load is sequenced-before its acquire fence at `:105`, so the fence synchronizes-with the slot write and the happens-before order client-to-client forces the sequenced-after relaxed `m_reserved` load to observe the store that enabled the slot write. A reader that sees new slots therefore also sees the advanced `m_reserved` and refuses via `m_reserved - start <= Capacity`.
- This is the canonical C++ seqlock reader shape. Hans Boehm's "Can seqlocks get along with programming language memory models?" (DOI 10.1145/2247684.2247688, ACM), Figure 6, proves this exact pattern correct: first sequence load acquire, payload reads, `atomic_thread_fence(memory_order_acquire)`, final sequence load relaxed, with the explicit note "The final load of seq in the reader could even become memory order relaxed." The writer side here matches: release fence before the writes (`PhaseScopeTap.cpp:66`) and release RMW as the closing store (`:76`).

The related rebase-mixing defect was already fixed in cluster `new-p9-337` (commit `f3a27c938f`): the `m_generation` seqlock bracket plus `m_state` recheck refuses a copy overlapped by `setChannel()`/`reset()` and a fresh push, and `aChannelChangeDuringACopyIsRefusedNotMixed` (`tests/src/core/PhaseScopeTapTest.cpp:237`) exercises it. The remaining `m_reserved` path is the TunerTap rule (`src/core/TunerTap.cpp:73-89`, shared with PhaseScopeTap by design): refuse a window the in-progress push already lapped.

No product change: upgrading the two relaxed loads to acquire would not make a weakly ordered acceptance more impossible — the acquire fence at `:105` already creates the synchronization edge for values read from release operations, and acquire loads only add ordering of subsequent operations in the reader thread. Per procedure step 3 I did not make that change: no evidence of a missed acceptance exists (existing tests pass, below), and a meaningless order bump would churn a realtime-adjacent hot path without a failing case behind it.

## Commands run (EXIT codes copied from this session's shell output)

| Command | EXIT |
| --- | --- |
| `cmake --build build --target PhaseScopeTapTest -j4` → `logs/build-1.log` | 0 |
| `ctest -R PhaseScopeTapTest --output-on-failure` from `build/tests` → `logs/test-1.log` | 0 |
| `./PhaseScopeTapTest` direct → `logs/test-baseline.log` (11 passed, 0 failed) | 0 |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → `logs/feature-check-1.log` (8 PASS rows, `RESULT: PASS`) | 0 |
| `cmake --build build --target TunerTapTest -j4` → `logs/build-2.log` | 0 |
| `ctest -R '^(PhaseScopeTapTest\|TunerTapTest)$' --output-on-failure` → `logs/test-family-2.log` (2 passed) | 0 |

Note: the first family run (`logs/test-family-1.log`, EXIT 8) failed only because `TunerTapTest` had not been built in this worktree ("Not Run"); after building it (above) both tests pass. Zero tests changed; no red/green cycle applies to a FALSE-POSITIVE verdict — the existing `PhaseScopeTapTest` family passing at HEAD is the evidence no regression exists.

## Self-check

- **Regression test FAILS reverted / PASSES restored:** N/A — no product change made; verdict is FALSE-POSITIVE. The pre-existing regression `PhaseScopeTapTest::aChannelChangeDuringACopyIsRefusedNotMixed` (added by cluster `new-p9-337`) passes at HEAD (test-1.log EXIT 0, test-family-2.log EXIT 0). No artificial red: a deterministic failing test for "relaxed load accepts a mixed window" cannot exist on this box (x86-64 strongly ordered; C++ relaxed/acquire distinction is a compile-time/memory-model property, and TSan does not run locally per the brief).
- **Deterministic, no timing/sleeps/races:** the verdict rests on the fence-synchronization proof above plus the cited existing tests. `aChannelChangeDuringACopyIsRefusedNotMixed` is a threaded stress test already in the tree (pre-existing; not added by me), and `aChannelChangeCannotMixTheOldChannelsFrames` (`PhaseScopeTapTest.cpp:186`) is the synchronous seam variant via `setChannelWithTestHook` (`PhaseScopeTap.h:79`). I added no new test.
- **Fix at cause / siblings consistent:** no fix made. Siblings checked: `TunerTap::latest` (`src/core/TunerTap.cpp:73-89`) uses the same fence-before-relaxed-check shape deliberately; its `m_state` final load is acquire (`:87`), same as `isSnapshotCurrent` here. `MasterLoudnessTap` uses a different (quiesce-then-clear) scheme, not applicable.
- **No collateral damage:** zero product files changed; nothing to regress. Old projects/saved data unaffected.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** code at `src/core/PhaseScopeTap.cpp:80-84, 105-107` (acquire fence before the checks; acquire `m_state` load), `src/core/PhaseScopeTap.cpp:63-76` (writer release fence + release RMW closing bump), standard reference [atomics.fences](https://eel.is/c%2B%2Bdraft/atomics.fences), Boehm DOI 10.1145/2247684.2247688 Figure 6. Prior fix commit `f3a27c938f` (cluster `new-p9-337`) introduced the seqlock generation bracket; its proof table is in `docs/qwen-fixes-2026-10/cluster-new-p9-337.md:50-75`.
- **Realtime / undo / commands:** nothing added. Writing-side ordering unchanged; no new control commands.
- **Gates:** `feature_check.py` RESULT: PASS (logs/feature-check-1.log, EXIT 0), run pre-commit on the clean tree.

## Other findings

None observed. `TunerTap::latest` shares the relaxed-final-load shape but has the acquire `m_state` recheck and the same fence-before-check pattern; it is not changed here and is not reported as a defect — same proof applies.
