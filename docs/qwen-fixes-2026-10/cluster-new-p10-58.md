FALSE-POSITIVE

new-p10-58: "A zero-width range can split clips without inserting time" (`src/core/ControlCommandsRange.cpp`, claimed 273-289; now 275-293)

## Decision

The stated mechanism cannot happen. `range.insert_time` reads its default length, then calls
`beginEdit` **before** it touches a clip, and `beginEdit` refuses any range that is not
`active()`. `active()` is `m_end > m_start`, so a range with equal endpoints is exactly the state
it refuses. The only effective length the handler can reach the split with is therefore at least
one tick: either the caller supplied it and `length < 1` is refused first, or it is
`end - start >= 1` because an inactive range never gets past `beginEdit`.

The finding is right about one thing: the `< 1` check at `:280` is limited to a supplied `length`.
The defaulted length does not need that check, because the `active()` gate in `beginEdit` already
supplies it. No product code changed.

## Evidence (file:line, branch `bugs/qwen-new-p10-58`, HEAD `34b5e30a24`)

- `active()` is `m_end > m_start`: `include/ArrangementEdits.h:208`.
- The only writers of the ends order them and clamp at 0: `ArrangerRange::set` at
  `src/core/ArrangementEdits.cpp:532-540` (`m_start = std::max<tick_t>(0, std::min(start, end))` at
  `:534`, `m_end = std::max<tick_t>(0, std::max(start, end))` at `:535`), and `clear()` at
  `:541-546`. A range whose endpoints are equal is stored as such and is inactive by definition;
  an inverted `range.set` is stored ordered, never with `end < start`.
- `beginEdit` refuses an inactive range before it checkpoints: `src/core/ControlCommandsRange.cpp:105-112`.
  The `Refused` failure "no range is selected (range.set)" is at `:110`, `return false` at `:111`;
  `control::addUndoStep` is at `:121`, after the refusal, so the refused call makes no undo step.
- `insertTime` is `src/core/ControlCommandsRange.cpp:275-293`: default length at `:278`, the
  supplied-length refusal at `:280-283`, `beginEdit` at `:286`, `arrangement::splitTrackAt` at
  `:290`, `arrangement::shiftClipsFrom` at `:291`. The split is downstream of the gate.
- Every sibling range edit uses the same gate: split `:156`, fade `:209`, delete `:257`, crop
  `:268`. `arrangement::splitTrackAt` has only two range-family call sites, `:159` (range.split)
  and `:290` (range.insert_time), so no sibling command can split a point range either.
- This is not a defect that a later commit repaired. At `da48346fe1^` (the parent of the round-3
  commit that added the supplied-length refusal) `insertTime` already called `beginEdit` before
  `splitTrackAt` (`git show da48346fe1^:src/core/ControlCommandsRange.cpp`), and the `active()`
  refusal entered with the feature itself in `c81813954a`. The finding's trigger was never live.

## Guard test already on the branch

`tests/src/core/RangeEditsTest.cpp:204-223` `insertTimeDefaultLengthIsNeverNegative()` (added for
new-p22-63 in `2844378771`) drives the finding's exact sequence: `range.set` with start == end at
`:219-220`, then `range.insert_time` with no `length`. It asserts `ControlErrorKind::Refused` at
`:221` and the unsplit spans `{{0, 3*Bar}}` at `:222`. It passes on the unmodified branch
(`test-2.log`), and it fails when the refusal is disabled (`test-3-mutation-red.log`), so the test
really binds the code that stops the bug.

## Test matrix

| Path | Case | Evidence |
| --- | --- | --- |
| normal, defaulted length | active range, no `length` -> inserts `end - start` ticks, one undo step | `cropAndInsertTime` (`RangeEditsTest.cpp:140-150`), PASS in `test-1.log` |
| normal, inverted range | `start > end` is stored ordered, default length = 1 bar | `insertTimeDefaultLengthIsNeverNegative` `:208-217`, PASS |
| failure, zero-width range | `start == end` -> `Refused`, no clip split, spans unchanged | same test `:219-222`, PASS in `test-2.log` and `test-4-restored.log` |
| failure, supplied `length < 1` | `InvalidArgs` at `:280-283`, before `beginEdit` | read at HEAD; no existing test drives it (see Other findings) |
| exhaustion / overflow | default length is `end - start` with both ends clamped to `>= 0` and `end >= start`, `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`), so no wrap; not exercised by a run |
| reconfiguration | `range.clear` leaves an inactive range; `range.delete`/`range.copy` are `Refused` (`RangeEditsTest.cpp:197-202`, PASS in `test-1.log`), and `insert_time` takes the same `beginEdit` gate at `ControlCommandsRange.cpp:286` (read, not run) |
| audio thread | nothing added; `range.*` handlers are registry commands on the control thread, and the guard is a branch on plain ints | n/a (no product change) |
| platforms | no product, header or test change, so no new Qt 5.15 / MSVC / macOS surface | n/a |

