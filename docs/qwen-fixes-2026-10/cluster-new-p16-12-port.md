FALSE-POSITIVE

# cluster new-p16-12-port: "An empty live-code schedule ID may be impossible to remove"

The finding's premise is false on this branch: an explicit `"id": ""` never reaches the
schedule registry, because `ScriptClock::setSchedule` refuses an empty id before it touches
it (`src/core/ScriptClock.cpp:276-280`), and `livecode.schedule` returns that refusal as a
typed `invalid_args` (`src/core/ControlCommandsLivecode.cpp:197-204`). The guard has been
there since `src/core/ScriptClock.cpp`'s first commit (`git blame -L 273,282`: `f34fc72496`,
2026-09-22), so this is not a fix that landed later either. This is the port of cluster
new-p16-12 onto this train: no product code is changed here. One regression case is added to
the existing livecode transcript so the invariant is executable, and a controlled experiment
(below) shows the finding's described behaviour appears exactly when that guard is removed -
which is what proves it is not a live defect.

## The claim, and what the code does

The finding says an empty schedule id, once scheduled, cannot be removed because
`livecode.unschedule` refuses empty ids. That removal refusal is real
(`src/core/ControlCommandsLivecode.cpp:230-235`), but it has nothing to strand:

| Where | What it does |
| --- | --- |
| `src/core/ScriptClock.cpp:276-280` | `if (id.isEmpty())` sets `"a schedule id must not be empty"` and returns false, before the hook, source, cap or parse checks |
| `src/core/ScriptClock.cpp:324` | the **only** append to `m_schedules` (`push_back`), reached only after that guard; the replace-in-place loop (`:302-312`) only rewrites source/hook/budget of an existing entry, and `removeSchedule` (`:329-341`, erase at `:335`) is the only erase |
| `src/core/ControlCommandsLivecode.cpp:188-190` | an omitted `id` generates one (`ScriptClock::newScheduleId()`); a supplied id - including `""` - is passed on at `:198` |
| `src/core/ControlCommandsLivecode.cpp:197-204` | turns the false return into `ControlResult::failure(ControlErrorKind::InvalidArgs, error)`, before any `__transaction` is built (`:213-220`) |
| `src/core/ControlCommandsLivecode.cpp:230-235` | `livecode.unschedule` refuses an empty id - the other half, and it has nothing to strand |
| `src/gui/LivecodePanel.cpp:248-250` | the panel path never sends an empty id: `scheduleId()` is trimmed (`:216`) and `if (!id.isEmpty())` adds it, otherwise the clock generates one |

So the only writer is guarded at the cause, for every caller (the command handler is the
product caller of `setSchedule`; the panel reaches it through that handler). A second
`isEmpty` check in `livecodeSchedule` would be dead code, not a fix.

## Evidence seen this session

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-12-port.r2/logs/`.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene -j4` (baseline) | `build-1-baseline.log` | 0 |
| 2 | `cd build/tests && ctest -R '^ControlLivecodeCommands$' --output-on-failure` (baseline, before any change) | `test-1-baseline.log` | 0, `1/1 Passed` |
| 3 | same, after adding the regression case | `test-2-with-new-case.log` | 0, `1/1 Passed` |
| 4 | `QT_QPA_PLATFORM=offscreen python3 tests/control-livecode-commands.py <worktree>/build/zene <worktree>/data/scripts/create-pattern.lua` (verbose: transcript plus every check) | `test-3-direct-verbose.log` | 0 |
| 5 | mutant: guard deleted from `ScriptClock.cpp`, then `cmake --build build --target zene -j4` | `build-2-mutant.log` | 0 |
| 6 | mutant + HEAD test file (test case reverted) - does the OLD suite see the hole? | `test-4a-old-suite-on-mutant.log` | **0, `1/1 Passed` - the old suite is blind to it** |
| 7 | mutant + the new case | `test-4b-new-case-on-mutant.log` | **8, `***Failed`, three new checks FAILED (lines 45-50)** |
| 8 | `git apply -R <logs>/mutant-guard-removed.patch`, then `git status --porcelain` and `git diff -- src/core/ScriptClock.cpp` | (session output) | 0; status then shows only ` M tests/control-livecode-commands.py`, product diff empty |
| 9 | `cmake --build build --target zene -j4` (guard back) | `build-3-restored.log` | 0 |
| 10 | `cd build/tests && ctest -R '^ControlLivecodeCommands$' --output-on-failure` | `test-5-guard-restored.log` | 0, `1/1 Passed` |
| 11 | `cmake --build build --target ScriptClockTest LivecodePanelTest -j4` | `build-4-family-targets.log` | 0 |
| 12 | `cd build/tests && ctest -R '^(ControlLivecodeCommands\|ScriptClockTest\|LivecodePanelTest)$' --output-on-failure` | `test-6-family.log` | 0, `3/3 Passed` |
| 13 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1-feature-check.log` | 0, all eight rows PASS |
| 14 | `cd build/tests && ctest -R '^ControlLivecodeCommands$' --output-on-failure` after compacting the new case to the file-length gate (same three assertions; see Registration) | `test-7-compact-green.log` | 0, `1/1 Passed` |
| 15 | mutant again (guard removed, `cmake --build build --target zene -j4` = `build-5-mutant-compact.log`, EXIT 0), then same ctest | `test-8-compact-on-mutant.log` | **8, three new checks FAILED (lines 45-49)** |
| 16 | guard restored (`git apply -R mutant-guard-removed.patch`, EXIT 0; product diff empty), rebuilt (`build-6-restored-compact.log`, EXIT 0), same ctest | `test-9-compact-restored.log` | 0, `1/1 Passed` |
| 17 | `cd build/tests && ctest -R '^(ControlLivecodeCommands\|ScriptClockTest\|LivecodePanelTest)$' --output-on-failure` | `test-10-family-compact.log` | 0, `3/3 Passed` |

## Reproduction: the request and its reply (run 4)

The added case sends exactly what the finding says creates the unremovable entry, and the
socket transcript records the refusal:

```
-> {"id":97,"cmd":"livecode.schedule","args":{"id":"","source":"return 1"},"proto":1}
<- {"error":{"kind":"invalid_args","message":"a schedule id must not be empty"},"id":97,"ok":false}
```

Its three checks are green in that run (`test-3-direct-verbose.log`, lines 42-44):

```
  livecode.schedule refuses an explicit empty id as invalid_args   ok
  the refused empty id left no schedule on the clock               ok
  unschedule's empty-id refusal has no schedule to strand          ok
