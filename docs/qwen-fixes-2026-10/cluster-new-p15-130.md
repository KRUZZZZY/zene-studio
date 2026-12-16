FIXED

# cluster new-p15-130 — Switching from group solo to channel solo loses the prior mute state

## Verdict

REAL, fixed. Solo a VCA group, then solo a channel, then clear the channel
solo: channels the group solo had muted stayed muted (and a member the group
solo had force-unmuted stayed unmuted) with no solo active to restore them.

## Evidence (pre-fix code)

- `src/core/Mixer.cpp` `Mixer::activateSolo()` saved every channel's current
  mute into `m_muteBeforeSolo` and muted it; `deactivateSolo()` restored from
  that snapshot. Whoever calls `activateSolo()` must therefore end the
  previous solo owner first, or the snapshot is overwritten with the already
  solo-muted state.
- `Mixer::applyGroupSolo(group, true)` called `activateSolo()`, force-unmuted
  the members, set `m_lastSoloed = -1` and `m_soloingGroup = group`
  (pre-fix `src/core/Mixer.cpp:1421-1434`).
- `Mixer::toggledSolo()` then ran on the next channel-solo change: it cleared
  `m_soloingGroup = nullptr` **without** `deactivateSolo()` (pre-fix
  `src/core/Mixer.cpp:1216-1217`), and because a group solo leaves
  `m_lastSoloed == -1`, `resetSolo` was false, so it went straight to
  `activateSolo()` — overwriting every `m_muteBeforeSolo` with the
  group-solo-muted state. Clearing the channel solo afterwards called
  `deactivateSolo()`, which dutifully restored that corrupted snapshot.

## Fix (smallest correct change, at the cause)

End and restore the previous solo owner before any `activateSolo()`:

1. `src/core/Mixer.cpp:1222-1226` (`Mixer::toggledSolo`): if a group solo is
   active, clear `m_soloingGroup` **and** call `deactivateSolo()` first. This
   is the reported path (exclusive mode), and it runs before the additive
   branch too, so `applyAdditiveSolo()` then snapshots the restored mutes.
2. `src/core/MixerStrip.cpp:471-477` (`Mixer::applyAdditiveSolo`): capture the
   group owner before clearing it and `deactivateSolo()` when either a
   channel solo (`m_lastSoloed != -1`, pre-existing) or a group solo owns the
   mute state. Covers the direct caller (`Mixer::deleteChannel` re-deriving
   an additive solo) that does not pass through `toggledSolo()`.
3. `src/core/Mixer.cpp:1435-1439` (`Mixer::applyGroupSolo`, the reverse
   switch): before `activateSolo()`, `deactivateSolo()` when a channel solo
   owns the mutes (`m_lastSoloed != -1`) or this same group re-enters
   (`m_soloingGroup == group`). Group→group was already handled by clearing
   the other group's flag (its handler deactivates); channel→group had the
   identical overwrite bug and is fixed the same way.

All `activateSolo()` callers were enumerated and checked: `toggledSolo`
(exclusive), `applyGroupSolo`, `applyAdditiveSolo` — those three are the fix
sites. The guards test the *owner* pointers/counters before restoring, so a
spurious restore with no solo ever activated cannot unmute legitimately
muted channels (`m_muteBeforeSolo` defaults to false).

No header changed, no control command added, no saved-data format touched
(`m_muteBeforeSolo` remains the same transient snapshot; the vca solo
checkpoint that also captures it is unchanged). The added code runs only in
the existing control-thread solo handlers and calls the existing
`deactivateSolo()`; nothing new allocates, locks, waits or logs on the audio
thread. Undo is unchanged: solo remains model writes through the same
handlers, no new step. Local TSan does not run on this box; the change adds
no shared state and stays on the thread that already owned these handlers.

## Test matrix

Existing file `tests/src/core/VcaGroupTest.cpp` (the VCA/group-solo area).
Helpers `kPreSoloMutes`/`applyPreSoloMutes`/`preSoloMuteMismatch` set a
known pre-solo pattern — channel 1 (non-member) and channel 6 (member)
muted, the rest audible — so both loss directions are caught (a channel
wrongly muted and a force-unmuted member wrongly left audible).

- Normal/failure, reported path: `groupSoloThenChannelSoloRestoresPreSoloMutes`
  — group solo (members audible, non-members muted), exclusive channel solo
  on ch3, clear it, assert the exact pre-solo pattern.
- Reconfiguration path: `groupSoloThenAdditiveChannelSoloRestoresPreSoloMutes`
  — same switch with additive solo mode on (`mixerstrip::setAdditiveSolo`,
  restored to exclusive before the assertions; no sleeps/timing anywhere).
- Exhaustion/reverse path: `channelSoloThenGroupSoloRestoresPreSoloMutes` —
  channel solo on ch3, then group solo, then clear both, assert the pattern.
- Audio-thread constraint: the existing
  `theVcaMultiplyOnTheAudioPathAllocatesNothing` in the same suite still
  passes (0 allocations).
- Supported-platform/build: C++20, no new API; `zene` target rebuilt clean.

