FALSE-POSITIVE — cluster new-p21-189

**Verdict: FALSE-POSITIVE.** The finding says `InlineAutomation::loadSettings`
(`src/core/InlineAutomation.cpp:58`) dereferences a possibly-null automation clip when a project
with inline automation is loaded into a helper whose clip was never created. That cannot happen:
`automationClip()` is the only accessor, and it creates the clip and attaches the model before it
returns. The fix the finding proposes — "make `automationClip()` lazily create the clip (and attach
`this`)" — is exactly what the code already does, and has done since the class was written
(`git blame` puts the `if( m_autoClip == nullptr )` creation on commit `88971109d0`, 2008-06-28;
the `std::make_unique` form on `679f9b848e`, 2025-04-29).

## The claim, and what the code does

The finding's premise is true but does not lead where it says: the default constructor does leave
the clip null (`include/InlineAutomation.h:38-41`). What does not follow is a dereference.

- `include/InlineAutomation.h:85-93` — the accessor itself:
  `if( m_autoClip == nullptr ) { m_autoClip = std::make_unique<AutomationClip>( nullptr ); m_autoClip->addObject( this ); } return m_autoClip.get();`
  Every path out of the function returns after the null test, so the returned pointer is never null.
- `src/core/InlineAutomation.cpp:50-62` — `loadSettings` reaches the clip only through that accessor
  (the call at line 58), so the pointer it dereferences is the one the accessor has just built.
- `include/InlineAutomation.h:60-83` — `hasAutomation()` tests `m_autoClip != nullptr` before use.
- `src/core/InlineAutomation.cpp:33-45` — `saveSettings` calls `automationClip()` only inside
  `hasAutomation()`.
- `include/InlineAutomation.h:43-52` — the copy constructor guards the optional clip
  (`_copy.m_autoClip != nullptr ? _copy.m_autoClip->clone() : nullptr`).

Those four are every use of the member: `m_autoClip` appears nowhere else in the tree, so there is
no sibling that reads the clip unguarded.

## The product load path creates the clip twice over

- `src/core/Note.cpp:780-784` — the only product caller of `InlineAutomation::loadSettings`
  (`m_detuning->loadSettings( _this )` at line 783) runs `createDetuning()` first.
- `src/core/Note.cpp:804-812` — `createDetuning()` allocates the helper and immediately forces the
  clip into existence with `(void) m_detuning->automationClip();` (line 809), then uses it again at
  line 811 for the progression type.

So the finding's "when" — loading inline automation into a helper whose clip has not been created —
is not reachable: the loader creates the clip before calling `loadSettings`, and the accessor would
create it anyway.

## Why the lazy creation is the contract, not a hazard

`NotePlayHandle::processTimePos` (`src/core/NotePlayHandle.cpp:748-765`, render thread) calls
`detuning()->automationClip()->valueAt(...)` and `...->recordValue(...)`. The clip always exists by
then because `createDetuning()` created it on the control thread, so the accessor never allocates
on the audio thread. Removing the accessor's create-on-demand, as the finding's second suggestion
implies, would not be a neutral change; it is the mechanism that keeps that promise.

## What I ran this session

All output is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-189.r1/logs/`.

| What | Exact command (working directory as shown) | Exit |
|---|---|---:|
| Build the two covering test binaries (worktree root) | `cmake --build build --target AutomationTrackTest NoteCurvesAcrossTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-189.r1/logs/build-1.log 2>&1` | 0 (`EXIT=0` on the process output; log ends `[100%] Built target NoteCurvesAcrossTest`) |
| Run them (`build/tests`) | `ctest -R "AutomationTrackTest\|NoteCurvesAcrossTest" --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-189.r1/logs/test-1.log 2>&1` | 0 (`100% tests passed out of 2`, `EXIT=0` in the log) |
| Gates (worktree root) | `FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-189.r1/logs/feature-check-1 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-189 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-189.r1/logs/feature-check-1.log 2>&1` | 0 (all eight rows PASS, `RESULT: PASS`, `EXIT=0` in the log) |
| History of the accessor (worktree root) | `git log --oneline -S 'm_autoClip = std::make_unique<AutomationClip>' -- include/InlineAutomation.h` and `git blame -L 85,93 include/InlineAutomation.h` | 0 (output quoted above) |
| Completion check (worktree root) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-189 new-p21-189 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-189.r1/logs/submit-check-1.log 2>&1` | 0 (`RESULT: PASS - submit`, no FAIL row, `EXIT=0` in the log) |

