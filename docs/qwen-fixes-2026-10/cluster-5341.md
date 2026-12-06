ALREADY-FIXED

# Cluster 5341: auto-generated schedule ids can overwrite caller schedules

## Decision

`ScriptClock::newScheduleId()` no longer returns a blind counter value. It advances the
counter until it finds an id that is not on the clock, so a caller-registered `lc-1` is
never handed back as a generated id:

- `src/core/ScriptClock.cpp:361-370` - the whole function is
  `QString id; do { id = QStringLiteral("lc-%1").arg(m_nextId++); } while (hasSchedule(id)); return id;`
  The `while (hasSchedule(id))` is the guard the finding asks for.
- `include/ScriptClock.h:185-186` - the declaration's contract, "The next free `lc-<n>`
  id (the schedule command's default)", is what the loop now implements.
- `src/core/ControlCommandsLivecode.cpp:176-178` - the single caller: the generated id is
  used only when the request carries no `id`. The id is consumed in the same handler
  (`scheduleState(id)` at :182, `setSchedule(id, ...)` at :186), on the control thread, so
  no other schedule can take the id between generation and registration.
- `src/core/ScriptClock.cpp:366` is the only place that formats an `lc-<n>` id
  (`mcp_fff.grep "lc-%1"` -> one match), and `m_nextId` is only read/written there, so
  there is no second generator to keep consistent.

The fix is present on this branch: commit `1f31cc9ffb` ("qa-fix(Q050-154): preserve
generated ids and show schedule values") replaced the bare
`return QStringLiteral("lc-%1").arg(m_nextId++);` with the do/while scan, and that commit
is an ancestor of HEAD (`git merge-base --is-ancestor 1f31cc9ffb HEAD` -> `ANCESTOR_EXIT=0`).
The same commit added the regression test `aBlankIdSkipsAnExistingGeneratedId`
(`tests/src/gui/LivecodePanelTest.cpp:183-207`), which drives the finding's exact case: it
registers `lc-1`, clicks the panel's Schedule button with a blank id, and asserts the
generated id differs from `lc-1`, that the caller's script survives, and that the new
schedule holds its own source.

No product file was changed in this session. The verdict rests on the code above and on
the existing test, which I ran both with the guard and with the guard reversed.

## RED / GREEN (run this session)

The guard was reversed to the finding's code with the commit's own diff, so the "without
the fix" state is exactly the pre-fix function:

- `git show 1f31cc9ffb -- src/core/ScriptClock.cpp > <logs>/fix.patch` -> `SHOW_EXIT=0`
- `git apply -R --check <logs>/fix.patch` -> `CHECK_EXIT=0`
- `git apply -R <logs>/fix.patch` -> `APPLY_REVERSE_EXIT=0` (function became
  `return QStringLiteral("lc-%1").arg(m_nextId++);`)
- `cmake --build build --target zene ScriptClockTest LivecodePanelTest -j4 > <logs>/build-2.log 2>&1` -> `EXIT=0`
- `cd build/tests && ctest -R 'ScriptClock|LivecodePanel' --output-on-failure > <logs>/test-2.log 2>&1` -> `EXIT=8`
  - `FAIL!  : LivecodePanelTest::aBlankIdSkipsAnExistingGeneratedId() 'generated != occupied' returned FALSE. (lc-1)`
  - `Totals: 9 passed, 1 failed, 0 skipped, 0 blacklisted`
  - `595 - LivecodePanelTest (Failed)`
- `git apply <logs>/fix.patch` -> `APPLY_EXIT=0`, and `git diff | wc -l` -> `0` (tree restored exactly)
- `cmake --build build --target zene ScriptClockTest LivecodePanelTest -j4 > <logs>/build-3.log 2>&1` -> `EXIT=0`
- `cd build/tests && ctest -R 'ScriptClock|LivecodePanel' --output-on-failure > <logs>/test-3.log 2>&1` -> `EXIT=0`
  - `100% tests passed out of 3` (`ScriptClockTest`, `LivecodePanelTest`, `ScriptClockQt5JsonIntegerPortCheck`)

The first, unmodified run before the experiment is `<logs>/test-1.log`: same three tests,
`EXIT=0`. `<logs>/build-1.log` is the first build, `EXIT=0`.

## Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gates-1.log 2>&1` -> `EXIT=0`
  - `PASS fork-sources`, `PASS all-sources-reproduce`, `PASS no-upstream-regression`,
    `PASS check-namespace`, `PASS no-tautology`, `PASS doc-figures`, `PASS complexity`,
    `PASS file-length`, `RESULT: PASS`. Recorded before this report existed, with
    `0 changed files`.

`<logs>` is `/home/kruzzzzy/.config/kads/zene/state/runs/5341.r1/logs`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** `test-2.log` `EXIT=8` with the guard reversed; `test-3.log` `EXIT=0` restored.
  Both runs are in this session, and the reverted code is byte-identical to the pre-fix
  function (verified with `sed -n '361,367p' src/core/ScriptClock.cpp` before the rebuild).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The test is
  `LivecodePanelTest::aBlankIdSkipsAnExistingGeneratedId`. It clicks the real
  `livecode_schedule` button with `QTest::mouseClick` and compares string ids. The only
  input to id generation is the integer counter `m_nextId`, which is 1 when the test runs:
  it is the second slot in the executable and the first slot schedules nothing. No timer,
  thread or clock is read. It was green twice and red once in this session with the same
  binary layout, so the outcome follows the guard only.
- **The fix is at the cause and complete.** The allocator itself scans the registry, so
  the guard covers ids registered by any route, not just the command handler. `mcp_fff`
  shows one generation site (`ControlCommandsLivecode.cpp:178`) and one formatter
  (`ScriptClock.cpp:366`); `m_nextId` has no other reader, writer or reset. The sibling
  commands `livecode.get_source`, `livecode.get_state` and `livecode.unschedule` never
  generate ids (`ControlCommandsLivecode.cpp` group), and `livecode.schedule` uses the
  explicit `id` verbatim when one is given, which is intended (it replaces in place and
  records an inverse).
- **No collateral damage.** This session changed no product file: `git status --porcelain`
  is empty after restoring the guard and `git diff | wc -l` is 0. No limit or check was
  added. The scan terminates because at most `MaxScheduleCount` (64) ids are held, and it
  only advances past ids that are actually occupied, so a caller that legitimately uses an
  `lc-<n>` id still gets a different generated id rather than a refusal.
- **If your verdict is ALREADY-FIXED: the code (file:line) or the intended contract that
  shows it.** `src/core/ScriptClock.cpp:361-370` (the `do/while (hasSchedule(id))` scan),
  `include/ScriptClock.h:185-186` (the "next free" contract), commit `1f31cc9ffb` as an
  ancestor of HEAD, and the existing test `tests/src/gui/LivecodePanelTest.cpp:183-207`.

## Unverified / limits

- I did not exercise the id-exhaustion edge (a `m_nextId` wrap after 2^32 allocations);
  unreachable with a 64-schedule cap and the loop only needs one free id.
- The GUI test binary was run by `ctest` offscreen; I did not take a screenshot because no
  GUI product code changed (nothing under `src/gui` was modified).

## Prevent recurrence

Root cause: the id allocator treated a counter as proof of uniqueness. `ScriptClock` now
consults its registry, and its one caller consumes the id immediately on the control
thread.

Related allocators inspected for the same pattern: `ProjectMarkers.cpp:156` already falls
back to `lowestFreeId()` and advances `m_nextId` past restored marker ids
(`ProjectMarkers.cpp:191`); `MasteringSequence.cpp:165-167` checks `indexOf(id)` and then
advances the counter; `TaskCenter.cpp:157`, `RenderQueue.cpp:339` and
`BatchFreeze.cpp:274` allocate internal job ids that no caller supplies, so a caller
cannot collide with them. A narrowly scoped follow-up: if any of those internal ids ever
becomes caller-settable (an `id` argument in the command schema), it needs the same
registry scan. No broad static rule is proposed; the existing regression test covers the
command surface for live-code schedules.

## Other findings

- `src/core/ArrangementSections.cpp:61` uses `const int id = m_nextId++;` and
  `restore()`/`renumber()` reset the counter (`:93`, `:161`, `:163`, `:170`). I did not
  verify whether sections accept a caller-provided id; out of scope here.
- `docs/qwen-fixes-2026-10/cluster-1762.md` records a `feature_check.py` guard failure in a
  different lane; the gates ran normally in this worktree, so that note is not repeated.
