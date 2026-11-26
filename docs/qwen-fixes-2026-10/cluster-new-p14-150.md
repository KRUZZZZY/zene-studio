FIXED

# cluster new-p14-150: joining a running Link session counted in

## Verdict

FIXED. `PhaseLock::step()` ran the count-in Hold whenever the lock was armed but not
yet locked, including a start that JOINS a session already playing. A join must catch
up (one re-lock jump at most half a quantum away), not hold. The fix marks a joining
start locked when it arms, so the Hold is the local start's alone.

## Evidence

- **The defect.** `src/core/LinkPhaseLock.cpp:88-95` (before this change: `if (!m_locked)`
  then `if (target < m_holdAt - HoldEpsilonBeats) { return Hold ... }`). Nothing there
  looks at `in.joinRunning`; `arm()` (`:64-74`) sets `m_holdAt = in.zeneBeat` and, for a
  join, `m_offset` from `in.sessionStartBeat`, so the join target is behind the play head
  whenever the session has advanced less than the offset rounds away.
- **The finding's numbers.** quantum 4, `linkBeat=8.5`, `sessionStartBeat=8`,
  `zeneBeat=9.5`, `started=true`, `joinRunning=true`: `arm()` gives
  `m_offset = 4*round((9.5-8)/4) = 0`, `m_holdAt = 9.5`, `target = 8.5 < 9.5` →
  `PhaseAction::Hold` (0) instead of `Jump` (2) to 8.5. Because `started` is true only on
  the transport-edge period, `m_locked` stayed false and later periods held too, until
  the session reached beat 9.5 — the reported one-beat delay.
- **The intended contract.**
  - `include/LinkPhaseLock.h:16-23`: a start that joins a session already playing gets
    "the offset that puts Zene where it would be had it started with the session, to the
    nearest quantum"; only the otherwise case says "Zene HOLDS".
  - `docs/LINK-SYNC.md:441-444`: "a **local start** counts in ... ; joining a session
    someone else started (start/stop sync) catches up to where it would be had it
    started with the session".
  - `src/core/LinkAudioFollower.cpp:287-291` derives `joinRunning` for exactly that case
    and calls `m_lock.step(in)` once per period at `:293`.
- **The fix.** `src/core/LinkPhaseLock.cpp:81-85`: `m_locked = !in.started || in.joinRunning;`
  (`:85`). A joining start is locked as it arms, so step() skips the count-in and takes
  the existing re-lock path (`:96`, `relock()` at `:98-110`) to the phase-aligned
  position nearest the play head. This is complete, not just period one: locking at arm
  time also removes the later-period Hold that a guard on the `if (!m_locked)` test
  would leave behind.
- **Callers and siblings checked.** The only caller is
  `LinkAudioFollower::lockPeriod` (`src/core/LinkAudioFollower.cpp:293`); `PhaseLock` is
  held at `include/LinkAudioFollower.h:182` and nowhere else (grep for `PhaseLockInput`,
  `PhaseLock::step`, `PhaseAction::Hold`). Unchanged: `arm()`, `reset()`, `relock()`,
  `nudge()`, the `!in.started` arm-without-start path (`m_locked` still true,
  `switchedOnWhilePlayingReLocksInPlace` passes) and `PhaseLockOutput`/`PhaseAction`.
  No header declaration changed, so only `zene` and `LinkPhaseLockTest` were rebuilt.
- **Realtime.** The changed line reads two existing `PhaseLockInput` bools; no
  allocation, lock, wait or log is added. `LinkPhaseLockTest::theFollowerPeriodDoesNotAllocate`
  still measures `allocations=0 over 64 periods` with a start edge, a tempo commit, a
  lock and a re-lock jump (logs test-1-red.log, test-5-family.log).
- **Undo and commands.** No command, undo step or `ControlCommandsSnapshot` entry is
  touched.

## Test matrix (checked before editing)

| Path | Input | Expected | Test |
|---|---|---|---|
| normal: local start | quantum 4, link 1.5, zene 0, started | offset -4, Hold, then Nudge at 4.0 | `aLocalStartCountsInToTheSessionsPhase` (passes) |
| normal: join at beat 0 | link 8.5, zene 0, sessionStart 8 | Jump to 0.5 | `joiningARunningSessionCatchesUp` (passes) |
| failure: join ahead of the grid | **link 8.5, zene 9.5, sessionStart 8** (the finding) | Jump to 8.5, move -1 | `joiningARunningSessionDoesNotCountIn` (RED before the fix: Hold) |
| failure: join behind the grid | link 8.5, zene 1.0, sessionStart 8 | Jump to 0.5, move -0.5 | `joiningBehindTheSessionBeatDoesNotCountIn` (RED before the fix: Hold) |
| exhaustion: the next periods | link 8.51, zene 8.51 | Nudge, no late Hold | `joiningARunningSessionDoesNotCountIn`, second step |
| reconfiguration: sync on mid-song | link 2.25, zene 5, started false | Jump to 6.25, no count-in | `switchedOnWhilePlayingReLocksInPlace` (passes) |
| audio thread | 64 periods of `followLinkSession()` | 0 allocations | `theFollowerPeriodDoesNotAllocate` (passes) |
| platform | pure `<cmath>`/`<algorithm>`, no platform API | builds and runs here | build-1-red.log, Linux x86_64, Qt 6.12.0, GCC 16.2.1 |
| dependency | `PhaseLock`/`PhaseLockInput` in `include/LinkPhaseLock.h`; test registered at `tests/CMakeLists.txt:1829` | exist | build-1-red.log |

