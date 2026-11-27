BLOCKED

# Cluster new-p14-294: recorder counters may lock on the audio thread

**Status: the bug is fixed and proven (it would be FIXED). This report is BLOCKED only because the gate harness is
refused by the machine's guard.** `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` exits 1
because its baseline step `git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach
23cd3568d9a36b46186ada831ed4f536e29749f2` is refused: `bunny-guard: ... is not allowed in a Bunny lane (AGENTS.md rules
1, 2, 11, 12)`, exit 97 (`r2/logs/11-gates.log`). `submit_check.py` therefore reports `FAIL gates (feature_check.py)`
(`r2/logs/30-submit-check.log`). Missing capability: a cached baseline `gate-baselines/23cd3568d9...json`, or a lane
allowed to run that checkout. Every gate the harness wraps passes when run directly; `complexity` cannot run because `lizard` is not installed (see Gates).
The fix is in commit 05e3a7b712.

## Verdict: REAL (low severity, compile-time contract missing), FIXED

- `include/SessionArrangementRecorder.h:164-195` (`push()`) runs on the audio thread (called by
  `recordStart` / `recordStop`, driven from `SessionScheduler::processAudio`). It does `fetch_add` on
  `std::atomic<std::uint64_t> m_recorded` / `m_dropped` (`:186`, `:192`, declared at `:317-318` before the fix),
  plus seq_cst operations on `std::atomic<std::size_t> m_producerInFlight`, `m_read`, `m_write` and
  `std::atomic<bool> m_armed`.
- The standard does not promise `std::atomic<std::uint64_t>` is lock-free. On a target where it is not
  (some 32-bit ABIs), `fetch_add` goes through libatomic's lock table, which would put a lock on the audio thread.
- On every target CI builds today, it is lock-free: linux-x86_64, linux-arm64, macos x86_64/arm64, mingw64
  (x64 toolchain), msvc-x64 (`.github/workflows/build.yml:570`, `:830`, `:997`, `:1123`, `:1168`). Nothing stopped
  a future target, or a later change to a member type, from silently losing that.
- The codebase's own contract for audio-thread atomics is a compile-time `static_assert(...is_always_lock_free)`.
  Examples: `plugins/SpectrumAnalyzer/Analyzer.h:163` (the same `std::atomic<std::uint64_t>` drop counter),
  `src/core/AudioEngine.cpp:102`, `plugins/VstBase/VstShmHandoff.h:93-108` and
  `docs/AUTOMATION-MODES.md:77`. The recorder was missing it. That gap is the defect.

## Fix (`include/SessionArrangementRecorder.h`)

- New public `static constexpr bool audioPathIsLockFree() noexcept`. It is true when
  `decltype(m_read|m_write|m_recorded|m_dropped|m_armed|m_producerInFlight)::is_always_lock_free` all hold. It reads
  the members' own types, so a later type change is caught as well.
- `static_assert( SessionArrangementRecorder::audioPathIsLockFree(), ... )` below the class. A target whose
  atomics would lock now fails to build instead of locking on the audio thread.
- No runtime change: nothing new on the audio thread, the counter types are unchanged (`recorded()` and
  `dropped()` still return `std::uint64_t`), and no save data, commands or undo are affected.
- I chose a compile-time requirement over narrowing the counters to a 32-bit or `size_t` type. Narrowing would change the public
  counter width, and it does not cover `m_producerInFlight` or the ring indices either. The finding's first
  suggested fix is the compile-time requirement.

## Regression test

`tests/src/core/SessionArrangementRecordTest.cpp`, slot `recorderAudioPathIsLockFree`. The helper
`declaresLockFreeAudioPath<Recorder>()` uses a requires-expression inside a template, so the test compiles with or
without the fix and fails at run time when the recorder makes no compile-time lock-free promise. It is
deterministic, with no timing or threads.

Test matrix:
- Normal path / audio-thread constraint: every atomic `push()` touches is checked (`m_read`, `m_write`,
  `m_recorded`, `m_dropped`, `m_armed`, `m_producerInFlight`).
- Failure and exhaustion paths: the drop path (`m_dropped.fetch_add`) is the same counter type and is covered by
  the same assertion. The existing `recorderRequiresArmingAndDropsWhenFull` still passes.
