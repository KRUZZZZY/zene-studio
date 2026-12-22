FIXED

# Welcome updates the assigned peer ID and role without notifying the UI (cluster new-p17-253)

## Verdict: REAL

Before this change `src/core/CollabClient.cpp:259-263` was:

```cpp
void CollabClient::onWelcome(const QJsonObject& message)
{
	m_peerId = message.value(QStringLiteral("peer")).toInt();
	roleFromName(message.value(QStringLiteral("role")).toString(), &m_role);
}
```

No signal followed. The `Joined` notification had already gone out earlier, in `onEncrypted()`
(`src/core/CollabClient.cpp:197`, unchanged), with the invite's role. The consumers that re-read the
assigned values are wired exactly to that earlier signal: `CollabSession::join()` connects the client's
`stateChanged`/`notice` to its own `changed` (`src/core/CollabSession.cpp:257-259`), the panel refreshes on
`changed` (`src/gui/CollabPanel.cpp:158`), and `CollabSession::peerState()` publishes `role` and `peer_id`
from `m_client->role()` / `m_client->peerId()` (`src/core/CollabSession.cpp:305-310`). So a welcome assigning
a different role — or, in every normal join, the newly assigned peer id (`CollabHost::admit` sends it at
`src/core/CollabHost.cpp:276-277`) — left those readers showing the pre-welcome values until some unrelated
refresh. The sibling `onRole()` already does the right thing later in a session: it notifies via
`setState(m_state, ...)` at `src/core/CollabClient.cpp:328-334` (post-fix numbering).

## Fix, at the cause

`src/core/CollabClient.cpp:259-266`: after applying the welcome's peer id and role, emit `stateChanged()` —
the signal existing listeners already re-read `peerId()`/`role()` on, so no header change and no new signal
that `CollabSession` would also have to be wired to. The emission is unconditional: the peer id is assigned
on every welcome (0 → host-assigned), and an unrecognised role name leaves `m_role` untouched
(`include/CollabPolicy.h:53-54`) while the peer id still changed. The notice text is left alone (unlike
`onRole`, welcome is not a role promotion to announce).

Siblings checked — every other mutation of `m_role`/`m_peerId` in `src/core/CollabClient.cpp`:
`join()` sets `m_role = invite.role` (line 118) before `setState(State::Connecting, ...)` (line 138);
`leave()` sets `m_peerId = 0` (line 170) before `setState(State::Idle, ...)` when not already idle
(line 171) — a non-zero peer id only exists in Joined/Failed, both ≠ Idle, so it is always announced;
`onRole()` notifies as above. `onWelcome` was the only silent mutation.

## Regression test

`tests/src/core/CollabTransportTest.cpp:378` (declaration) and `:504-529`,
`lifecycleWelcomeNotifiesAssignedPeerAndRole`. It uses the file's existing
`CollabClientTestAccess` seam (`pretendJoined` + `deliverFrame`, `:98-114`): a joined client is handed
welcome frames synchronously through `onMessage` → backlog → `dispatch` → `onWelcome`, with a `QSignalSpy`
on `stateChanged`. Three cases: (1) welcome assigns peer 7 / viewer — `peerId()`, `role()` and exactly one
`stateChanged`; (2) welcome reassigns peer 8 with the same role — still exactly one `stateChanged`;
(3) welcome with an unrecognised role assigns peer 9 — role unchanged, still exactly one `stateChanged`.
The `lifecycle*` prefix keeps `init()` (`CollabTransportTestParts1.h:32`) from needing a TLS host, matching
the three existing lifecycle cases. No skip added.

## Test matrix