## Commands and results

Every command was run from the worktree with its output sent to
`~/.config/kads/zene/state/runs/new-p14-150.r1/logs/` and the exit code appended as
`EXIT=<code>` inside the same log (`; echo EXIT=$? >> <log>`).

| Step | Command | Log | EXIT |
|---|---|---|---|
| build-1 (RED) | `cmake --build build --target LinkPhaseLockTest -j4` | build-1-red.log | 0 |
| test-1 (RED) | `cd build/tests && ctest -R LinkPhaseLockTest --output-on-failure` | test-1-red.log | 8 |
| build-2 (GREEN) | `cmake --build build --target LinkPhaseLockTest zene -j4` | build-2-green.log | 0 |
| test-2 (GREEN) | `cd build/tests && ctest -R LinkPhaseLockTest --output-on-failure` | test-2-green.log | 0 |
| test-3 | `cd build/tests && ./LinkPhaseLockTest joiningARunningSessionDoesNotCountIn joiningBehindTheSessionBeatDoesNotCountIn aLocalStartCountsInToTheSessionsPhase joiningARunningSessionCatchesUp` | test-3-green-slots.log | 0 |
| test-4 | `cd build/tests && ctest -R Link --output-on-failure` | test-4-family.log | 8 |
| build-3 | `cmake --build build --target LinkAudioStreamTest LinkAudioCodecTest AbletonLinkSessionTest AbletonLinkAllocatorTest AbletonLinkContextStopTest AbletonLinkWorkDispatcherTest AbletonLinkEsp32RunnerTest AbletonLinkInteropTest ControlLinkCommandsTest -j4` | build-3-family.log | 0 |
| test-5 | `cd build/tests && ctest -R 'LinkPhaseLockTest\|LinkAudioStreamTest\|LinkAudioCodecTest\|AbletonLink\|ControlLink' --output-on-failure` | test-5-family.log | 8 |
| 4b revert | `git diff -- src/core/LinkPhaseLock.cpp > logs/fix.patch` (DIFF_EXIT) and `git apply -R logs/fix.patch` (REVERSE_APPLY_EXIT) | step4b-revert.log | 0 (both) |
| build-4 (RED) | `cmake --build build --target LinkPhaseLockTest zene -j4` | build-4-reverted.log | 0 |
| test-6 (RED) | `cd build/tests && ./LinkPhaseLockTest joiningARunningSessionDoesNotCountIn joiningBehindTheSessionBeatDoesNotCountIn` | test-6-reverted-red-slots.log | 2 |
| test-7 | `cd build/tests && ctest -R AbletonLinkSessionTest --output-on-failure` (reverted tree) | test-7-reverted-sessiontest.log | 8 |
| 4b restore | `git apply logs/fix.patch` (APPLY_EXIT) | step4b-restore.log | 0 |
| build-5 (GREEN) | `cmake --build build --target LinkPhaseLockTest zene -j4` (BUILD_EXIT) | step4b-restore.log | 0 |
| test-8 (GREEN) | `cd build/tests && ./LinkPhaseLockTest joiningARunningSessionDoesNotCountIn joiningBehindTheSessionBeatDoesNotCountIn` | test-8-restored-green-slots.log | 0 |
| test-9 (GREEN) | `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` | test-9-restored-green-ctest.log | 0 |
| gates | `python3 .../qwen/feature_check.py <worktree>` | feature-check.log | 0, `RESULT: PASS` |
| submit-check | `python3 .../qwen/submit_check.py <worktree> new-p14-150` | submit-check-1.log, submit-check-2.log | 1 (before report/commit), 0 (`RESULT: PASS - submit`) |

What the logs show:

- **test-1-red.log** (test present, product unchanged): EXIT 8, both new slots fail —
  `Actual (out.action): 0`, `Expected (PhaseAction::Jump): 2`, at
  `LinkPhaseLockTest.cpp(178)` and `(198)`; `Totals: 11 passed, 2 failed`.
- **test-2-green.log**: `LinkPhaseLockTest ... Passed`, `100% tests passed out of 1`.
- **test-3-green-slots.log**: `PASS` for both new slots and for the two existing
  count-in/join slots; `Totals: 6 passed, 0 failed`.
- **test-4-family.log**: EXIT 8 but every entry is `(Not Run)` — those test binaries had
  never been built in this tree, so this run says nothing about the code. Rebuilt them
  (build-3) and reran as test-5.
