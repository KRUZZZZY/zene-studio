ALREADY-FIXED

# Cluster 5434 - Tuner can return the old source after a source change

**Verdict: ALREADY-FIXED.** The finding was written against `TunerTap` before commit `8c2467bcd8`
(*fix(tuner): publish source and ring reset together (cluster new-p8-239-port)*), which is an
ancestor of this branch's HEAD. The old `latest()` checked `m_resetPending` only before copying, as
the finding says; the current one also rechecks the source/reset generation after the copy and
rejects the read when it changed. No product file was changed by this report.

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5434`
(branch `bugs/qwen-5434`). The finding cites `src/core/TunerTap.cpp:74`; `latest()` is now at
`src/core/TunerTap.cpp:73-89`.

## What the finding claims

> `latest()` checks `m_resetPending` only before copying. If `setSource()` or `reset()` runs during
> the copy, the reader can still return the old samples as valid.
> fix: Recheck reset state, or a source/reset generation, after copying and reject the read if it
> changed.

That is exactly the shape of the pre-fix code, and the fix it asks for is what is in the tree now.

## Evidence (file:line, read this session)

The current reader, `src/core/TunerTap.cpp:73-89`:

- `:75` loads the state word once: `const std::uint64_t state = m_state.load(std::memory_order_acquire);`
- `:76-77` refuses a source whose first write the producer has not completed
  (`m_applied.load(...) != state`).
- `:80-81` copies the newest `count` frames into the caller's buffer.
- `:87` **rechecks the same state word after the copy**:
  `return m_state.load(std::memory_order_acquire) == state`
  with the comment at `:86`: "A source change during the copy makes this window stale even when the
  producer did not lap it." `:88` still applies the overrun check (`m_reserved - start <= Capacity`).

That state word carries both the source and the reset generation, so `setSource()` and `reset()`
during the copy both change it:

- `include/TunerTap.h:101-103` - `SourceMask = 0x3`, `GenerationStep = 0x4`; the source lives in the
  low two bits and the generation above it.
- `include/TunerTap.h:122-123` - `m_state` is documented as "Source in the low bits, reset generation
  in the high bits".
- `include/TunerTap.h:106-115` - `publish()` CASes the new source **and** the next generation into
  `m_state` in one step; `setSource()` (`:65-72`) is the control thread's only writer.
- `include/TunerTap.h:98` - `reset()` is `m_state.fetch_add(GenerationStep, ...)`, i.e. a generation
  change in the same word.

So any `setSource()` or `reset()` that lands between `:75` and `:87` makes the compare at `:87`
false, and `latest()` returns `false` instead of the old window. A same-source `setSource()` also
bumps the generation and is refused the same way (conservative, never stale).

The consumer cannot turn a refused read into a stale reading: `src/core/ControlCommandsTuner.cpp:107`
calls `latest()` into `frames`, and `:108-112` compute `level` and `hz` only when `ready` is true
(`level = ready ? ... : 0.0`, `hz = ready && level >= Gate ? ... : 0.f`, `clear = hz > 0.f`), so a
rejected copy reports no pitch at all.

The sibling tap uses the same post-copy rule: `src/core/PhaseScopeTap.cpp:106`
(`if (!isSnapshotCurrent(state, generation)) { return false; }`) with
`isSnapshotCurrent` re-reading `m_state` at `:82-83`.

## It was real before this branch's fix, and this is the commit that closed it

`git show 8c2467bcd8^:src/core/TunerTap.cpp | sed -n '70,90p'` (log `evidence-1.log`) prints the
code the finding describes:

```cpp
bool TunerTap::latest(float* out, std::size_t count) const noexcept
{
	if (out == nullptr || count == 0 || count > Capacity || m_resetPending.load(std::memory_order_acquire)) { return false; }
	const std::uint64_t head = m_head.load(std::memory_order_acquire);
	if (head < count) { return false; }
	const std::uint64_t start = head - count;
	for (std::size_t i = 0; i < count; ++i) { out[i] = m_ring[(start + i) & Mask].load(std::memory_order_relaxed); }
	std::atomic_thread_fence(std::memory_order_acquire);
	return m_reserved.load(std::memory_order_relaxed) - start <= Capacity;
}
```

No state comparison after the copy, exactly as reported. `git show 8c2467bcd8 -- src/core/TunerTap.cpp`
(log `evidence-1.log`) shows that commit deleting that first-line `m_resetPending` test and replacing
the final `return` with the `m_state` recheck plus the `m_reserved` test - and it also added the
`LMMS_TESTING` seam and `tests/src/core/TunerTapTest.cpp` that the fix's own report describes
(`docs/qwen-fixes-2026-10/cluster-new-p8-239-port.md`: "`latest()` refuses an unapplied generation and
checks that the state did not change during the copy").

On this branch: `git merge-base --is-ancestor 8c2467bcd8 HEAD` -> EXIT=0, and
`git log --oneline 8c2467bcd8..HEAD -- src/core/TunerTap.cpp include/TunerTap.h` prints nothing, so
neither file has been touched since that fix. Verdict ALREADY-FIXED rather than FALSE-POSITIVE: the
race was real, and the branch already carries its fix.

## Why this report adds no regression test

The window is *inside* `latest()`'s copy loop, and the class has no seam there - the only
`LMMS_TESTING` seam (`include/TunerTap.h:80-87`) runs inside `setSource()`, before `latest()` is
entered. A test can therefore only open that window by racing another thread against the copy, which
the rules forbid (no wall-clock timing, sleeps or races). A test that only changes the source between
two calls proves nothing: in the pre-fix header `setSource()` stored the source and called `reset()`,
which set `m_resetPending` before `setSource()` returned (`git show 8c2467bcd8^:include/TunerTap.h`,
`setSource()` at lines 65-69 calling `reset()` at 68, and `reset()` at line 82), so the old `latest()`
already refused that read at entry. The
existing regression (`tests/src/core/TunerTapTest.cpp:86-103`) had to drive a push at the publish
instant through the `setSource()` seam the fix added, and even that seam cannot open a window inside
`latest()`'s copy. Adding such a test would be a test that proves nothing, so the claim rests on the
code reference and the commit above. The existing test was not weakened or changed.

What I did run, to confirm the branch's state is what it says it is: the existing tuner regression
passes on this tree, and the gates pass (commands and exit codes below).

## Commands and results (this session, logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5434.r1/logs`)

