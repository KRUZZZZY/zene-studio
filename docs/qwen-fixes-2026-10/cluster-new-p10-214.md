FALSE-POSITIVE

# Cluster new-p10-214

new-p10-214: FALSE-POSITIVE

`audioRunning()` (`src/core/LinkAudioFollower.cpp:157-161`) reports false while the engine renders
periods with Link sync disengaged. The reported "what" is real and was reproduced this session (the same
period reads `0` disengaged and `1` engaged). It is not a defect: the value's only reader
(`src/core/AbletonLinkBridge.cpp:217`) is guarded by `m_enabled`, which is the follower's engaged state, and
the state in which the reading is false and consulted is the state in which the audio thread touches no Link
session - so the rule the reading exists to uphold ("session changes must go through the audio thread") has no
force there. No product change was made.

## The code, at the lines it is at today

- The timestamp is written in one place, `clockFor()` (`src/core/LinkAudioFollower.cpp:249-265`, store at
  `:260-263`), reached only from `engagedPeriod()` (`:229`), which `process()` calls only after its three gates:
  engaged (`:178`), a session published (`:181`), no application-commit claim (`:187-190`).
- A disengaged period returns at `:178` into `disengaged()` (`:198-207`), whose own contract is
  "Sync off and nothing to undo: the period pays this test and nothing else" (`:200`): it reads no clock and no
  session.
- `audioRunning()` reads that stamp against the 200 ms window `AudioAliveUs` (`:48`, `:157-161`); the member is
  `include/LinkAudioFollower.h:188`.
- The intended contract for a disengaged period is stated in the header, `include/LinkAudioFollower.h:5-6`:
  "Song::processNextBuffer() calls followLinkSession() once per period. With sync off that is one relaxed
  atomic load." The header also states the reading's meaning five lines below its own declaration
  (`:137-145`): "audioRunning() is a reading of the last period, not a lock".
- The only reader in the product is `AbletonLinkBridge::commitTempo()`
  (`src/core/AbletonLinkBridge.cpp:211-219`), and it is the left operand of a short-circuit:
  `if (m_enabled && follower.audioRunning(m_session->clockMicros()))` (`:217`). `m_enabled` and the follower's
  engagement move together on the control thread: `setEnabled(true)` sets engaged at `:138` and `m_enabled` at
  `:139`; `setEnabled(false)` clears engaged at `:112` and `m_enabled` at `:114`; the destructor clears engaged
  at `:100` and only then withdraws the session at `:102`. The session is attached before any engagement
  (`:91-94`). So the reading is consulted only while the follower is engaged, with one exception: inside the
  three lines of `setEnabled(false)` where engagement is already cleared (`:112`) and `m_enabled` is not yet
  (`:114`). That window is harmless for the same reason as the table's first row - a disengaged follower makes
  no audio-thread session access, so the application commit it would take is the correct one.
- When the reading *is* consulted and says false (engaged, no period in 200 ms), the follow-up is
  `appCommitTempo()` (`:221-231`), which takes the application-commit claim (`LinkAudioFollower::beginAppCommit`,
  `src/core/LinkAudioFollower.cpp:139-150`) so a period that starts between the reading and the commit leaves the
  session alone (`:187-190`). That is the cluster new-p14-386 fix, and
  `LinkPhaseLockTest::anApplicationTempoCommitWaitsForThePeriodInFlight` still proves it (pass in
  `test-1-baseline.log`, `test-2-scout.log`, `test-5-family-no-session.log`).
- Every audio period reaches the follower once: `src/core/Song.cpp:494-498` (the `followLink` lambda), called for
  a stopped transport at `:501` and for a playing one at `:506`. "No period ran" therefore means either the
  device stopped (the reading is then correct) or the follower is disengaged (the reading is not consulted).

## Every state in which the value is false, and the decision it either feeds or cannot feed

