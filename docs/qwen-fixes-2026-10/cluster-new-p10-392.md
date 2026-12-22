FALSE-POSITIVE

## Bug

new-p10-392: "Successful measurement of the current session does not schedule another measurement"
(`src/3rdparty/ableton-link/link/include/ableton/link/Sessions.hpp`, historical line 98; the
current-session success branch is now lines 140-144).

## Evidence

The reported trigger - "a `Sessions` instance starts in its initial session and successfully
measures it without first switching sessions, so no periodic remeasurement is started" - cannot
occur. Both the launch and the timer are in this one class:

* `launchSessionMeasurement` is private and has exactly two call sites:
  * `Sessions.hpp:97`, inside `sawSessionTimeline`'s `else` branch. Line 83 tests
    `sid == mCurrent.sessionId` first, so this site only ever measures a session that is **not**
    current.
  * `Sessions.hpp:192`, inside the timer callback of `scheduleRemeasurement`; line 193 re-arms the
    timer immediately after the launch, before any measurement result can be handled.
* The current-session success branch (`Sessions.hpp:140-144`) is therefore only reached by a
  result for a measurement launched at one of those two sites:
  * timer site - the timer is already pending (`Sessions.hpp:193`);
  * `sawSessionTimeline` site - the session is not current at launch, and the only way it becomes
    current is the switch in `handleSuccessfulMeasurement` (`Sessions.hpp:166-177`), which calls
    `scheduleRemeasurement()` at line 177.
* `resetSession` (`Sessions.hpp:70-74`) is the only other writer of `mCurrent`; its only caller is
  `Controller::resetState` (`Controller.hpp:517-538`), which passes a freshly random node id
  (`Controller.hpp:519`), so it cannot adopt a session whose measurement is in flight.
* Nothing cancels the timer without re-arming it: `scheduleRemeasurement` is the only caller of
  `expires_from_now`, and it always registers a new `async_wait` right after.
* The premise "starts in its initial session and successfully measures it" is also impossible at
  the start: the constructor (`Sessions.hpp:54-68`) starts neither a timer nor a measurement, so
  the initial session is never measured until a switch or a failure arms the timer.

Adding `scheduleRemeasurement()` to the success branch would be dead behaviour at best, and at
worst it would postpone the next periodic measurement by 30 s after every successful one. Upstream
Ableton Link has the identical code: the vendored file is byte-identical to upstream (README.lmms
"Files taken"/"Local modifications" lists no change to it), and
https://raw.githubusercontent.com/Ableton/link/9c9091275e707ab09d09a5a608fcdb84bf0dec85/include/ableton/link/Sessions.hpp
(the pinned Link-4.1 commit) shows the same success branch without a remeasurement.

A change that would make the finding real is a future caller that measures the current session
outside the timer; none exists today.

## Commands run

All from the worktree, concatenated into `logs/evidence-1.log` with `EXIT=$?` after each command:

* `git log --oneline -8 -- src/3rdparty/ableton-link/link/include/ableton/link/Sessions.hpp`
  -> EXIT=0, a single vendoring commit `3fe2d9bac7 build(link): vendor Ableton Link 4.1 + asio 1.38.2 and wrap it (WF-051)`.
* `git status --porcelain` -> EXIT=0; empty before the report was written, then
  `?? docs/qwen-fixes-2026-10/cluster-new-p10-392.md`.
* `git merge-base HEAD $(cat /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/FIX-BASE)`
  -> EXIT=0, `b0a1ed68be7835f78228716ddd65e06c67eccae7`.
* `sha256sum src/3rdparty/ableton-link/link/include/ableton/link/Sessions.hpp`
  -> EXIT=0, `e477ce06f76bde6b9f9631b6f51ae0287be67c95af8da90faa779f4ee466dbf5`.

Gate, with its output in `logs/gates-1.log`:

* `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-392`
  -> EXIT=0, all eight rows PASS, `RESULT: PASS`.

Completion check, with its output in `logs/submit-1.log`:

* `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-392 new-p10-392`
  -> EXIT=0, every mechanical row PASS, `RESULT: PASS - submit`; its ASK items are the ones
  answered in the Self-check section below.

No product file was changed and no test was added: the finding is not real, so there is nothing to
regress.

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Not applicable: there is no product change. The verdict is FALSE-POSITIVE and the evidence is
  code reachability above.
* **The test is deterministic: no wall-clock timing, sleeps or races.** Not applicable: no test was
  added because there is no defect to catch.
* **The fix is at the cause and complete: every caller and sibling checked.** There is no fix. I
  checked every caller of the changed machinery: `launchSessionMeasurement` (`Sessions.hpp:97`,
  `:192`), `scheduleRemeasurement` (`:177`, `:193`, `:210`), `resetSession` (`Controller.hpp:538`)
  and `resetTimeline` (`Controller.hpp:436`) - none reaches a current-session success without a
  pending timer.
* **No collateral damage.** No file was changed; old projects and saved data are untouched.
* **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** `Sessions.hpp:83` + `:97` (the non-current launch), `:140-144` (the
  success branch), `:177` (switch arms the timer), `:192-193` (timer launch re-arms), `:54-68`
  (constructor starts nothing).

## Other findings

None.