- Reconfiguration: a member's type changing to a non-lock-free atomic turns the trait false, which fails the test and breaks the build through the `static_assert`.
- Supported-platform build: every CI target is 64-bit, where all of these are always lock-free, so the
  assert holds on all of them (the same `uint64_t` assert already builds on every target in `Analyzer.h:163`).

## Commands and EXIT codes (logs in `~/.config/kads/zene/state/runs/new-p14-294.r2/logs/`)

Round 2. Round 1's uncommitted work was lost, and its header diff was re-applied from `r1/logs/fix.patch`, which is byte-identical (`cmp`).

| # | Command | EXIT |
|---|---|---|
| 01 | `cmake --build build -j4 --target zene SessionArrangementRecordTest SessionFollowTest SessionSceneFollowTest SessionSchedulerTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest SessionTransportBarTest` (test added, no fix) | 0 |
| 02 | `ctest -R '^SessionArrangementRecordTest$' --output-on-failure` (RED) | 8. `FAIL! : SessionArrangementRecordTest::recorderAudioPathIsLockFree() ... returned FALSE`; `Totals: 16 passed, 1 failed` |
| 03 | `ctest -R '^ControlSessionTransitions$' --output-on-failure` (base product code, reference) | 8 (pre-existing, see below) |
| 04 | `git apply` of the fix, then the same named-target build as 01 | 0 / 0 |
| 05 | `ctest -R '^(SessionArrangementRecordTest\|SessionFollowTest\|SessionSceneFollowTest\|SessionSchedulerTest\|ControlSessionRecordLandTest\|ControlSessionRecordLandUndoTest\|SessionTransportBarTest\|ControlSessionTransitions)$' --output-on-failure` | 8. `88% tests passed, 1 tests failed out of 8`; only `ControlSessionTransitions`, the same two checks as on the base (03) |
| 4b | `git diff -- include/SessionArrangementRecorder.h > .../r2/logs/fix.patch && git apply -R .../r2/logs/fix.patch` | 0 |
| 06 | `cmake --build build -j4 --target SessionArrangementRecordTest` (fix reverted) | 0 |
| 07 | `ctest -R '^SessionArrangementRecordTest$' --output-on-failure` (fix reverted) | 8. Only `recorderAudioPathIsLockFree` fails; `Totals: 16 passed, 1 failed` |
| 4b | `git apply .../r2/logs/fix.patch` | 0 |
| 08 | `cmake --build build -j4 --target zene SessionArrangementRecordTest` (fix re-applied) | 0 |
| 09 | `ctest -R '^SessionArrangementRecordTest$' --output-on-failure` (fix re-applied) | 0. `100% tests passed out of 1` |

The header is included by `SessionScheduler.h`. The targets rebuilt above are `zene` and every test target that
includes the recorder directly or through the scheduler and is in the recorder's family. A plain
`cmake --build build` with no target is refused on this machine (`bunny-guard ... full builds are the parent's job`,
exit 97, round-1 log `03-build-green.log`).

`ControlSessionTransitions` fails identically on the base product code (03) and with the fix (05). The checks
`the launched MIDI cell sounds` and `the landed clip sounds in the arrangement` fail, and every other check passes.
The fix adds only a `constexpr` function and a `static_assert`, so it cannot change runtime behaviour.