- **test-5-family.log** (12 tests): 9 passed (ControlLinkCommandsTest, LinkPhaseLockTest,
  LinkAudioStreamTest, LinkAudioCodecTest, AbletonLinkAllocatorTest,
  AbletonLinkInteropTest, AbletonLinkEsp32RunnerTest, AbletonLinkWorkDispatcherTest,
  AbletonLinkContextStopTest), 2 skipped by the host (`ControlLinkSync`,
  `ControlLinkInterop` — no multicast loopback, `docs/LINK-SYNC.md` §6 step 2b), and
  `AbletonLinkSessionTest` SEGFAULT. That segfault is pre-existing and unrelated: it is
  the same SIGSEGV with the product change reverted (test-7-reverted-sessiontest.log),
  see Other findings.
- **test-6-reverted-red-slots.log** (step 4b): EXIT 2, both slots fail with
  `Actual (out.action): 0` vs `Jump: 2`; `Totals: 2 passed, 2 failed`.
- **test-8-restored-green-slots.log** and **test-9-restored-green-ctest.log**: EXIT 0,
  both slots `PASS`, `100% tests passed out of 1`.
- **feature-check.log**: `RESULT: PASS`, all eight gates PASS, `complexity` and
  `file-length` report "no new item in your files", EXIT 0.
- **submit-check-1.log**: `RESULT: FAIL` EXIT 1 with five items, all of them the missing
  commit, the dirty tree and the missing report — run before this commit existed.
- **submit-check-2.log** (after the commit): `PASS` for commits on the branch, working
  tree clean, report present, tests added or changed, and gates; `RESULT: PASS - submit`,
  EXIT 0.

`git status --short` is clean after the commit below.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Yes. Product change removed with `git apply -R logs/fix.patch` (REVERSE_APPLY_EXIT=0),
  rebuilt (build-4-reverted.log EXIT=0), `./LinkPhaseLockTest
  joiningARunningSessionDoesNotCountIn joiningBehindTheSessionBeatDoesNotCountIn` →
  EXIT **2** (test-6-reverted-red-slots.log, Hold instead of Jump). Restored with
  `git apply logs/fix.patch` (APPLY_EXIT=0), rebuilt (BUILD_EXIT=0), same command →
  EXIT **0** (test-8-restored-green-slots.log). Before any fix, ctest was EXIT 8
  (test-1-red.log) and after the fix EXIT 0 (test-9-restored-green-ctest.log).
- **The test is deterministic.** No clock, thread, sleep, file or network: the two slots
  build `PhaseLockInput` values by hand (`at(8.5, 9.5, true)`, `at(8.5, 1.0, true)`,
  `at(8.51, 8.51)`) and compare exactly representable doubles (8.5, -1.0, 0.5, -0.5).
  The injected inputs replace any timing; `PhaseLock` is pure arithmetic.
- **The fix is at the cause and complete.** The count-in is decided by `m_locked` when
  the lock arms; the join now arms locked (`src/core/LinkPhaseLock.cpp:85`), so neither
  the join period nor the periods after it can Hold (the test asserts the period after
  the join too). Callers: `LinkAudioFollower::lockPeriod`
  (`src/core/LinkAudioFollower.cpp:293`) is the only one. Siblings kept consistent:
  `arm()`/`reset()`/`relock()`/`nudge()` untouched; the arm-without-start path still
  locks immediately; the local-start Hold path still holds
  (`aLocalStartCountsInToTheSessionsPhase`, and the local-contrast block inside the new
  test, both pass). No declaration changed, so no header rebuild was owed.
- **No collateral damage.** The function is pure arithmetic: no save format, project
  load path, undo journal or settings value is involved, so old projects load exactly as
  before. No limit or check was added; the change only adds one OR term on
  `in.joinRunning`, so callers that legitimately hold (a local start) still do. The
  family rerun (test-5-family.log) shows every other Link test that this host can run
  still passes.
- **Verdict REAL, not ALREADY-FIXED/FALSE-POSITIVE.** `src/core/LinkPhaseLock.cpp:88-95`
  was the unconditional hold; the intended contract is
  `include/LinkPhaseLock.h:16-23` and `docs/LINK-SYNC.md:441-444`; the reproduced
  `Hold` (0) vs `Jump` (2) in test-1-red.log/test-6-reverted-red-slots.log is the defect
  itself.

## Other findings

- **`AbletonLinkSessionTest` SEGFAULT on this host (pre-existing, not from this change).**
  `joinBoth()` calls `QSKIP` at `tests/src/core/AbletonLinkSessionTest.cpp:215`, but it is
  a helper, so the slot continues and dereferences a never-constructed `m_a` at
  `:127`/`:128`. Stack: `lmms::AbletonLinkSession::numPeers()` at instruction
  `mov (%rdi),%rax` with rdi=0. Reproduced with this fix reverted
  (test-7-reverted-sessiontest.log), so it is a test-side skip bug for hosts without
  multicast loopback. Not fixed here: out of scope for this cluster.
- **`ControlLinkSync`/`ControlLinkInterop` Skip here** (no multicast datagram delivered
  on 224.76.78.75:20808); `ControlLinkSync` takes 34 s before skipping. Host behaviour
  documented in `docs/LINK-SYNC.md` §6 step 2b.
- **`ctest -R Link` reports 19 `(Not Run)`** in a tree where the Link test binaries have
  not been built; it is a build-tree state, not a failure. Build the targets first.