The two tests are the existing coverage of the cited path, and both pass on the unmodified tree:

- `tests/src/tracks/AutomationTrackTest.cpp:318-340` — `testInlineAutomation` takes a fresh
  `DetuningHelper` (line 329) and calls `automationClip()` on it (line 331); the clip exists and
  evaluates (lines 336-339). This is the lazy-creation path the finding says is missing.
- `tests/src/core/NoteCurvesAcrossTest.cpp:152-158` — saves a note carrying a detuning curve
  (lines 155-156) and restores it into a default-constructed `Note` (lines 156-157), then asserts
  the restored helper has automation (line 158). That runs `Note::loadSettings` ->
  `InlineAutomation::loadSettings` and shows inline automation loads.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Not applicable: the verdict is FALSE-POSITIVE and the commit changes no product file, so there is
  no product change to revert and no RED/GREEN pair to report. The pre-submit check's own
  claim-only path applies ("claim-only closure: independent QA must verify its cited code/contract").
  What exists instead is the covering tests above, run on the unchanged tree, both exit 0.
- **The test is deterministic.** No new test was added. The two existing tests have no sleep, no
  wall-clock dependency and no race: `testInlineAutomation` places nodes at fixed ticks 0 and 4, and
  `NoteCurvesAcrossTest` round-trips an in-memory `QDomElement` (`saveState`/`restoreState`).
- **The fix is at the cause and complete: every caller and sibling checked.** No fix was needed. I
  checked every read of `m_autoClip` (`include/InlineAutomation.h:43-52`, `:60-83`,
  `src/core/InlineAutomation.cpp:33-45`, `:50-62`) and every caller of `automationClip()`
  (`src/core/Note.cpp:809`, `:811`, `src/core/NotePlayHandle.cpp:42`, `:754`, `:758`,
  `src/core/ControlCommandsNoteCurves.cpp:63`, `:138`). Each caller receives a live clip, because
  the accessor constructs one before returning.
- **No collateral damage.** No product file, limit or check was added or changed; projects load
  through exactly the code they did before this session. The load round-trip that exists
  (`NoteCurvesAcrossTest`) passes.
- **FALSE-POSITIVE evidence.** `include/InlineAutomation.h:85-93` (the accessor creates and returns a
  non-null clip), `src/core/InlineAutomation.cpp:58` (the call site the finding names),
  `src/core/Note.cpp:780-784` and `:804-812` (the loader creates the clip before loading).

## Other findings (not fixed here, outside this finding)

- `AutomationClip::loadSettings` clears the clip's targets
  (`src/core/AutomationClip.cpp:1279`, added by commit `e4ce8fbef4`, 2026-11-22) and rebuilds them
  only from `<object>` ids resolved by `AutomationClip::resolveAllIDs`
  (`src/core/AutomationClip.cpp:1483-1528`), which walks automation tracks only. An inline clip is
  trackless (`AutomationClip( nullptr )` in `include/InlineAutomation.h:89`), so after a load it
  likely keeps its nodes but loses the model as a target. I did not verify an observable
  consequence: note detuning playback reads the curve directly
  (`src/core/NotePlayHandle.cpp:758`), not through the target list, so this may be cosmetic
  (`firstObject()`/`name()`). Unverified, not changed.