| State | `audioRunning()` | Consulted (`:217`)? | Is the application commit right? |
| --- | --- | --- | --- |
| Link sync off (`m_enabled` false, follower disengaged, session attached and disabled) | false | no | yes - `process()` returns at `:178` without touching the session, so no audio-thread commit exists to overlap |
| Sync on, audio device stopped | false | yes | yes - that is exactly "the audio thread is not running", Link's own precondition for `appSetTempo` (`:221-231`) |
| Sync on, device running | true | yes | yes - the commit goes through the mailbox (`requestTempo`, `:217`) and the period makes it |
| Sync on, the few ms after `setEnabled(true)` before the first engaged period | false | yes | yes - the claim waits for the period in flight and keeps the next one out (`:139-150`, `:187-190`) |
| A period runs while the control thread holds the claim | stale but true (inside the 200 ms window) | yes | yes - a claimed period skips the session (`:187-190`) |

The finding's own "when" - sync off, or no session - is the first row: no session changes are made from the
audio thread then (there is no session in the period at all), so the clause "so session changes must go through
it" (`include/LinkAudioFollower.h:134-136`) is vacuous. The reading is a liveness heuristic for that one
decision, and it answers that decision correctly in every reachable state.

## Reproduction of the reported reading (evidence, and it was then removed)

A temporary scout slot was added to `tests/src/core/LinkPhaseLockTest.cpp` after `phaseHelpers()` (so no other
follower test had run in the process and the stamp started at 0), driven synchronously on the test thread:

```cpp
	follower.setEngaged(false);              // Link sync off, a session attached
	followLinkSession(*song, false);         // one period of the audio thread
	const bool disengagedReading = follower.audioRunning(session.clockMicros());
	follower.setEngaged(true);
	followLinkSession(*song, false);         // the same period, now engaged
	const bool engagedReading = follower.audioRunning(session.clockMicros());
```

Observed in `logs/test-2-scout.log`:

```
QINFO  : LinkPhaseLockTest::scoutAudioRunningWhileDisengaged() scout: audioRunning after a disengaged period = 0, after an engaged period = 1
PASS   : LinkPhaseLockTest::scoutAudioRunningWhileDisengaged()
```

So the finding's factual claim holds; what does not hold is that any behaviour is wrong because of it. The
scout slot was removed with `git checkout -- tests/src/core/LinkPhaseLockTest.cpp` (EXIT=0) and the tree rebuilt
and re-run clean (`build-3-restored.log`, `test-3-link-family.log`); `git status --porcelain` printed nothing.

## Why this was not "fixed" as the finding proposes

The proposed fix - track audio-period activity independently of the session - has to timestamp a period in
which the follower may have no session, and `audioRunning(nowUs)` is compared against a stamp taken from
`AbletonLinkSession::clockMicros()` (`src/core/LinkAudioFollower.cpp:260`), the only Link clock in the tree
(`include/AbletonLinkSession.h:113-114`, `src/core/AbletonLinkSession.cpp:154-157`). A second clock source
(`std::chrono::steady_clock`) would have to agree with Link's epoch on every supported platform; on this host
both are `CLOCK_MONOTONIC`
(`src/3rdparty/ableton-link/link/include/ableton/platforms/linux/Clock.hpp:39-48`), on Windows, macOS and the
`WANT_ABLETON_LINK=OFF` stub that agreement is not established here (the stub's `clockMicros` is
`std::chrono::steady_clock`, `src/core/AbletonLinkSessionStub.cpp:62-67`). And the change would be unobservable:
the only reader is guarded by the very engaged state that decides whether the reading can be true
(`src/core/AbletonLinkBridge.cpp:217`). It would also add a clock read to a period the header contract says
reads nothing (`include/LinkAudioFollower.h:5-6`). Documenting the imprecision instead is a docs-only edit with
no behaviour to pin with a test; it is listed under Other findings rather than made here.

## Test matrix (for a verdict that adds no test)

