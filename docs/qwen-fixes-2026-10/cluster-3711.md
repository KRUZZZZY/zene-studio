ALREADY-FIXED

# Cluster 3711: "Restarting a zombified JACK client reuses stale port pointers"

## Verdict

The defect was real, and it is already fixed on this branch. Commit `d00cec7810`
("fix(audio): reset JACK ports after client shutdown (cluster 3711)") is an ancestor of
HEAD (`git merge-base --is-ancestor d00cec7810 HEAD` printed ANCESTOR). No product code was
changed in this session.

## Evidence (read this session)

- `src/core/audio/AudioJack.cpp:175-177`: `initJackClient()` begins with
  `clearPortState(m_outputPorts, m_inputPorts, m_tempOutBufs);`, before it opens the new client
  (`:184`) and before any `m_outputPorts.push_back` (`:229`) or `m_inputPorts.push_back` (`:240`).
- `src/core/audio/AudioJack.cpp:255-262`: `clearPortState` clears the output ports, the input ports
  and the temp output buffer pointers.
- `src/core/audio/AudioJack.cpp:139-141`: `restartAfterZombified()` restarts through
  `initJackClient()`, so the restart path passes through the clear. The constructor path does too,
  and clearing empty vectors changes nothing.
- `src/core/audio/AudioJack.cpp:247`: `m_tempOutBufs.assign(m_outputPorts.size(), nullptr)` sizes the
  buffer list from the fresh port list, so `processCallback` (`:445-448`, `:491-496`) indexes only
  the new client's ports after a restart.
- Realtime: the clear runs in `initJackClient()` on the GUI thread (via the `zombified` signal slot).
  It adds nothing to `processCallback`. `shutdownCallback` (`:527-532`) is unchanged.
- Test: `tests/src/core/AudioJackPortRestartTest.cpp:40-56` seeds stale output ports, input ports
  and buffers, calls `AudioJack::clearPortState`, and checks that all three are empty. It is
  registered in `tests/CMakeLists.txt:1892` and `:9303`, `tests/fork-sources.txt:2781` and
  `tests/upstream-modifications.txt:2144-2145`.

## Commands (copied from the logs)

- `cmake --build build --target AudioJackPortRestartTest -j4 > logs/build-1.log 2>&1` gave EXIT=0
  (`Built target AudioJackPortRestartTest`).
- `cd build/tests && ctest -R AudioJackPortRestartTest --output-on-failure > logs/test-1.log 2>&1`
  gave EXIT=0 (`1/1 Test #702: AudioJackPortRestartTest ... Passed`, `100% tests passed out of 1`).

## Limits of the evidence

- I did not run the red/green revert proof (step 4b), because there is no new fix to revert. The
  existing test calls the `clearPortState` helper directly. It therefore proves the helper clears
  all three lists. It would not fail if someone deleted the helper's call from `initJackClient()`,
  because that needs a live JACK server. This was not verified here.
- I did not run a live JACK shutdown and restart. JACK availability on this machine was not checked.

## Other findings

- The second test, `setupWidgetOpensAndClosesItsClientEachTime`, is a contract check and says so in
  its own comment. It is not a regression proof.

Delegation: Haiku built `AudioJackPortRestartTest` and ran its ctest. I read the exit codes and the
summary lines in the logs myself.

## Self-check

- Regression test fails with the change reverted and passes with it: not run. The verdict is
  ALREADY-FIXED and this session made no product change, so there was nothing to revert. Only the
  passing run is evidenced (`logs/test-1.log`, EXIT=0, test #702 Passed). The existing test would
  fail if the helper stopped clearing the lists. I did not run that revert. The test does not cover
  a deletion of the helper's call from `initJackClient()`.
- Deterministic: yes. `AudioJackPortRestartTest.cpp:40-56` uses seeded sentinel pointers
  (`uintptr_t` 1, 2 and 3) and calls the static `clearPortState`. It uses no clock, sleep, thread or
  JACK server. The second test uses `JackNoStartServer`, so it does not depend on whether a server
  is running.
- Complete and at the cause: the only `push_back` sites for the port vectors are
  `AudioJack.cpp:229` and `:240`, both inside `initJackClient()`, which clears first at `:177`.
  Its callers are the constructor and `restartAfterZombified()` (`:141`). The setup widget opens its
  own client and never touches these members.
- No collateral damage: the clear applies to vectors that are empty on first construction, so
  first-start behaviour is unchanged. No saved-data format, command or limit is touched. Nothing
  was added to the audio thread.
- ALREADY-FIXED evidence: `src/core/audio/AudioJack.cpp:177` (the clear call) and `:255-262` (the
  helper), added by commit `d00cec7810`, an ancestor of HEAD.