- `cmake --build build --target zene TunerTapTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?`
  -> EXIT=0 (`build-1.log` ends with `EXIT=0`; `build/tests/TunerTapTest` written).
- `cd build/tests && ctest -R 'Tuner' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?`
  -> EXIT=0; `1/1 Test #162: TunerTapTest ... Passed 0.52 sec`, `100% tests passed out of 1`.
- `git merge-base --is-ancestor 8c2467bcd8 HEAD` -> EXIT=0;
  `git log --oneline 8c2467bcd8..HEAD -- src/core/TunerTap.cpp include/TunerTap.h` -> no output (EXIT=0);
  `git show 8c2467bcd8^:src/core/TunerTap.cpp | sed -n '70,90p'` -> the pre-fix reader above
  (all in `evidence-1.log`).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?`
  -> EXIT=0, `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity "no new item in your files", file-length
  "no new item in your files").
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 5434 > .../logs/submit-0-precommit.log 2>&1; echo EXIT=$?`
  -> EXIT=1 before the report commit (nothing committed; report missing), 4 FAIL items. After the
  report commit `d0394448` the same command returned `RESULT: PASS - submit`, EXIT=0
  (`submit-1-postcommit.log`); the gates re-run after that commit is `gates-2.log`, EXIT=0, "1
  changed files", `RESULT: PASS`.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  No product change and no new test: the verdict is ALREADY-FIXED, whose evidence is the code
  reference (`src/core/TunerTap.cpp:87`) and commit `8c2467bcd8`, per the procedure's ALREADY-FIXED
  path. The reason a meaningful deterministic test cannot be written without a new seam inside
  `latest()` is in "Why this report adds no regression test". The existing tuner test was run and
  passes (`test-1.log`, EXIT=0).
- **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses)."** I added no test and no timing. The existing `TunerTapTest` drives its push
  through the synchronous `LMMS_TESTING` seam (`include/TunerTap.h:80-87`), on the test thread, with
  no sleeps or threads; the run above is `TunerTapTest`, 0.52 s, EXIT=0.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent."** I changed nothing. Checked this session: the only readers are
  `src/core/ControlCommandsTuner.cpp:107` (gate at `:108-112` discards a refused window) and
  `tests/src/core/TunerTapTest.cpp`; the only producers are `src/core/AudioEngine.cpp:1211`
  (master) and `:1308` (input); the selection paths are `src/core/ControlCommandsTuner.cpp:97-98`
  and `src/gui/WorkspaceWindows.cpp:250,262,272`. The one sibling with the same copy-out design,
  `PhaseScopeTap`, rechecks its state and generation after the copy
  (`src/core/PhaseScopeTap.cpp:82-83,106`). `DeltaTap` and `MasterLoudnessTap` have no ring-copy
  reader, so the pattern does not apply to them.
- **"No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it."** Nothing was added, so no
  project, save format, command schema, undo step or limit changed. The tuner is session state and is
  neither saved nor undone (`src/core/ControlReversibilityTableW3Custom.cpp:122`).
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it."** `src/core/TunerTap.cpp:87` rechecks `m_state` after the copy and
  `:88` still requires the window not be overrun; the state word is source + reset generation
  (`include/TunerTap.h:101-103,122-123`), written by `setSource()` (`:106-115`) and `reset()`
  (`:98`). Fixed on this branch by `8c2467bcd8`, an ancestor of HEAD and the last commit to touch
  either file. Before it, the reader tested `m_resetPending` only at entry (`8c2467bcd8^`, quoted
  above).

## Other findings

None. `PhaseScopeTap` has the same post-copy recheck; no other tap in the tree copies a window out
of a ring.

## Notes

Nothing new runs on the audio thread (no code was added), no control command changed (the
`ControlCommandsSnapshot` canary is untouched), and no undo step is involved.