| Path | Case | Evidence | Result |
| --- | --- | --- | --- |
| failure (the finding) | a disengaged period leaves the reading false | scout slot, `test-2-scout.log` | observed `0` |
| normal | the same period engaged makes it true | scout slot, `test-2-scout.log` | observed `1` |
| normal | the reading's reader is guarded by the engaged state | `src/core/AbletonLinkBridge.cpp:106-140`, `:217` | static evidence |
| failure/race | a period that starts between the reading and the commit does not overlap it | `LinkPhaseLockTest::anApplicationTempoCommitWaitsForThePeriodInFlight`, `anApplicationCommitKeepsTheNextPeriodOutOfTheSession` | pass (EXIT=0) |
| exhaustion | 64 periods of every branch, allocation count 0 | `LinkPhaseLockTest::theFollowerPeriodDoesNotAllocate` | pass, `allocations=0 over 64 periods` |
| reconfiguration | session replaced / re-attached, application commit while no period runs | `replacingASessionWaitsForThePeriodUsingIt`, `attachingTheSameSessionAgainDoesNotWait`, `anApplicationTempoCommitLandsWhileNoPeriodRuns` | pass (EXIT=0) |
| audio thread | nothing added to `src/` or `include/` | `git diff` of the branch shows only the report | no new realtime work |
| platform | no product code changed; all tests above are this host's Qt 6.12 build | build/test logs | n/a |

