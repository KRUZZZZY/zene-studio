ALREADY-FIXED

# Cluster review-4d50f628b: solo traversal conflates directional visited states

review-4d50f628b: ALREADY-FIXED

## Finding

Luna's patrol, `src/core/Mixer.cpp:363` (historical line numbers). The solo helpers
shared one visited set between the sender-only walk and the receiver+sender walk. In the graph
S<-A, A<-B, A<-D, B->D, D<-E, the sender walk (from B's send) marked D first, and the receiver
walk from A then skipped D, so E stayed muted. The finding asks for a visited state per
direction, keeps the requirement that a feedback cycle still terminates, and asks for a
regression that checks every intended audible upstream node, not only the soloed one.

## Evidence that this branch already has the fix

- Commit `133960a71a` ("fix(rework 4d50f628b): a solo walk hid a channel from the other
  direction") is an ancestor of HEAD: `git merge-base --is-ancestor 133960a71a HEAD; echo ANC=$?`
  gave `ANC=0`.
- `src/core/Mixer.cpp:545-567` `MixerChannel::unmuteForSolo()` creates two sets,
  `senderVisited` and `receiverVisited`, and passes both to every walk.
- `src/core/Mixer.cpp:576-590` `unmuteSenderForSolo(...)` guards with
  `senderVisited.insert(this)` (line 579).
- `src/core/Mixer.cpp:600-619` `unmuteReceiverForSolo(...)` guards with
  `receiverVisited.insert(this)` (line 603). A channel already reached by the sender walk is
  still expanded through its receives by the receiver walk. Each channel is expanded at most
  once per direction, so the walk still terminates on a feedback cycle (at most 2N expansions).
- Declarations: `include/Mixer.h:261-263` (public no-arg entry points) and `include/Mixer.h:335-338`
  (the two-set overloads). The only production caller is `src/core/MixerStrip.cpp:462`
  (`channel->unmuteForSolo()` for each soloed channel). Every call creates its own fresh sets.
- The regression test that covers the full graph already exists:
  `tests/src/core/MixerRoutingBackwardCompatTest.cpp:971-999`
  `aSoloReachesEveryUpstreamChannelThroughAMixedWalk`. It builds S=1, A=2, B=3, D=4, E=5 with
  sends A->S, B->A, D->A, B->D, E->D. B->A is created before D->A, so A's receive order walks B
  first, and B's sender walk reaches D before A's receiver walk does: this is the order that
  triggers the bug. The test then solos S through the real `m_soloModel` and asserts that **every**
  channel in {S, A, B, D, E} is unmuted (lines 993-997). This answers the earlier REWORK note
  ("all intended audible upstream nodes, not only solo node").
- Feedback-cycle termination is still covered by `soloingAChannelInAFeedbackCycleTerminates`
  (`tests/src/core/MixerRoutingBackwardCompatTest.cpp:940-964`). It passed in every run below.

## Proof that the existing test catches the bug (this session)

The historical fix commit no longer reverse-applies cleanly (`include/Mixer.h` has moved on;
`git apply -R --check` gave `error: include/Mixer.h: patch does not apply`). So the old
behaviour was restored with a one-line mutation of the product code that makes both walks share
one visited set again: `src/core/Mixer.cpp:603` `receiverVisited.insert(this)` ->
`senderVisited.insert(this)`. The patch is saved as `logs/shared-visited-mutation.patch`.

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/review-4d50f628b.r1/logs`

| # | Command | EXIT |
|---|---------|------|
| 1 | `cmake --build build --target zene MixerRoutingBackwardCompatTest -j4 > logs/build-1.log 2>&1` | 0 |
| 2 | `cd build/tests && ctest -R MixerRoutingBackwardCompatTest --output-on-failure > logs/test-1.log 2>&1` | 0 (100% tests passed out of 1) |
| 3 | `git apply logs/shared-visited-mutation.patch` | 0 |
| 4 | `cmake --build build --target zene MixerRoutingBackwardCompatTest -j4 > logs/build-2.log 2>&1` (Mixer.cpp.o recompiled; build-2b.log rerun: nothing to rebuild) | 0 |
| 5 | `cd build/tests && ctest -R MixerRoutingBackwardCompatTest --output-on-failure > logs/test-2.log 2>&1` | **8** (RED) |
| 6 | `git apply -R logs/shared-visited-mutation.patch`; `git status --short` empty | 0 |
| 7 | `cmake --build build --target zene MixerRoutingBackwardCompatTest -j4 > logs/build-3.log 2>&1` | 0 |
| 8 | `cd build/tests && ctest -R MixerRoutingBackwardCompatTest --output-on-failure > logs/test-3.log 2>&1` | 0 (100% tests passed out of 1) |

RED output, `test-2.log`:
```
PASS   : MixerRoutingBackwardCompatTest::soloingAChannelInAFeedbackCycleTerminates()
FAIL!  : MixerRoutingBackwardCompatTest::aSoloReachesEveryUpstreamChannelThroughAMixedWalk() '!mixer->mixerChannel(ch)->m_muteModel.value()' returned FALSE. (channel 5 stayed muted under a solo of 1)
   Loc: [../../tests/src/core/MixerRoutingBackwardCompatTest.cpp(995)]
Totals: 19 passed, 1 failed, 0 skipped, 0 blacklisted, 751ms
```
Channel 5 is E, which is exactly the node the finding names. No other test function failed.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-review-4d50f628b > logs/gates-1.log 2>&1; echo EXIT=$?`
-> `EXIT=1`. **BLOCKED in this lane: the script never printed a table.** Its own baseline step
was refused by the environment guard:
```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
subprocess.CalledProcessError: ... returned non-zero exit status 97.
```
I did not work around the guard. This commit changes only this report (no product, test, header
or registration files), so the complexity, file-length and registration gates have no new items
to judge.

## Self-check

- Verdict with evidence: ALREADY-FIXED. File:line citations are above (`src/core/Mixer.cpp:545-619`,
  commit `133960a71a` is an ancestor of HEAD).
- Regression test fails without the fix and passes with it: yes. With the shared-visited
  mutation, ctest gave EXIT=8 (channel 5 stayed muted); with the code as it is, EXIT=0 (test-1, test-3).
- Deterministic: yes. The test is pure graph state with no timing, sleeps or threads.
- Fix at the cause and complete: both directional helpers and the single production entry point
  (`MixerStrip.cpp:462`) were checked. The no-arg overloads (`Mixer.cpp:569-574`, `593-598`)
  create fresh paired sets.
- Collateral damage: none. No code changes in this commit.
- Realtime: solo propagation runs on the control/GUI thread from the solo model change, not per
  period. Nothing changes here anyway.
- No control commands added. No undo change.
- Registration: no new or changed product files, so nothing to register.
- Gates: feature_check.py is blocked by the lane guard (see above), with EXIT=1 recorded verbatim.
- `git status` clean after the commit.
- Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> review-4d50f628b > logs/submit-1.log 2>&1`
  -> `EXIT=1`. Every row passes except `FAIL gates (feature_check.py)`, and that row fails only
  because of the bunny-guard refusal quoted under Gates. I cannot clear it from this lane without
  getting around the guard, which I am not allowed to do. That one item is BLOCKED on the tooling.
  The "?" items are answered in the bullets above: red/green exit codes 8/0; deterministic because
  it uses pure model state (`m_soloModel`/`m_muteModel` on a fixed five-channel graph), with no
  clock, sleep or thread; cause and siblings checked; no collateral damage because no code
  changes; ALREADY-FIXED evidence at `src/core/Mixer.cpp:545-619`.

Delegation: Haiku #1 built and ran MixerRoutingBackwardCompatTest green, then red under the
mutation patch, then green again, and reverted the patch (I checked test-1/2/3.log myself).
Haiku #2 ran feature_check.py and reported the guard refusal (I checked gates-1.log myself).
Sonnet and DeepSeek were not used: there was no code to write, because the fix and its test were
already on the branch.

## Other findings

- `feature_check.py` cannot run inside a Bunny lane, because its baseline `git checkout --detach`
  in `gate-baselines/tree` is blocked by bunny-guard (exit 97). The tooling owner needs to allow
  it or pre-warm the baseline.
