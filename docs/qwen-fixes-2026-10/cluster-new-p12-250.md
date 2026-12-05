FALSE-POSITIVE

# cluster new-p12-250: "Automated value cache may be accessed concurrently"

Finding: `include/Song.h` `m_oldAutomatedValues` is written by the render thread in
`Song::processAutomations()` and restored by `Song::stop()` on another thread; the finding asks whether
the stop path first quiesces audio processing. It does. Every access to the cache happens under
`AudioEngine::m_changeMutex`, which the render thread holds for a whole period, so the two walks never
overlap. No product code was changed.

## Evidence (file:line on branch bugs/qwen-new-p12-250, base 3436a808b6)

The cache today is `std::vector<std::pair<QPointer<AutomatableModel>, float>>` (include/Song.h:978), not
a QMap. Each place that touches it was checked:

| Access | Thread | Exclusion |
|---|---|---|
| `Song::processAutomations()` walk, clear, emplace_back (src/core/Song.cpp:841-861) and `holdOverflowingAutomationTick()` capacity read (Song.cpp:902) | render | Its only production caller is `Song::processNextBuffer()` (Song.cpp:652). That is called only from `AudioEngine::renderStageNoteSetup()` (src/core/AudioEngine.cpp:1079), which only `AudioEngine::renderNextPeriod()` calls (AudioEngine.cpp:1240). `renderNextPeriod()` takes `std::lock_guard{m_changeMutex}` for the whole period (AudioEngine.cpp:1224). |
| `Song::stop()` walk and clear (Song.cpp:1311-1322) | control/GUI | `Engine::audioEngine()->requestChangeInModel()` at Song.cpp:1256, before the walk; `doneChangeInModel()` at Song.cpp:1326, after the clear. `requestChangeInModel()` locks `m_changeMutex` (AudioEngine.cpp:1991). The only bypass is `s_renderingThread` (AudioEngine.cpp:1985), which is `thread_local` (AudioEngine.cpp:471): it applies only when stop() runs on the render thread itself, inside the period that already holds the lock, so even then nothing runs in parallel. The early return at Song.cpp:1246-1249 does not touch the cache. |
| `Song::forgetAutomatedModel()` erase (Song.cpp:355-363) | any (model destructor) | `requestChangesGuard()` at Song.cpp:358, before the erase. The guard order is already pinned by the existing test at tests/src/core/AutomationModesTest.cpp:384-389. |
| `Song::ensureAutomationScratchCapacity()` reserve (Song.cpp:985) | control | `requestChangesGuard()` at Song.cpp:971; it also returns early under `RealtimeScope` (Song.cpp:969). |
| constructor reserve (Song.cpp:173) | constructing thread | Runs before the song is published to the engine. |

The intended contract is in include/AudioEngine.h:657-659 ("Block until a change in model can be done
(i.e. wait for audio thread)") and doc/wiki/LMMS-Architecture.md:36-40 (the audio engine locks while a
change is requested, through `requestChangeInModel()`/`doneChangeInModel()`). `stop()` follows that
contract: its own comment at Song.cpp:1255 reads "To avoid race conditions with the processing threads".
Lock ownership comes only from `m_changeMutex` (`renderNextPeriod` locks it directly; control threads go
through `requestChangeInModel`), so `stop()` cannot touch the cache while a period is inside
`processAutomations()`, and the render thread cannot start one while `stop()` holds the lock.

The header comment the finding quotes (include/Song.h:967-974) says only that the writer and the restorer
run on different threads. It never says they run at the same time, and the code above shows they don't.

No TSan run: local TSan does not run on this machine, so this verdict rests on reading the design and
the code above, as the brief requires.

## Commands run

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-250 > .../logs/01-gates.log 2>&1` → EXIT=0
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity, file-length: all PASS; RESULT: PASS)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-250 > .../logs/02-submit-check.log 2>&1`: the result is recorded in the log after the commit.

No build or ctest run: no product or test file changed.

## Self-check

- **Regression test fails reverted and passes with the fix:** not applicable. The verdict is FALSE-POSITIVE
  and no product code changed, so there is no fix to revert. This is a claim-only closure, backed by the
  file:line evidence above.
- **Deterministic test:** no test added. The existing ordering test for the sibling path
  (`forgetAutomatedModel` takes the guard before the cache, AutomationModesTest.cpp:384-389) is a
  source-order check with no timing.
- **Fix at the cause, callers and siblings checked:** every reader and writer of `m_oldAutomatedValues`
  (constructor, processAutomations, holdOverflowingAutomationTick, stop, forgetAutomatedModel,
  ensureAutomationScratchCapacity) is listed in the table with its exclusion. The single production path
  into processAutomations was traced: Song.cpp:652 ← AudioEngine.cpp:1079 ← AudioEngine.cpp:1240,
  under the lock at AudioEngine.cpp:1224.
- **No collateral damage:** nothing in src/, include/ or plugins/ changed; only this report was added.
  Projects and saved data are unaffected.
- **FALSE-POSITIVE evidence:** Song.cpp:1256/1326 (stop holds m_changeMutex around the cache walk at
  1311-1322), AudioEngine.cpp:1224 (the render period holds the same mutex), AudioEngine.cpp:1983-1996
  (requestChangeInModel locks it; the bypass is per-thread for the render thread only).

Delegation: none. Sonnet and Haiku were unavailable this session (plan limit). I did not call DeepSeek
because the job was code reading for a verdict plus one gate command, which was smaller than writing a
complete delegation request.

## Other findings

- The comment on `m_oldAutomatedValues` (include/Song.h:967-974) says the cache is "restored by stop() on
  another thread" without naming the `m_changeMutex` exclusion.
  That omission is what invited this finding. A one-line note naming the guard would stop it being
  reported again. Not changed here, because comment edits are outside a bug fix's scope.