RED (before the fix, `test-1.log`, EXIT=8): all three new tests fail with
the predicted stolen mutes, e.g. `group solo -> channel solo -> clear did
not restore the pre-solo mutes: ch3(muted=1,want=0) ch5(muted=1,want=0)
ch6(muted=0,want=1) ch7(muted=1,want=0) ch8(muted=1,want=0)`; the other 17
tests in the suite pass. GREEN after the fix: all pass.

## Commands and EXIT codes (logs in the run log folder)

Working dir `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-130`;
ctest run from `build/tests`. No command's exit code was piped.

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target VcaGroupTest -j4 > .../logs/build-1.log 2>&1` | 0 |
| RED run | `ctest -R '^VcaGroupTest$' --output-on-failure > .../logs/test-1.log 2>&1` | 8 |
| GREEN build | `cmake --build build --target VcaGroupTest -j4 > .../logs/build-2.log 2>&1` | 0 |
| GREEN run | `ctest -R '^VcaGroupTest$' --output-on-failure > .../logs/test-2.log 2>&1` | 0 |
| Family build | `cmake --build build --target MixerStripTest ControlVcaCommandsTest -j4 > .../logs/build-3.log 2>&1` | 0 |
| Family run | `ctest -R '^(MixerStripTest\|ControlVcaCommandsTest)$' --output-on-failure > .../logs/test-3.log 2>&1` | 0 |
| 4b reverse patch | `git diff -- src/core/Mixer.cpp src/core/MixerStrip.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 |
| 4b rebuild (no fix) | `cmake --build build --target VcaGroupTest -j4 > .../logs/build-4.log 2>&1` | 0 |
| 4b run (no fix) | `ctest -R '^VcaGroupTest$' --output-on-failure > .../logs/test-4.log 2>&1` | 8 |
| 4b re-apply | `git apply .../logs/fix.patch` | 0 |
| 4b rebuild (fix) | `cmake --build build --target VcaGroupTest -j4 > .../logs/build-5.log 2>&1` | 0 |
| 4b run (fix) | `ctest -R '^VcaGroupTest$' --output-on-failure > .../logs/test-5.log 2>&1` | 0 |
| zene rebuild | `cmake --build build --target zene MixerStripTest ControlVcaCommandsTest -j4 > .../logs/build-6.log 2>&1` | 0 |
| Family re-run | `ctest -R '^(VcaGroupTest\|MixerStripTest\|ControlVcaCommandsTest)$' --output-on-failure > .../logs/test-6.log 2>&1` | 0 |
| Gates (pre-ledger) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1` | 0 (RESULT: PASS) |
| Gates (final) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-2.log 2>&1` | 0 (RESULT: PASS) |

Registration: appended reason lines for `src/core/Mixer.cpp` and
`tests/src/core/VcaGroupTest.cpp` to `tests/upstream-modifications.txt`
(file ends with a newline). `src/core/MixerStrip.cpp` is a fork-sources
product file with no upstream-ledger entry (as before); the registration
gates pass without one.

## Self-check

- REAL, not already-fixed/false-positive: pre-fix `src/core/Mixer.cpp:1216-1217`
  cleared `m_soloingGroup` with no restore, while `activateSolo()` at
  `:1185` overwrites `m_muteBeforeSolo`; RED run `test-1.log` EXIT=8 shows
  the exact predicted corruption in all three switching directions.
- Regression test fails without the fix and passes with it: 4b sequence
  above — `test-4.log` EXIT=8 with the product patch reversed,
  `test-5.log` EXIT=0 with it re-applied. No sleeps, no wall-clock, no
  skips added (`QVERIFY` only; no `QSKIP`/`QEXPECT_FAIL`).
- Siblings checked: every `activateSolo()` caller (exclusive channel solo,
  group solo, additive solo incl. the `deleteChannel` direct caller) now
  restores the previous owner first; group→group already did.
- No collateral damage: saved projects load as before (no format change);
  no existing check weakened; `MixerStripTest` and `ControlVcaCommandsTest`
  (the `vca.set_solo` command path through `applyGroupSolo`) pass.
- Realtime/undo/commands: no new audio-thread work, no new control
  commands, undo unchanged (same model writes, same handlers).
- Gates: `feature_check.py` RESULT: PASS, EXIT=0 (`gates-2.log`), including
  complexity (no new item over target) and file-length on the new code.
- The ALREADY-FIXED/FALSE-POSITIVE evidence item does not apply: the
  verdict is FIXED and the bug is demonstrated by the reversed-patch
  failures above.

## Other findings

- Pre-existing, not changed here: `Mixer::clearVcaGroups()` deletes the
  groups without clearing `m_soloingGroup`, so clearing the mixer (or
  deleting the soloing group) during an active group solo leaves a dangling
  owner pointer (only ever pointer-compared by the solo paths; observed
  while reading the neighbours, left for its own fix).
- Pre-existing, not changed here: a channel created during a group solo is
  not muted by `createChannel()` (`m_lastSoloed == -1` under a group solo).