## Gates

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`: **EXIT 1, refused by the environment**, not
a gate failure. Its baseline step runs
`git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...`, which the
bunny-guard refuses ("is not allowed in a Bunny lane", exit 97; log `11-gates.log`). I did not work around it.
I ran each gate the script wraps directly in the worktree instead:

| Gate | Command | EXIT |
|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 |
| check-namespace | `tests/scripted/check-namespace` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 |
| file-length | `bash tests/file-length-gate.sh --check` | 0, no `REGRESSION:` lines |
| complexity | `bash tests/complexity-gate.sh --check` | 2: `complexity-gate: lizard is not installed`. **Not run.** The new functions are straight-line: `audioPathIsLockFree` is one `return` with five `&&` (lizard CCN 6), and `declaresLockFreeAudioPath` is one `if constexpr` (CCN 2). Both are under 10, but this is unverified by the tool. |

Registration: both changed files are already registered (`tests/fork-sources.txt:1390`,
`tests/all-sources.txt:3287`). No inherited file changed, so `tests/upstream-modifications.txt` is untouched.
The header is 349 lines. The test file grew from 631 to 654 lines; it was already over 500 on the base, and the
file-length gate reports nothing.

## Self-check

- **Fails without the fix, passes with it:** `git apply -R r2/logs/fix.patch` EXIT 0, then build EXIT 0, then
  `ctest -R '^SessionArrangementRecordTest$'` **EXIT 8** (`07-test-revert.log`: only `recorderAudioPathIsLockFree`
  fails, `Totals: 16 passed, 1 failed`). Then `git apply r2/logs/fix.patch` EXIT 0, build EXIT 0, same ctest **EXIT 0**
  (`09-test-reapply.log`: `100% tests passed out of 1`).
- **Deterministic:** the test is a compile-time property evaluated once. It uses no clock, sleep, thread or
  shared state. The seam is the requires-expression in `declaresLockFreeAudioPath<Recorder>()`, which yields
  `false` instead of a compile error when the contract is absent.
- **At the cause and complete:** the contract sits on the class that owns the atomics and covers every
  atomic `push()` touches. Callers: `recordStart` (two overloads) and `recordStop` all route through `push()`.
  `closesRecordedStart()` reads `m_read` and `m_write`, which are covered. The test hooks exist only under `LMMS_TESTING`
  and are not on the production path. Classes outside this one are listed under Other findings.
- **No collateral damage:** there is no runtime change. The member types and the `recorded()` / `dropped()` return
  types are unchanged. Nothing is serialised, so old projects load as before. The `static_assert` holds on every CI target (all 64-bit; the
  same `uint64_t` assert already builds everywhere in `plugins/SpectrumAnalyzer/Analyzer.h:163`). The family run
  (`05-test-green.log`) passes 7 of 8; the 8th, `ControlSessionTransitions`, fails identically on the base
  (`03-test-base-transitions.log`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable. The verdict on the bug is REAL. The branch had no
  `is_always_lock_free` contract for this class before the fix (the diff of `include/SessionArrangementRecorder.h`).

- Cause, not symptom: the missing compile-time contract is added on the class itself, covering every atomic in
  `push()`. Evidence: the diff of `include/SessionArrangementRecorder.h`.
- Siblings: the recorder's other audio-thread entry points (`recordStart` ×2, `recordStop`) all go through
  `push()`, and `closesRecordedStart()` reads `m_read` / `m_write`. All of these are covered by the one trait. Other
  classes with audio-thread `std::uint64_t` counters are listed under Other findings, not changed here.
- Audio thread: nothing added at run time. Undo, commands and save data are untouched.
- RED/GREEN proven: 07 EXIT 8 without the fix, 09 EXIT 0 with it.
- The proof-manifest `state-sequence` is not required: no `src/core/*Record*` (or other listed) file changed; only `include/` and `tests/`.

Delegation: Sonnet (round 1) wrote the regression test and ran the first RED build and test. I re-applied its
reviewed diff by hand in round 2 after the worktree was found clean. Haiku (round 1, twice) ran build
sequences; the first hit the full-build guard and the second did not finish before the session ended. Haiku
(round 2) ran the RED, base, green, revert and reapply sequence and the gate script attempt. I wrote the fix, ran
the individual gates and wrote this report.

## Other findings

- Many other audio-thread `std::atomic<std::uint64_t>` counters have no `is_always_lock_free` assert. Examples:
  `include/AudioEngine.h:856-959`, `include/AudioBusHandle.h:256-261`, `include/AudioWideInputStage.h:135-136`,
  `include/AutomationClip.h:516-525` and `include/ControllerScript.h:137-138`. They are lock-free on every CI target; this is the same contract gap, not fixed here.
- `ControlSessionTransitions` fails on this branch's base: `the launched MIDI cell sounds` and
  `the landed clip sounds in the arrangement` (round-2 log `03-test-base-transitions.log`).
- `feature_check.py` cannot run in a guarded lane: its baseline `git checkout` is refused. The complexity gate
  needs `lizard`, which is not installed on this machine.
