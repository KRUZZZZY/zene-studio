ALREADY-FIXED

# Cluster new-p10-229: LV2 latency polling races with the plug-in

The finding says the GUI-side poll (`Lv2Effect::checkLatency()` / `Lv2Instrument::checkLatency()` →
`Lv2ControlBase::latencyFrames()` → `Lv2Proc::latencyFrames()`) reads the plug-in's latency output port
while the plug-in writes that port inside `run()` on the audio thread, with no synchronisation.

That was true of the code before commit `d92e543437` ("0.5.0 catch-up wave 1", item W3 realtime snapshot
fixes). That commit is an ancestor of this branch's HEAD. Since then the control thread never touches the
port. The audio thread copies the port into a `std::atomic<int>` right after `lilv_instance_run()`, and
the control thread only loads that atomic. No non-atomic object is shared between the two threads on
this path, so the data race the finding describes does not exist on this branch.

No product code was changed, and there is no regression test: nothing was fixed in this job.

## Evidence (file:line on this branch)

1. **The control-thread reader only loads an atomic.** `src/core/lv2/Lv2Proc.cpp:1017-1022`:
   `int Lv2Proc::latencyFrames() const { return m_latencySnapshot.load(std::memory_order_relaxed); }`.
   It does not dereference `m_latencyPort`.
2. **The snapshot is a `std::atomic<int>`.** `include/Lv2Proc.h:223-225`:
   `std::atomic<int> m_latencySnapshot{0};`. Its doc comment says "stored by the audio thread, read by
   latencyFrames() on the control thread, so neither reads the port the plug-in is writing".
3. **The only reader of the port value is on the audio thread, in sequence with the plug-in's write.**
   `src/core/lv2/Lv2Proc.cpp:412-421` (`Lv2Proc::run`): `lilv_instance_run(...)` runs first. Then
   `m_latencyPort->m_val` is read on the same thread, clamped (NaN / negative / over-range → 0 or 2^30),
   and stored with `m_latencySnapshot.store(..., std::memory_order_relaxed)`. A repository-wide fff
   search for `m_latencyPort` finds only `Lv2Proc.cpp:414` and `:418` (this block), `:763` (assignment in
   `createPorts()`, constructor time) and `include/Lv2Proc.h:222` (declaration). Nothing else reads the
   port value.
4. **`Lv2Proc::run` is only reached from the audio-thread process path.**
   `src/core/lv2/Lv2ControlBase.cpp:189-191` (`Lv2ControlBase::run` → `c->run(frames)`) is the only call
   site the fff search found in `Lv2ControlBase.cpp`.
5. **The aggregate and both pollers go through the snapshot.** `src/core/lv2/Lv2ControlBase.cpp:277-282`
   takes the max of `proc->latencyFrames()`. `plugins/Lv2Effect/Lv2Effect.cpp:78-84` and
   `plugins/Lv2Instrument/Lv2Instrument.cpp:149-155` call it from their `QTimer` slots.
6. **The fixing commit.** `git show d92e543437 -- src/core/lv2/Lv2Proc.cpp include/Lv2Proc.h` (saved
   as `logs/01-d92e-lv2proc.diff`) removes
   `return m_latencyPort != nullptr ? std::max(0, static_cast<int>(m_latencyPort->m_val)) : 0;` from
   `latencyFrames()`, which is the racy read the finding describes. It adds the atomic snapshot store in
   `run()` and the atomic load in `latencyFrames()`. The clamp on the store was hardened later, to the
   form in item 3.

Why relaxed ordering is enough: the snapshot is one self-contained `int`. No other data is published
with it, so the reader needs no happens-before edge to anything else. A value one block stale only
delays the PDC re-alignment by one poll, as the comment at `Lv2Proc.cpp:1019-1020` says. TSan does not
run on this machine, so this conclusion comes from reading the design, not from a sanitizer run.

## Commands and exit codes

- `git merge-base --is-ancestor d92e543437 HEAD; echo ANCESTOR_EXIT=$?` → `ANCESTOR_EXIT=0`
- `git show d92e543437 -- src/core/lv2/Lv2Proc.cpp include/Lv2Proc.h` → saved to `logs/01-d92e-lv2proc.diff` (78 lines)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/02-feature-check.log 2>&1; echo EXIT=$?` → `EXIT=0`, with all 8 rows PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) and `RESULT: PASS` (base 3436a808b, 0 changed files; this run came before the report was added)

(`logs/` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-229.r1/logs`.)

Delegation: Haiku ran the feature_check gate and reported its exit code and table. I did the diagnosis
and the code reading myself, because they took a handful of targeted reads. Sonnet was unavailable this
session. DeepSeek was not used: there was no mechanical edit or build to hand over.

## Self-check

- **Regression test fails without the fix and passes with it:** not applicable. The verdict is
  ALREADY-FIXED and this job changes no product code, so there is no fix to revert and no new test.
  The fix is commit `d92e543437`, which is an ancestor of HEAD (`git merge-base --is-ancestor
  d92e543437 HEAD` → `ANCESTOR_EXIT=0`).
- **Test is deterministic:** not applicable, because no test was added.
- **Fix at the cause and complete:** this job changed nothing. For the existing fix, I checked every
  reader of the port. fff search for `m_latencyPort` finds `src/core/lv2/Lv2Proc.cpp:414` and `:418`
  (the audio-thread snapshot in `run()`), `:763` (assignment in `createPorts()`) and
  `include/Lv2Proc.h:222` (declaration). Every control-thread consumer goes through the atomic:
  `Lv2Proc::latencyFrames()` (`Lv2Proc.cpp:1021`), `Lv2ControlBase::latencyFrames()`
  (`Lv2ControlBase.cpp:277-282`), `Lv2Effect::checkLatency()` (`plugins/Lv2Effect/Lv2Effect.cpp:78`)
  and `Lv2Instrument::checkLatency()` (`plugins/Lv2Instrument/Lv2Instrument.cpp:149`).
- **No collateral damage:** this job changes no product code, so loading and saved data are unchanged.
  The commit adds only this report. feature_check reported `RESULT: PASS`, EXIT=0, with 0 changed files.
- **ALREADY-FIXED evidence:** `src/core/lv2/Lv2Proc.cpp:1021` (atomic load in `latencyFrames()`),
  `src/core/lv2/Lv2Proc.cpp:412-421` (atomic store after `lilv_instance_run` in `run()`) and
  `include/Lv2Proc.h:225` (`std::atomic<int> m_latencySnapshot{0};`). The pre-fix racy line
  `return m_latencyPort != nullptr ? std::max(0, static_cast<int>(m_latencyPort->m_val)) : 0;` is
  removed in `logs/01-d92e-lv2proc.diff`.

## Other findings

None.
