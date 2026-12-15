FALSE-POSITIVE

# Cluster new-p11-3: rejoin returns a stale session notice?

## Verdict

FALSE-POSITIVE. `CollabSession::join()` does not set `m_notice` itself, but the client it starts
does so **synchronously inside the same call**, before the reply is built. A successful join
therefore always answers with the new session's connecting notice; the previous session's notice
cannot reach `last_notice`. The behaviour the finding asks for ("set a connecting notice or clear
the previous notice before returning the new session state") is what the code already does.

## Evidence: the code

- `src/core/CollabSession.cpp:259` connects `CollabClient::notice` to `CollabSession::setNotice`
  before anything is started.
- `src/core/CollabSession.cpp:263` calls `m_client->join(invite, m_name)`; `:264` builds the reply
  from `state()` only after it returns.
- `src/core/CollabClient.cpp:138` — `CollabClient::join()`'s last statement before opening the
  socket is `setState(State::Connecting, QStringLiteral("connecting to %1")...)`: on every join,
  successful so far as the request is concerned.
- `src/core/CollabClient.cpp:110` — `setState()` writes the text and `emit notice(...)` in the same
  call. Both objects are created on the thread that handles the request (`ControlServer` starts no
  thread of its own: no `moveToThread` in `src/core/ControlServer.cpp`), so the default
  `AutoConnection` delivers directly, inside `CollabClient::join()`.
- `src/core/CollabSession.cpp:152-155` — `setNotice()` replaces `m_notice` and emits `changed()`.
- `src/core/CollabSession.cpp:316` — `state()` reports `m_notice` as `last_notice`, i.e. the field
  the finding is about is already the new session's notice when the reply is built.

The finding's premise — "it retains the previous session's notice until a new client notice
arrives" — is true of `join()`'s own lines, but the new client notice arrives *within* the call,
one line before `return ControlResult::success(state())`. `host()` (`:199`), `stop()` (`:209`) and
`leave()` (`:271`) each write their own notice because they have no client to speak for them;
`join()` has one, and `CollabClient` owns the connection-lifecycle text by design.

Nothing regressed here either: `git log -S'connecting to %1' -- src/core/CollabClient.cpp` returns
only `009f591b27` (the commit that introduced collaboration), so the connecting notice has been
emitted on every join since the feature landed. This is not an "already fixed" case; it was never
broken.

## Evidence: the built binary

`logs/notice-probe.py` drives the real `build/zene` over its control socket through exactly the
finding's sequence — host, stop, join; then leave, rejoin — and reads `last_notice` out of the
reply to `collab.join` itself. From `logs/probe-1.log` (EXIT=0, `0 problem(s)`):

```
[probe] after stop last_notice='stopped hosting; 0 peer(s) disconnected and the router mapping removed'
[probe] collab.join reply: mode='joined' last_notice='connecting to 127.0.0.1:41740'
[probe] after leave last_notice='left the session; the project stays open here as it was'
[probe] collab.join (rejoin) reply: mode='joined' last_notice='connecting to 127.0.0.1:41740'
```

Both the first join (after a hosting session was stopped) and the rejoin (after a leave) answer
with the connecting notice, not with the previous session's text. `build/zene` was up to date with
the tree (`build-3.log`: `[100%] Built target zene`, EXIT=0, nothing recompiled) and
`git status --porcelain` was empty when the probe ran.

A refused join cannot leak a stale notice either: `join()` returns `ControlResult::failure` /
`refused` before `m_mode` or `m_notice` change (`src/core/CollabSession.cpp:245-250`), and a
failure reply carries no `state()` object at all.

## Test matrix (paths checked for this finding)

| Path | What it does today | Evidence |
|---|---|---|
| Normal: host, stop, join | reply says `connecting to <host>:<port>` | `probe-1.log` (EXIT=0) |
| Normal: leave, join again (rejoin) | same connecting notice, never "left the session" | `probe-1.log` (EXIT=0) |
| Failure: invite that does not decode | `invalid_args` reply; mode stays idle, no state returned | `CollabPolicyTest::inviteRejectsDamage`, `inviteRejectsZeroPort` (ctest EXIT=0, `test-2.log`) |
| Failure: join while a session is open | `refused` "a session is already …", no state returned | `src/core/CollabSession.cpp:245` |
| Exhaustion / reconfiguration | none: a session holds no counted resource, and `resetToIdle()` drops the host, client, mapping and dispatcher before the next join | `src/core/CollabSession.cpp:158-172` |
| Audio thread | untouched: no process/render/play code in the finding or the evidence | no product change |
| Supported platforms | nothing platform-specific; the connecting notice is one `QStringLiteral` | `src/core/CollabClient.cpp:138` |

## Commands run (exact, with exit codes)

All output went to `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-3.r1/logs/`.

| # | Command | Log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target CollabPolicyTest -j4` | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R '^(CollabPolicyTest\|CollabTransportTest)$' --output-on-failure` | `test-1.log` | 8 — `CollabTransportTest` was **Not Run**: its binary had never been built in this tree (the gate is a missing executable, not a failing test) |
| 3 | `cmake --build build --target CollabTransportTest -j4` | `build-2.log` | 0 |
| 4 | `cd build/tests && ctest -R '^(CollabPolicyTest\|CollabTransportTest)$' --output-on-failure` | `test-2.log` | 0 — `CollabPolicyTest` Passed 0.17 s, `CollabTransportTest` Passed 12.94 s, `100% tests passed out of 2` |
| 5 | `cd tests && QT_QPA_PLATFORM=offscreen python3 /home/kruzzzzy/.config/kads/zene/state/runs/new-p11-3.r1/logs/notice-probe.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p11-3/build/zene` | `probe-1.log` | 0 — `[probe] 0 problem(s)` |
| 6 | `cmake --build build --target zene -j4` | `build-3.log` | 0 — nothing recompiled, so `build/zene` matches the tree |
| 7 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 — `RESULT: PASS` (8 gates) |

No product file was changed, so there is no red/green pair to report: the probe above was run
against the unmodified tree, and it is the demonstration that the finding's stated behaviour does
not occur.

## Self-check

- **ASK: the regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** Not applicable: there is no product change to revert. `submit_check.py` treats this as
  a claim-only closure ("claim-only closure: independent QA must verify its cited code/contract")
  precisely so a not-real verdict carries no red/green pair. The evidence is instead the probe's
  reply decode, quoted above from `probe-1.log` (EXIT=0).
- **ASK: the test is deterministic — no wall-clock timing, sleeps or races.** The measured step
  reads the reply to `collab.join` itself: `join()` computes `state()` before the reply is written
  (`src/core/CollabSession.cpp:263-264`), so the value is fixed by the time the client sees it.
  The probe's waits are setup only (the harness's bounded readiness and exit waits), never between
  the action and the assertion; nothing is polled after `collab.join`.