## Commands and exit codes

Worktree `WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-58`;
logs `L` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-58.r1/logs`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build app + test target | `cmake --build build --target zene RangeEditsTest -j4` in `WT` | 0 | `build-1.log` |
| Family, unmodified branch | `ctest -R RangeEditsTest --output-on-failure` in `WT/build/tests` | 0 | `test-1.log` |
| The finding's trigger, unmodified branch | `./RangeEditsTest insertTimeDefaultLengthIsNeverNegative` in `WT/build/tests` | 0 | `test-2.log` |
| Mutation: `return false;` removed from `beginEdit` (`ControlCommandsRange.cpp:111`) | `git diff -- src/core/ControlCommandsRange.cpp > L/mutation.patch` | 0 | `mutation.patch` |
| Mutation build | `cmake --build build --target RangeEditsTest -j4` in `WT` | 0 | `build-2-mutation.log` |
| RED with the refusal disabled | `./RangeEditsTest insertTimeDefaultLengthIsNeverNegative` in `WT/build/tests` | 1 | `test-3-mutation-red.log` |
| Restore the guard | `git apply -R L/mutation.patch` in `WT` | 0 | - |
| Restore build | `cmake --build build --target zene RangeEditsTest -j4` in `WT` | 0 | `build-3-restored.log` |
| GREEN restored | `./RangeEditsTest insertTimeDefaultLengthIsNeverNegative` in `WT/build/tests` | 0 | `test-4-restored.log` |
| Family restored | `ctest -R RangeEditsTest --output-on-failure` in `WT/build/tests` | 0 | `test-5-restored-family.log` |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py WT` | 0 | `gates-2.log` |
| Completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py WT new-p10-58` | 0 | `submit-1.log` |

RED excerpt (`test-3-mutation-red.log`), the guard disabled and nothing else changed:

```
FAIL!  : RangeEditsTest::insertTimeDefaultLengthIsNeverNegative() Compared values are not the same
   Actual   (run(QStringLiteral("range.insert_time")).errorKind): 0
   Expected (ControlErrorKind::Refused)                         : 5
   Loc: [../../tests/src/core/RangeEditsTest.cpp(221)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 548ms
```

`errorKind 0` is `Ok`: with the refusal gone, the zero-width range does split at its start. That is
the symptom the finding describes, and it needs the guard to be broken first. Restored, the same
test prints `PASS : RangeEditsTest::insertTimeDefaultLengthIsNeverNegative()` and exits 0.

Gates (`gates-2.log`), unpiped exit code in the log:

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
EXIT=0
```

## Self-check

- **Regression test fails with the product change reverted, passes with it.** There is no product
  change; the branch tip keeps the code as it is. The equivalent check is the mutation run above:
  removing the refusal (`src/core/ControlCommandsRange.cpp:111`) makes
  `insertTimeDefaultLengthIsNeverNegative` exit 1 at `RangeEditsTest.cpp:221`, and restoring it
  makes the same run exit 0 (`test-3-mutation-red.log`, `test-4-restored.log`). `git status
  --porcelain` is empty after the restore, so the tested tree is the committed tree.
- **Deterministic, no timing.** The test drives the registry synchronously
  (`ControlRegistry::invoke`) on a freshly cleared project in `init()`, and compares clip starts
  and ends. No timer, sleep, thread or wall clock is involved; the only measured number is the
  571 ms / 635 ms QTest duration, which the assertions do not read.
- **Cause and completeness.** `arrangement::splitTrackAt` is called from `ControlCommandsRange.cpp:159`
  (range.split) and `:290` (range.insert_time) only; every `range.*` edit reaches `beginEdit`
  (`:156`, `:209`, `:257`, `:268`, `:286`), and the two `active()` checks outside it
  (`:299` copy, `:344` paste family) refuse the same state. No command, header or model was
  changed, so no sibling can drift.
- **No collateral damage.** No product file, header, command registry, save format or test was
  edited; the only file added is this report. Old projects and saved data are untouched because
  `ArrangerRange` is interface state that is not saved with the project
  (`include/ArrangementEdits.h:199-201`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** `include/ArrangementEdits.h:208` (`active()` is
  `m_end > m_start`), `src/core/ArrangementEdits.cpp:532-540` (the only writer orders the ends),
  `src/core/ControlCommandsRange.cpp:105-112` and `:275-293` (refusal before split). The intended
  contract is "an empty range is no range", as the existing guard test states at
  `tests/src/core/RangeEditsTest.cpp:204-205`.

## Other findings

- `src/core/ControlCommandsRange.cpp:280-283` refuses a supplied `length < 1`, but no test drives
  that branch. It is coverage debt, not this finding's trigger, so nothing was added here.
- Nothing else was found in the range family while checking the siblings.