```

## The controlled experiment (runs 5-10): what the finding needs to be true

With the `if (id.isEmpty())` block of `ScriptClock.cpp:276-280` deleted and nothing else
touched (`mutant-guard-removed.patch`), rebuilt, the new case fails exactly as the finding
describes (`test-4b-new-case-on-mutant.log`, lines 45-50):

```
  livecode.schedule refuses an explicit empty id as invalid_args   FAILED
      kind=None message=''
  the refused empty id left no schedule on the clock               FAILED
      before=[{'id': 'lc-bar', ...}, {'id': 'lc-edge', ...}, {'id': 'lc-run', ...}] after=[..., {'id': '', 'hook': 'bar', 'budget': 0, 'source_bytes': 8}]
  unschedule's empty-id refusal has no schedule to strand          FAILED
      kind='invalid_args' empty ids on the clock=['']
```

i.e. the mutant clock holds an entry with `"id":""`, while `livecode.unschedule {"id": ""}`
still answers `invalid_args` - the stranded schedule the finding hypothesised. Run 6 shows
the pre-existing suite does **not** notice that state (EXIT 0), so the new case is what pins
the guard. Run 10, guard restored and rebuilt, is green (EXIT 0).

Reversing a mutation is not a fix: the mutation is not committed. `git diff` on the worktree
after run 8 carries only `tests/control-livecode-commands.py`.

## Test matrix (procedure step 3)

| Path | Covered by | State on this tree |
| --- | --- | --- |
| normal path (schedule, replace in place, unschedule, get_source, get_state, undo/redo of both inverses) | `ControlLivecodeCommands` checks 2-9 (`test-6-family.log`), `LivecodePanelTest::thePanelSchedulesAndCancelsThroughTheCommands` | PASS |
| failure path (typed refusals, nothing scheduled or changed by a refusal) | `check_refusals_are_typed` plus the new `check_an_empty_id_cannot_become_a_schedule` (`tests/control-livecode-commands.py:393-399`, called at `:593`) | PASS (`test-3`, `test-9-compact-restored.log`) |
| exhaustion (the `MaxScheduleCount` cap) | `ScriptClockTest::registryCountIsBounded`, cap at `ScriptClock.cpp:313-318` | PASS (`test-6-family.log`) |
| reconfiguration (live edit replaces one slot, undo rearms, the timer starts/stops with the registry) | `ControlLivecodeCommands::check_live_edit_replaces_in_place`, `check_undo_rearms_an_unschedule`, `ScriptClockTest` | PASS |
| audio-thread constraints | no product code changed; the schedule registry is written from the control thread only (`include/ScriptClock.h:150-160`), and the poll never runs Lua | unchanged |
| supported-platform build (Qt 5.15 / MSVC / macOS) | the only change is a Python test: no Qt API, no new C++ file | `feature_check.py` PASS (run 13) |

## Registration and gates

No product file, header or new file is added: `tests/control-livecode-commands.py` already
exists and is registered (`tests/fork-sources.txt:2689`, ctest `ControlLivecodeCommands` at
`tests/CMakeLists.txt:10785`), so neither list file needs a new entry and no header rebuild is
owed. The first version of the new case pushed the transcript to 517 code lines and the
post-commit gates row failed file-length (`submit-check-2-postcommit.log`, EXIT 1); the
case was compacted - same three assertions, explanation moved to comments, one existing
two-line `recorder.check` joined - to exactly 500 code lines, and re-proved red/green
(runs 14-17). No gate, baseline or limit was edited. `feature_check.py` (run 13, and
re-run after the compaction commit as `gates-3-feature-check-postcommit.log`):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit
   codes)."** There is no product change to revert; the equivalent is the guard the finding
   assumes is missing. Deleted and rebuilt: `test-4b-new-case-on-mutant.log`, EXIT **8**, the
   three new checks red. Restored with `git apply -R` and rebuilt: `test-5-guard-restored.log`,
   EXIT **0** (restore: session output run 8, EXIT 0; `build-3-restored.log` EXIT 0). The
   pre-existing suite run against the same mutant (`test-4a-old-suite-on-mutant.log`, EXIT 0)
   is the control: without the new case the hole is invisible. The compacted case was put
   through the same cycle: mutant EXIT **8** (`test-8-compact-on-mutant.log`), restored
   EXIT **0** (`test-9-compact-restored.log`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The case issues
   socket requests and reads `livecode.get_state` between them; it does not play the
   transport and does not wait. Every value it compares is a reply field (`schedule_shape`
   keeps id/hook/budget/source_bytes and drops the fire counters, so the running clock cannot
   race it). The timing-sensitive checks of this transcript (bar fires, transport edges,
   budget overrun) were not touched. Runs 2, 3, 5 and 10 differ only by the pre-existing
   playback checks.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was
   checked."** Nothing in the product changed. For completeness of the verdict I checked
   every path into the registry: `m_schedules` is appended only at
   `ScriptClock.cpp:324` (behind the guard), rewritten only in the replace loop (`:302-312`,
   which never changes an entry's id) and erased only at `:335`; `setSchedule`'s product
   caller is the command handler (`ControlCommandsLivecode.cpp:198`), which the panel reaches
   through `livecode.schedule` (`LivecodePanel.cpp:250`, and the panel omits an empty id at
   `:249`). The undo inverses are built from live definitions (`scheduleInverse` /
   `unscheduleInverse`, `ControlCommandsLivecode.cpp:64-81`), whose ids passed the same
   guard when they were scheduled. The command's siblings `livecode.unschedule` (`:230-235`)
   and `livecode.get_source` (`:282-287`) refuse an empty id the same way, and
   `livecode.get_state` merely reads.
4. **"No collateral damage: old projects and saved data still load as before, and any limit
   or check you added does not hit other callers that legitimately exceed it."** No product
   code changed, so save, load, undo and the wire format are untouched; the schedules are
   process-local (`include/LivecodePanel.h:64-65`: "this panel saves nothing into the
   project"), so no old project can carry
   one. The test change adds three assertions to the existing transcript and removes none.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
   intended contract that shows it."** `src/core/ScriptClock.cpp:276-280` refuses an empty id
   before the registry write at `:324`; `src/core/ControlCommandsLivecode.cpp:197-204`
   reports it as `invalid_args`; the reply in run 4 is
   `{"error":{"kind":"invalid_args","message":"a schedule id must not be empty"}}`; the
   registry listing in the same run has no `""` id. `git blame -L 273,282
   src/core/ScriptClock.cpp` attributes the guard to `f34fc72496` (2026-09-22), the file's
   first commit, so it was never absent on this branch.
6. **"Undo stays one honest step; nothing new on the audio/control thread."** A refused
   schedule returns at `ControlCommandsLivecode.cpp:203`, before the `__transaction` object
   is built at `:213-220`, so no undo step is recorded for it - read from the source, not
   from a journal readback. No C++ code, thread or allocation changed. In the mutant state
   the transaction that *would* be recorded for a fresh empty-id schedule is
   `livecode.unschedule {"id": ""}` (from `unscheduleInverse` at `:76-81`, selected at
   `:218`), which undo itself would have to refuse - the stranded entry would also be
   un-undoable. That is reasoned from the code, not run; the test stops at the stranded
   entry.

## Other findings (not fixed here)

1. `livecode.schedule` does not trim the id while `LivecodePanel::scheduleId()` does
   (`LivecodePanel.cpp:216`), so `{"id": "   "}` schedules an id of spaces from the wire. It
   is addressable by `livecode.unschedule` with the same string (the empty checks at
   `ControlCommandsLivecode.cpp:231` and `ScriptClock.cpp:276` test `isEmpty()`, not
   trimmed emptiness), so it is not this bug and I left it alone; from code reading only,
   not run.
