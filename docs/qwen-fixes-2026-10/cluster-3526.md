FALSE-POSITIVE

# Cluster 3526: Session tuning reads reusable table slots without pinning them

Finding: `setNoteFrequency`, `stateJson` and `publishToMtsEsp` read `m_tables[m_front]`
without taking a reader slot, so "concurrent commits [that] flip the front twice" could
recycle and overwrite the slot mid-read.

## Verdict: FALSE-POSITIVE

The three reads are unpinned, as the finding says:

- `src/core/SessionTuning.cpp:379`: `setNoteFrequency` reads `m_tables[m_front.load(relaxed)]`.
- `src/core/SessionTuning.cpp:438`: `stateJson` reads `m_tables[m_front.load(acquire)]`.
- `src/core/SessionTuningMtsEsp.cpp:128`: `publishToMtsEsp` reads the front slot.

The race needs a second thread that runs `commit()` while one of these reads is in
progress. No such thread exists. A slot is written only in `commit()`
(`src/core/SessionTuning.cpp:248-296`; `target = next` at :280). The finding's readers and
every caller of `commit()` run on the same thread, the UI/control thread:

1. **The contract.** `include/SessionTuning.h:268-270` says commit is "Control thread
   only". The audio thread's side is limited to `isActive()` and `noteToFreq()`
   (`include/SessionTuning.h:97-125`). Both already pin their slot with
   `acquireReadSlot` / `releaseReadSlot` (`:104-106`, `:119-123`), and neither writes.
2. **Control commands.** Every `mts.*` handler (`src/core/ControlCommandsMts.cpp`: its
   `stateJson()` calls at :95, :132, :156 and :188, and its mutators) goes through
   `ControlRegistry::dispatch`, which runs the handler with `runOnUiThread`
   (`src/core/ControlRegistry.cpp:274`). `runOnUiThread` runs the function inline only
   when it is already on the application thread. Otherwise it marshals the call with
   `Qt::BlockingQueuedConnection` (`src/core/ControlRegistry.cpp:219-230`), so a socket
   thread never runs a handler itself. The undo/redo closures that call `setState`
   (`src/core/ControlCommandsMts.cpp:140-152`) run on the undo stack, which is also on the
   UI thread.
3. **The GUI feed.** `MicrotunerConfig` calls `feedScale` / `feedKeymap`
   (`src/gui/MicrotunerConfig.cpp:447`, `:493`) from dialog code. That code reads
   `m_scaleNameEdit->text()` on the same line, so it is on the GUI thread.
4. **Other product callers.** I searched `src/` for `SessionTuning` with fff. The product
   callers are only `ControlCommandsMts.cpp`, `MicrotunerConfig.cpp`,
   `SessionTuningMenu.cpp` and `NotePlayHandle.cpp:681`. `SessionTuningMenu` reaches the
   table through `ControlRegistry::invoke`. `NotePlayHandle` is the audio-thread reader and
   uses the pinned `noteToFreq` / `isActive`.
5. **Same-thread order.** `setNoteFrequency` copies the front table and finishes the copy
   before it calls `commit()` (`SessionTuning.cpp:379-381`). `publishToMtsEsp` runs at the
   end of `commit()` (`:295`), after the write and the flip, on the same thread. Nothing in
   these reads calls back into a writer. So on one thread no commit can start while one of
   these reads is in progress, and the slot cannot be recycled under it.

The design also relies on this single control thread in other ways. `m_source`, `m_scale`,
`m_keymap` and `m_masterEnabled` are plain members, and `stateJson` / `publishToMtsEsp`
read them with no synchronisation at all. `m_writeMutex` (`include/SessionTuning.h:278`,
cluster 5313) orders a writer's claim, flip and release against the audio-thread
*readers*. It does not add a second writer thread
(`docs/qwen-fixes-2026-10/cluster-5313.md:85`: "control-thread only").

Pinning these reads would add atomics and do nothing for any caller that exists today.
`acquireReadSlot` also spins while a slot carries `WriterBit`, which would add a spin on
the UI thread. So no product code changed. If a future change runs `commit()` or these
readers off the UI thread, the plain `m_source` / `m_scale` members race first, and that
change would need its own design (see Other findings).

I did not write a regression test. The bug cannot be reproduced through any product entry
point. A test would have to call `commit()` from a second thread, which the documented
contract (`SessionTuning.h:268-270`) forbids. Local TSan does not run on this box. The race
analysis above is a design review of the threading, not a sanitizer run.

## Commands

The gate and submit-check commands and their EXIT codes are under "Self-check" below.
No build or ctest run was needed, because no code changed.

Delegation: Haiku (1) found where control handlers run and summarised the cluster-5313
background. I checked its key citation (`ControlRegistry.cpp:219-230`, `:274`) myself.
Haiku (2) ran `feature_check.py` and reported the table and the exit code. Sonnet was not
used: there was no fix or test to write.

## Self-check

Commands run, with the EXIT values as printed (logs in `~/.config/kads/zene/state/runs/3526.r1/logs/`):

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/01-feature_check.log 2>&1; echo EXIT=$?`
  gave **EXIT=1**. No PASS/FAIL table was printed. The lane guard refused the script's own
  baseline checkout, so the script crashed before it checked anything:
  `bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane`,
  then `CalledProcessError ... returned non-zero exit status 97` (`feature_check.py:60`).
  The brief says to stop when a command is refused, and I did not work around the guard.
  This step is **BLOCKED** by the environment, not by this change. This change adds only
  this Markdown report and no product, test or list file, so the registration,
  complexity and file-length gates have nothing new of mine to judge. That last point is
  inference: the gate itself never ran.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 3526 > logs/02-submit_check.log 2>&1; echo EXIT=$?`
  gave **EXIT=1**. Every row passes except `FAIL gates (feature_check.py)`, which is the
  guard refusal above.

Answers to the "?" items:

- **The test fails with the fix reverted and passes with it.** Not applicable. The verdict
  is FALSE-POSITIVE, so there is no product change to revert and no regression test. The
  race cannot be reached through any product entry point (see the Verdict section).
- **The test is deterministic.** Not applicable, for the same reason: no test was added.
- **The fix is at the cause and complete.** No fix. I checked every caller of the three
  readers and of `commit()` in `src/`: `ControlCommandsMts.cpp` (through
  `ControlRegistry::runOnUiThread`, `ControlRegistry.cpp:219-230` and `:274`),
  `MicrotunerConfig.cpp:447` and `:493` (GUI dialog), `SessionTuningMenu.cpp` (through
  `ControlRegistry::invoke`), and `NotePlayHandle.cpp:681` (the audio-thread reader, which
  uses the pinned `noteToFreq` / `isActive`, `SessionTuning.h:102-125`).
- **No collateral damage.** No product code changed (the only file in the diff is this
  report), so loading old projects and saved data is unchanged.
- **The code or contract behind the FALSE-POSITIVE verdict:**
  - `include/SessionTuning.h:268-270`: `commit` is "Control thread only".
  - `src/core/ControlRegistry.cpp:219-230`: every command handler is marshalled onto the
    app thread.
  - `include/SessionTuning.h:102-125`: the only off-thread readers pin their slot.
  - `src/core/SessionTuning.cpp:379-381` and `:295`: the same-thread order in which a read
    finishes before its own commit starts, or runs after it.

## Other findings

- `SessionTuning::stateJson` and `publishToMtsEsp` read `m_source` (a `QString`) and
  `setMtsMaster` writes `m_masterEnabled`, with no synchronisation. This is safe only under
  the single-control-thread contract above. A future off-thread caller would race on these
  members before it raced on the table slots. Not changed here.
