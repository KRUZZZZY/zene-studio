FALSE-POSITIVE

# cluster new-p15-44: Track-removal undo retains a raw `Song*`

new-p15-44: FALSE-POSITIVE

## Finding

`src/core/ControlStructuralSupport.cpp` (now line 275): the undo closure of
`journalTrackRemoval()` captures `Song* song` and passes it to
`restoreTrackFromXml(xml, song)` when it runs. The finding says a project
replacement could destroy that `Song` while the journal step can still be
called, so undo would dereference a dangling pointer.

## Why the pointer cannot dangle

1. **The `Song` is never replaced.** `Engine::s_song` is assigned in exactly
   one place, `src/core/Engine.cpp:73` (`s_song = new Song;` in `Engine::init`),
   and destroyed in exactly one place, `src/core/Engine.cpp:131`
   (`deleteHelper( &s_song );` in `Engine::destroy`). I ran an fff search for
   `s_song` over all `*.h`/`*.cpp` files. It finds no other write in product
   code. The only other write is a test seam in
   `tests/src/core/DeviceDspTestParts2.h:192-196`, which sets `s_song` to null
   for a moment and then restores the same pointer. `Engine::getSong()`
   (`include/Engine.h:71-74`) returns that one object, so the `song` the
   closure captures is the `Song` for the whole application lifetime.
2. **Project replacement reuses the same `Song` and clears the journal.**
   Opening or creating a project goes through `Song::clearProject()`
   (`src/core/Song.cpp:1759`). That function ends with
   `Engine::projectJournal()->clearJournal();` (`src/core/Song.cpp:1917`), so
   every structural step for the previous project is dropped there. This is
   the invalidation the finding asks for, and it is already in place.
3. **The journal dies before the `Song`.** `Engine::destroy()` stops all
   journalling first (`src/core/Engine.cpp:99`) and deletes the
   `ProjectJournal` (`src/core/Engine.cpp:129`) before it deletes the `Song`
   (`src/core/Engine.cpp:131`). No journal step outlives the object its
   closure points at.

The finding needs "the owning `Song` is replaced", and that never happens in
this codebase. The sibling closures behave the same way: `restoreGroup(song, ...)`
at `src/core/ControlStructuralSupport.cpp:330-340`, used by
`journalTrackRemovalWithLanes`, captures the same singleton.

No product code changed, so there is no regression test. A test cannot
reproduce a state the product cannot reach.

## Commands

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-44 > .../logs/gates-1.log 2>&1; echo EXIT=$?` gave **EXIT=0**, `RESULT: PASS`. All eight rows passed: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length.

Delegation: Haiku ran the feature_check gate and returned its table and exit code (I checked both with `tail` on gates-1.log). I did the diagnosis myself because it took a few targeted searches and reads. Nothing needed building or a test, so I did not start Sonnet or DeepSeek.

## Self-check

- **The regression test fails without the fix and passes with it:** does not apply. The verdict is FALSE-POSITIVE, so there is no product change to revert and no regression test. `git diff --stat` for the commit touches only this report.
- **The test is deterministic:** does not apply, because no test was added. The evidence is code references, listed in the next item.
- **The fix is at the cause and complete:** does not apply, because no fix was needed. I checked both structural-removal closures that capture `song`: `journalTrackRemoval` (`src/core/ControlStructuralSupport.cpp:275-276`), and `journalTrackRemovalWithLanes` (`:371`), which calls `restoreGroup` (`:330-340`). The effect-removal step at `:740` resolves its chain at replay time and captures no `Song*`. The two track-removal closures capture the one `Song` from `Engine::getSong()` (`include/Engine.h:71-74`). That object lives from `src/core/Engine.cpp:73` until `src/core/Engine.cpp:131`.
- **No collateral damage:** no product code, saved data or limits changed. feature_check gave EXIT=0, `RESULT: PASS` (gates-1.log).
- **FALSE-POSITIVE evidence:** `src/core/Engine.cpp:73` is the only `Song` allocation and `src/core/Engine.cpp:131` the only deletion. The journal is stopped at `src/core/Engine.cpp:99` and deleted at `src/core/Engine.cpp:129`, before the `Song`. On project replacement, `Song::clearProject()` (`src/core/Song.cpp:1759`) calls `clearJournal()` at `src/core/Song.cpp:1917`. The `Song` is never replaced, and every project-specific step is dropped when the project changes.

## Other findings

None.