| Path | What is exercised | Result |
|---|---|---|
| Normal | welcome with a different role (viewer vs the client's editor default) and peer id 7 | RED at base, PASS with fix |
| Peer-id-only | second welcome, same role, peer id 7 → 8 | notified; covered by the same test |
| Failure | welcome with an unrecognised role name: peer id 9 assigned, role kept | notified, role untouched; covered by the same test |
| Exhaustion | no limit, pool or counter involved; a repeated welcome is just another assignment | covered by cases 2–3; not applicable beyond that |
| Audio thread | `src/core/CollabClient.cpp` is the session/network layer; the change is one signal emission on the client's thread. No process/render/mixer file in the diff | `git diff --stat` below |
| Platforms | `emit stateChanged()` and `QSignalSpy`: Qt 5.15 and Qt 6; no new include, no header change | builds here with Qt 6.12.0 |
| Siblings | all `m_role`/`m_peerId` mutations audited above; only `onWelcome` was silent | consistent |

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-253.r1/logs/`. Every command below was run
unpiped with its exit captured (`; echo EXIT=$?`).

| # | Command | Log | Exit |
|---|---|---|---|
| 1 | `cmake --build build --target CollabTransportTest -j4` (test added, product at base) | `build-1.log` | 0 |
| 2 | `ctest -R CollabTransportTest --output-on-failure` from `build/tests` (RED) | `test-1-red.log` | **8** — `FAIL! ... lifecycleWelcomeNotifiesAssignedPeerAndRole() ... Actual (stateChanged.size()): 0, Expected (1)`, Loc `CollabTransportTest.cpp(513)`; other 48 tests passed |
| 3 | `cmake --build build --target CollabTransportTest -j4` (fix applied) | `build-2.log` | 0 |
| 4 | `ctest -R CollabTransportTest --output-on-failure` from `build/tests` | `test-2-green.log` | 0 |
| 5 | `git diff -- src/core/CollabClient.cpp > logs/fix.patch && git apply -R logs/fix.patch` | — | 0 |
| 6 | `cmake --build build --target CollabTransportTest -j4` (product reverted) | `build-3-reverted.log` | 0 |
| 7 | `ctest -R CollabTransportTest --output-on-failure` from `build/tests` (without fix) | `test-3-without-fix.log` | **8** — same FAIL at `CollabTransportTest.cpp(513)`, `stateChanged.size(): 0` |
| 8 | `git apply logs/fix.patch` | — | 0 |
| 9 | `cmake --build build --target CollabTransportTest -j4` (fix restored) | `build-4-restored.log` | 0 |
| 10 | `ctest -R CollabTransportTest --output-on-failure` from `build/tests` (with fix) | `test-4-with-fix.log` | 0 |
| 11 | `cmake --build build --target zene -j4` | `build-5-zene.log` | 0 |
| 12 | `cmake --build build --target CollabPolicyTest CollabPanelTest ControlCollab -j4` | `build-6-collab-family.log` | 2 — `ControlCollab` is not a target (it is a python ctest entry over the `zene` binary, `tests/CMakeLists.txt:11047-11056`); the other two targets built |
| 13 | `ctest -R Collab --output-on-failure` from `build/tests` (CollabPolicyTest, CollabTransportTest, CollabPanelTest, ControlCollab — 4/4 passed) | `test-6-collab-family.log` | 0 |
| 14 | `python3 .../qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 — all 8 gates PASS, `RESULT: PASS` |

TLS is available in this build (`ZENE_HAVE_COLLAB`), so the network cases in `CollabTransportTest` ran for
real rather than being compiled out (#2/#4/#7/#10/#13). `config` note: no `LMMS_PLUGIN_DIR` was set in any run.

## Gates

```
feature-check kads-new-p17-253 (base c0482f9ec, 2 changed files; logs in .../build/feature-check)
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

(`logs/feature-check-1.log`, run before this report existed). Re-run over the committed tree including
this report: `logs/feature-check-2.log` (3 changed files), EXIT=0, all 8 gates PASS again.
No new product file was created, and no header changed. `src/core/CollabClient.cpp` and
`tests/src/core/CollabTransportTest.cpp` were already registered (`tests/fork-sources.txt` /
`tests/upstream-modifications.txt`); the fork-sources and all-sources gates passing is the evidence, so no
registration line was added or duplicated.

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Yes, seen this session twice. First RED/GREEN: `test-1-red.log` exit **8** (FAIL at
`CollabTransportTest.cpp(513)`, `stateChanged.size(): 0`) before the fix, `test-2-green.log` exit **0**
after. The revert proof: `git diff -- src/core/CollabClient.cpp > logs/fix.patch && git apply -R
logs/fix.patch` → `EXIT=0`; rebuild `build-3-reverted.log` → `EXIT=0`; `ctest -R CollabTransportTest` →
`test-3-without-fix.log` **EXIT=8** with the identical FAIL line. `git apply logs/fix.patch` → `EXIT=0`;
rebuild `build-4-restored.log` → `EXIT=0`; `ctest` → `test-4-with-fix.log` **EXIT=0**. The full
`CollabTransportTest` (49 cases incl. the new one) passes with the fix; the other 48 also passed in the RED
runs, so the failure is specific to the new assertion.

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
uses).**
No `QTRY_*`, no timer, no socket, no thread. It drives the client's receive path by hand through the
existing `CollabClientTestAccess` seam in the same test file: `pretendJoined()` sets the joined state
directly (`tests/src/core/CollabTransportTest.cpp:98-101`) and `deliverFrame()` calls `onMessage`
synchronously (`:111-114`), which drains the backlog inline at loop level ≤ 1, so `onWelcome` has run —
and any `stateChanged` has been recorded by the `QSignalSpy` — before the next statement. Injected values
are the three welcome JSON objects (peer 7/viewer, peer 8/viewer, peer 9/bogus). The `lifecycle*` name
keeps `init()` from requiring a TLS host (`CollabTransportTestParts1.h:32`). Local TSan does not run on
this box; no race is introduced — the emission happens on the same thread that mutates the fields, under
the same conditions as every other signal in this class.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and
stays consistent.**
The cause is the silent mutation in `onWelcome` itself; the fix emits there, where the fields change.
All mutations of `m_peerId`/`m_role` were audited (see "Siblings checked" above): `join()` (announced by
`setState(State::Connecting)`), `leave()` (announced by `setState(State::Idle)` whenever a peer id could
be non-zero), and `onRole()` (announced via `setState(m_state, "the host made you a ...")`) already
notify; `onWelcome` was the only gap. Choosing the pre-existing `stateChanged` signal — rather than a new
dedicated signal — keeps the one real consumer chain consistent without a header change:
`CollabSession` already forwards `stateChanged` to `changed` (`src/core/CollabSession.cpp:257`), and the
panel already refreshes from it. No caller of `onWelcome` exists outside `dispatch()`'s handler table
(`src/core/CollabClient.cpp:250`), and `dispatch` is only reached for joined sessions
(`onMessage`/`drainBacklog` gates), so the extra emission can only occur mid-session. No header changed,
so no other target needed a rebuild for that reason; `zene`, `CollabTransportTest`, `CollabPolicyTest`
and `CollabPanelTest` were rebuilt anyway (§11–13).

**? No collateral damage: old projects and saved data still load as before, and any limit or check you
added does not hit other callers that legitimately exceed it.**
No limit or check was added; no file format, project data or persisted state is touched — the diff is one
signal emission in `src/core/CollabClient.cpp` plus the test. `stateChanged` listeners re-read state
idempotently (`CollabSession::changed` → panel `refresh()`), and the extra emission only occurs on a
welcome frame a real host sends exactly once per join (`CollabHost::admit`,
`src/core/CollabHost.cpp:276-277`). The collab family (`ctest -R Collab`, 4/4 passed, `test-6-collab-family.log`,
EXIT=0) covers join/snapshot/broadcast/role-binding round-trips, the panel, and the `zene`-binary control
path with the fix in place, and `zene` itself builds (EXIT=0, `build-5-zene.log`).

**? Realtime, undo and commands: nothing new on the audio thread; undo is one honest step; no control
command added.**
`CollabClient` runs on the GUI/session thread (socket callbacks and the backlog drain timer); nothing in
the diff touches process/render code, allocates on an audio path, or locks. No control command was added
or changed, so `ControlCommandsSnapshot` is unaffected, and no undo step is created or merged — a
`stateChanged` emission carries no project edit.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
that shows it.**
Not applicable: the verdict is REAL. Evidence: the pre-fix `onWelcome` at `src/core/CollabClient.cpp:259-263`
mutated both fields with no emission, the announcing `setState(State::Joined, ...)` sits earlier in
`onEncrypted()` at line 197, and the measured RED run fails at `stateChanged.size(): 0`
(`test-3-without-fix.log`).

## Other findings

None. (Adjacent observation, not a defect fixed here: `onClosed`/`onBye` clear the peer list and announce
via `peersChanged` + `setState(State::Failed, ...)` but do not reset `m_peerId` to 0 — `peerState()` can
therefore still report the last assigned id after a disconnect. That reporting behaviour predates this
finding, is outside its scope, and was left unchanged.)