- **ASK: the fix is at the cause and complete — every caller and sibling checked.** No fix. The
  callers and siblings were checked anyway: `CollabSession::join` has one caller,
  `collabJoin` (`src/core/ControlCommandsCollab.cpp:99-109`); no other join/rejoin path exists for
  collaboration (a whole-tree search for "rejoin" with the fff grep tool finds only the
  routing-folder, MIDI-retro-capture and Link cases); `host`, `stop`
  and `leave` announce their own outcome (`src/core/CollabSession.cpp:199`, `:209`, `:271`), so
  join is the only transition whose notice comes from a collaborator — and it does.
- **ASK: no collateral damage.** Nothing changed, so no saved data, project file or other caller
  is affected. The collab family passes unmodified: `CollabPolicyTest` and `CollabTransportTest`,
  ctest EXIT=0 (`test-2.log`).
- **ASK: if the verdict is ALREADY-FIXED or FALSE-POSITIVE, the code (file:line) or the intended
  contract that shows it.** `src/core/CollabSession.cpp:259` (client notice connected) plus
  `:263-264` (join called, then the reply built from `state()`) plus
  `src/core/CollabClient.cpp:138` (the connecting notice is emitted inside `join()`) plus
  `src/core/CollabClient.cpp:110` (`setState` emits synchronously) plus
  `src/core/CollabSession.cpp:152-155` and `:316` (`setNotice` replaces `m_notice`; `state()`
  reports it as `last_notice`). Behaviour confirmed on the built binary in `probe-1.log`.

## Other findings

- `build/tests` had no `CollabTransportTest` binary in this worktree, so `ctest -R` reported it
  "Not Run" (EXIT=8) until I built it. That is a stale build tree, not a product defect; the test
  passes once built (`test-2.log`).
- The finding's `clef_tier` ("new:needs_context") and `confidence: low` match the outcome: the
  class-level premise is right, the observable behaviour is not.