## Commands and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-214`; tests run
from `build/tests`; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-214.r1/logs`.

| Command | Exit | Log |
| --- | --- | --- |
| `cmake --build build --target LinkPhaseLockTest -j4` (baseline, before any edit) | 0 | build-1-baseline.log |
| `ctest -R '^LinkPhaseLockTest$' --output-on-failure` (baseline) | 0 | test-1-baseline.log |
| `cmake --build build --target LinkPhaseLockTest -j4` (scout slot added) | 0 | build-2-scout.log |
| `ctest -R '^LinkPhaseLockTest$' --output-on-failure -V` (scout; prints the two readings above) | 0 | test-2-scout.log |
| `git checkout -- tests/src/core/LinkPhaseLockTest.cpp` (scout removed; `git status --porcelain` empty) | 0 | - |
| `cmake --build build --target LinkPhaseLockTest -j4` (restored) | 0 | build-3-restored.log |
| `ctest -R 'Link' --output-on-failure` (over-broad: 21 of 25 matching binaries were never built in this tree and ctest reports them Not Run) | 8 | test-3-link-family.log |
| `cmake --build build --target AbletonLinkSessionTest LinkAudioStreamTest -j4` | 0 | build-4-link-siblings.log |
| `ctest -R '^(LinkPhaseLockTest\|AbletonLinkSessionTest\|LinkAudioStreamTest)$' --output-on-failure` | 8 | test-4-link-family.log |
| `ctest -R '^(LinkPhaseLockTest\|LinkAudioStreamTest)$' --output-on-failure` (the family that runs on this host) | 0 | test-5-family-no-session.log |
| `ctest -R '^AbletonLinkSessionTest$' --output-on-failure` (re-run; pre-existing segfault, see Other findings) | 8 | test-6-session-alone.log |
| `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 …/feature_check.py <worktree>` (before this report existed, 0 changed files) | 0 | gates-1-feature-check.log |
| same again with this report in the tree (1 changed file); every gate PASS | 0 | gates-2-feature-check.log |
| `git add docs/qwen-fixes-2026-10/cluster-new-p10-214.md && git commit` (report only, tree clean after) | 0 | - |
| `python3 …/submit_check.py <worktree> new-p10-214` (no FAIL; five ASK items answered above) | 0 | submit-check-1.log |

`test-3` and `test-4` exit 8 for reasons that have nothing to do with this job: `test-3` counts 21 unbuilt
binaries as "Not Run", and `test-4`/`test-6` hit a pre-existing segfault in `AbletonLinkSessionTest`
(Other findings). No product file changed, so neither can be a regression of this unit; the family used for the
verdict is `test-5` (EXIT=0).

Procedure step 4b (reverse the product patch, rebuild, see the test fail) has no input here: the branch changes
no product file (`git diff --name-only 8e48d6bd35..HEAD` lists this report only), so there is nothing to reverse
and no new test to make it fail.

## Callers and siblings checked

- `audioRunning()`: one call site in the tree, `src/core/AbletonLinkBridge.cpp:217` (grep for `audioRunning`
  returns that line, the definition `src/core/LinkAudioFollower.cpp:157`, four test comments and the older
  cluster report). No Python tool, no `data/` file, no GUI code reads it; the only other hit,
  `src/gui/modals/AudioOutputStatusBox.cpp:44`, is a label named `audioRunningStatus` in the unrelated
  "Running output" box.
- `m_lastPeriodUs`: one writer (`src/core/LinkAudioFollower.cpp:263`), one reader (`:159`), one declaration
  (`include/LinkAudioFollower.h:188`).
- `LinkFollowerReading` / `reading()`: the wire report does not carry the timestamp
  (`src/core/LinkAudioFollower.cpp:163-174`, `src/core/AbletonLinkBridge.cpp:287-295`), so `link.get_state` is
  unaffected by this reading either way.
- Siblings of the one reader: `declareTempo()` (`src/core/AbletonLinkBridge.cpp:157-166`) and `pushLocalTempo()`
  (`:183-190`) both go through `commitTempo()`; `service()` returns early when disabled (`:173-181`). No other
  control-side code chooses between `appSetTempo` and the mailbox.
- The application-thread commit itself: `appCommitTempo()` (`:221-231`) is reached from `commitTempo()` and from
  `setEnabled()` (`:129`), both under the claim, so the claim - not the reading - is what makes the pair
  exclusive.

## Self-check

The five ASK items of `submit_check.py` (its output is in `logs/submit-check-1.log`), answered in order:

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Not applicable and not claimed: the verdict is `FALSE-POSITIVE`, this branch changes no product file, and
procedure step 4b has no patch to reverse. `git diff --name-only 8e48d6bd35..HEAD` lists only this report. The
observation that grounds the verdict was produced by a temporary scout slot, run green
(`test-2-scout.log`, EXIT=0) and then reverted (`git checkout -- tests/src/core/LinkPhaseLockTest.cpp`, EXIT=0).

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
The observation was taken synchronously on the test thread with no sleep and no clock: one `followLinkSession()`
with `setEngaged(false)`, read back at once (0); `setEngaged(true)`, one more `followLinkSession()`, read back at
once (1). No thread was started and no seam was needed; the only ordering fact is that the slot ran before every
other follower test in the process, so `m_lastPeriodUs` started at 0. The area's existing tests, which this
verdict leans on, use the `LinkFollowerSeam` (park/release flags) and joined threads, not timing.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
consistent.** Nothing was changed; every caller and sibling was checked instead (section "Callers and siblings
checked"): the reading has exactly one call site (`src/core/AbletonLinkBridge.cpp:217`), the timestamp one writer
and one reader (`src/core/LinkAudioFollower.cpp:263`, `:159`), the report does not carry it
(`src/core/AbletonLinkBridge.cpp:287-295`), and both sibling paths into the same decision (`declareTempo`,
`pushLocalTempo`) route through the guarded `commitTempo()`.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does
not hit other callers that legitimately exceed it.** No loader, saver, model, format or limit was touched; the
branch's only diff is this markdown file, so projects and saved data are byte-identical to the baseline.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
it.** Both are given: the code is `src/core/AbletonLinkBridge.cpp:217` (the reading is the left operand of
`m_enabled &&`, and `m_enabled` is the follower's engaged state: `:138-139`, `:112-114`, `:100-102`) together
with `src/core/LinkAudioFollower.cpp:178` (a disengaged period returns before loading the session pointer or
reading any clock), and the intended contract is `include/LinkAudioFollower.h:5-6` ("With sync off that is one
relaxed atomic load") with `:139-140` ("audioRunning() is a reading of the last period, not a lock").

The earlier, longer list of answers, kept for the detail:

1. *Each new test FAILS with the product change reverted…* - No product change and no new test: this is a
   claim-only closure (`FALSE-POSITIVE` in the first lines, no `src/`, `include/` or `plugins/` file changed).
   The scout slot that produced the two readings was temporary, ran green in `test-2-scout.log`, and was
   reverted with `git checkout --` (EXIT=0); `git status --porcelain` is empty before the commit.
2. *Every acceptance criterion is proven by a test you ran yourself* - The queue item has no acceptance
   criteria (free-text finding). Its single factual claim is proven by the scout readings in `test-2-scout.log`
   (`= 0` disengaged, `= 1` engaged); the "no wrong behaviour" half rests on the guarded reader
   (`src/core/AbletonLinkBridge.cpp:217`) and the disengaged period's no-session path
   (`src/core/LinkAudioFollower.cpp:178`, `:198-207`).
3. *Each edit is ONE undo step, and every new or changed command has an honest reversibility class* - No edit,
   no command, no undo surface touched. `git diff --name-only 8e48d6bd35..HEAD` lists the report only.
4. *Nothing you added runs on the audio thread and allocates, frees, locks, waits, does I/O or emits a signal* -
   Nothing was added to `src/` or `include/`; the audio-thread code path is byte-identical to the baseline that
   `test-1-baseline.log` measured (`allocations=0 over 64 periods`).
5. *Old projects still load and render exactly as before; new data round-trips through save and load* - No
   loader, saver, model or project-format code changed; the branch's diff is one markdown file.
6. *Completeness: walk each acceptance criterion through the REAL user path and the agent path…* - The real
   path is a tempo change while audio runs: with sync off it lands through `appSetTempo` under the claim
   (`:221-231`), with sync on through the mailbox (`:217`); the edge cases are the first-period window after
   `setEnabled(true)` and a period started while the claim is held, both covered by the table above and by the
   existing `anApplicationTempoCommitWaitsForThePeriodInFlight` / `anApplicationCommitKeepsTheNextPeriodOutOfTheSession`.
7. *The GUI test drives the visible control…* - No GUI file changed. The finding is not a GUI behaviour, and the
   `audioRunningStatus` label is the "Running output" box (`src/gui/modals/AudioOutputStatusBox.cpp:44`), not
   this reading.
8. *Qt 5.15 / MSVC / macOS < 10.15 portability* - No code added, so no new API of any kind; the citations about
   the Link clock on Windows/macOS are labelled as not established on this host.

## Other findings

1. `include/LinkAudioFollower.h:134-135` - the doc's first clause ("the audio thread is running") is imprecise
   for the disengaged state; the accurate statement is five lines below (`:139-140`, "a reading of the last
   period"). A docs-only reword would be honest and cannot be pinned by a behaviour test, so it was left out of
   this unit.
2. `tests/src/core/AbletonLinkSessionTest.cpp:122-129` with `:215` - `QSKIP` is called inside the helper
   `joinBoth()`, which returns from the helper and not from the test slot; on a host whose multicast probe
   fails, the slot continues and dereferences the null `m_a` at `:127` (SIGSEGV in
   `AbletonLinkSession::numPeers`). Reproduced twice this session (`test-4-link-family.log`,
   `test-6-session-alone.log`), independent of this job (no product change). Fixing it is a test change outside
   this unit's scope.
3. `ctest -R 'Link'` (`test-3-link-family.log`, EXIT=8) - 21 of the 25 matching tests are not built in this
   build tree and ctest counts "Not Run" as failed. Not a code failure; the per-test binaries were built on
   demand for `test-4`/`test-5`.
