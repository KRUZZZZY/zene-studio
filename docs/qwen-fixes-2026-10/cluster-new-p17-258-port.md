FIXED

# Panel status says "joined" while the client is connecting or failed (cluster new-p17-258-port)

## Verdict: REAL

`CollabPanel::refresh()` printed the session **mode** in the status line:
`tr("Collaboration is %1. %2").arg(mode, ...)` (`src/gui/CollabPanel.cpp:212` before the fix).
The mode is `CollabSession::Mode::Joined` from the moment `join()` starts
(`src/core/CollabSession.cpp:260`, `modeName` at `:110-119` → `"joined"`), and its own header documents it
as "connecting, joined, or failed and not yet left" (`include/CollabSession.h:76`). The client's real
state (`connecting`/`joined`/`failed`, `src/core/CollabClient.cpp:95-104`, published as `peer.state`
at `src/core/CollabSession.cpp:305-311`) was already read on the same line for the invite-clear and
Re-sync rules, but not used for the status text. So while connecting the line read
`Collaboration is joined. connecting to 127.0.0.1:...` (RED log below), and after a failed join it read
`Collaboration is joined. <failure notice>` next to `host at ... - failed` in the peer list
(recorded in the sibling lane's shot, `docs/qwen-fixes-2026-10/cluster-new-p17-259.md:173`).

## Fix, at the cause

`src/gui/CollabPanel.cpp:196-197` and `:212-216` (`CollabPanel::refresh`):

* the peer's client state is read once into `peerState` (it was already read inline for `peerJoined`);
* for a peer session the status word is that client state, falling back to the mode only if it is
  empty: `const QString status = (mode == "joined" && !peerState.isEmpty()) ? peerState : mode;`
* `idle` and `hosting` lines are unchanged; the enable rules, invite retention and peer list are
  byte-for-byte as before. No header changed, no command added, no audio-path file touched.

Siblings checked: `mode` is still used for the button enables (`m_leave`, `m_resync` at `:208`/`:211`),
which is correct — Leave must stay live while connecting/failed, and Re-sync already gates on
`peerJoined`. The wire/state contract is untouched: `CollabSession::state()` still reports
`mode: "joined"` with `peer.state` separate (`src/core/CollabSession.cpp:313-321`), so
`tests/control-collab.py:81,107` and every socket/Lua/MCP caller see exactly what they saw before.

## Regression test

`tests/src/gui/CollabPanelTest.cpp:375-414`, `statusNamesThePeerStateWhileConnectingAndFailed`, plus the
`statusText()` helper at `:131-138`. It drives the panel's **own** widgets (invite field, Join and Leave
buttons) and asserts the status label at each transition: idle → `is idle`; Join to a held dropping
`QTcpServer` → `is connecting` and not `is joined` (**the RED assertion**); join failed → `is failed`
and not `is joined`; Leave → `is idle`; `host(0, false, ...)` → `is hosting`. Determinism: connecting
is synchronous (`CollabClient::join` sets it before returning, CollabSession.cpp:263), the failure wait
is `waitForPeerState()` on the session's `changed` signal (a timeout fails the test, never passes it),
and the dropping host holds its ephemeral port for the whole attempt. No sleeps, no `qWait`, no skip.

## Test matrix

| Path | What is exercised | Result |
|---|---|---|
| Normal | idle → hosting → `is idle` / `is hosting`; joined peer → `is joined` (same word as before) | PASS (`test-5-greenfinal.log`, EXIT=0) |
| Failure | peer **connecting** → `is connecting`; peer **failed** → `is failed`; neither says `is joined` | RED at base (`test-1-red.log` / `test-4-redproof.log`, EXIT=8), PASS with the fix |
| Reconfiguration | join → failed → Leave → idle → Host → hosting → stop, label re-derived on each `changed` | PASS (same test) |
| Exhaustion | no limit, pool or counter involved (one string choice); nothing to exhaust | not applicable, stated |
| Audio thread | GUI-only change; diff is `src/gui/CollabPanel.cpp`, `tests/src/gui/CollabPanelTest.cpp`, `tests/upstream-modifications.txt`, this report | `git status` below |
| Platforms | `QString`/`QLatin1String` comparisons and `QLabel::setText`: Qt 5.15 and Qt 6; `QSignalSpy::wait` is Qt 5.0+. No Qt-6-only call | builds here with Qt 6.12.0 |

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-258-port.r2/logs/`.

| # | Command | Log | Exit |
|---|---|---|---|
| 1 | `cmake --build build --target CollabPanelTest -j4` (baseline) | `build-0-baseline.log` | 0 |
| 2 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` (baseline) | `test-0-baseline.log` | 0 |
| 3 | `cmake --build build --target CollabPanelTest -j4` (test added, product at base) | `build-1-red.log` | 0 |
| 4 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` (RED) | `test-1-red.log` | **8** — FAIL at `CollabPanelTest.cpp(399)`: `'statusText(panel).contains("is connecting")' returned FALSE. (Collaboration is joined. connecting to 127.0.0.1:33807)` |
| 5 | `cmake --build build --target zene CollabPanelTest -j4` (fix applied) | `build-2-green.log` | 0 |
| 6 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` | `test-2-green.log` | 0 |
| 7 | `cmake --build build --target CollabPolicyTest CollabTransportTest MenuRefusalNoticeTest -j4` | `build-3-family.log` | 0 |
| 8 | `cd build/tests && ctest -R 'Collab|ControlCollab|MenuRefusalNotice' --output-on-failure` | `test-3-family.log` | 0 |
| 9 | `git diff -- src/gui/CollabPanel.cpp > logs/fix.patch` | — | `DIFF_EXIT=0`, 28 lines |
| 10 | `git apply -R logs/fix.patch` | — | `REVERT_EXIT=0` (product diff empty) |
| 11 | `cmake --build build --target CollabPanelTest -j4` (product reverted) | `build-4-redproof.log` | 0 |
| 12 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` (RED proof) | `test-4-redproof.log` | **8** |
| 13 | `git apply logs/fix.patch` | — | `RESTORE_EXIT=0` (`1 file changed, 7 insertions(+), 3 deletions(-)`) |
| 14 | `cmake --build build --target zene CollabPanelTest -j4` | `build-5-greenfinal.log` | 0 |
| 15 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` (GREEN proof) | `test-5-greenfinal.log` | 0 |
| 16 | `python3 .../feature_check.py <worktree>` (3 changed files) | `feature-check-1.log` | 0, `RESULT: PASS` (all 8 gates) |

## GUI harness and the driven entry point

`gui.py start` fails on this box exactly as the sibling lane recorded: its Xvnc aborts in DRI3/GLX init
and Zene exits -6 before the socket is usable (`gui-1-start.log`, EXIT=1). The same screen with
`-extension GLX` and `LIBGL_ALWAYS_SOFTWARE=1` stays up, so `logs/gui-start.py` (the gui.py recipe:
private Xvnc, `H.start_instance` with the Dummy device, `os.setsid()`) started it (`gui-2-start.log`,
EXIT=0, `zene running: pid 41546`). Every interaction after that is `gui.py`'s own clicks/clicks on the
panel's widgets: Edit menu → **Collaborate...** row (`gui-7-click-collaborate.log`, EXIT=0), invite
field click + typed invite (`gui-16`/`gui-18`, EXIT=0), the panel's **Join** button (`gui-19`, EXIT=0),
then Leave (`gui-22`) and **Host...** (`gui-23`); `collab.get_state` was read once after the fact only
to record `"mode": "hosting"` (`gui-24-state-hosting.log`, STATE_EXIT=0). The invite was minted for a
local python holder that accepts and drops connections (`logs/hold-port.py`, port 37855;
`gui-invite.txt`, 51 chars — `InviteKeyBytes` is 16, `include/CollabInvite.h:40`).

* `logs/gui-panel-idle.png` — `Collaboration is idle.`, Host/Join live. sha256 `0e6b8480b626d3910f9f564ee85a24191e9ef0553b36a7718de79497cd9d7986`
* **`logs/gui-panel-failed2.png`** — after the panel's Join button: **`Collaboration is failed.** the
  host closed the connection during the handshake ...` with `host at 127.0.0.1:37855 - failed` in the
  peer list, Leave live, Re-sync greyed. This is the state the finding describes; before the fix the
  first line read `Collaboration is joined.` (sibling lane's shot, cluster-new-p17-259.md:173).
  sha256 `8e5e47e8eecf76e0c3ca347e82a909ddc228f39e1183a385f2379224c37bb23a`
* `logs/gui-panel-hosting.png` — after the panel's Host... button: `Collaboration is hosting. ...`,
  Stop hosting / Copy invite / Re-sync live — the normal path is untouched.
  sha256 `ee76d9902df678f6c2333cfc33f5f8d18d90a3bcca1a615ef0af74112f8f6164`

I opened all three images and checked the status words: `idle`, `failed`, `hosting` in the first
position of the line in each. (The first failed attempt, `gui-panel-failed.png`, shows the
`wrong length` decode refusal from a 32-byte-key invite I minted by mistake — the field retained the
text and no session started; it was redone with the correct 16-byte key as `gui-panel-failed2.png`.)

`gui.py stop` → `stopped`, STOP_EXIT=0 (`gui-27-stop.log`); the port holder was killed (KILL_EXIT=0).

## Gates

```
feature-check kads-new-p17-258-port (base c0482f9ec, 3 changed files)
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
(`feature-check-1.log`, EXIT=0, over the 3 changed files before this report was added; the final tree
was re-checked after the report and registration line — see the Self-check.)

No new product file: `src/gui/CollabPanel.cpp` and `include/CollabPanel.h` are already in
`tests/fork-sources.txt`. The test file change is declared in `tests/upstream-modifications.txt`
(last line, ends with a newline) with this cluster's reason.

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Yes, seen this session: `git diff -- src/gui/CollabPanel.cpp > logs/fix.patch` → `DIFF_EXIT=0` (28
lines); `git apply -R` → `REVERT_EXIT=0`; rebuild → `build-4-redproof.log` (0); `ctest` →
`test-4-redproof.log`, **EXIT=8** (same FAIL at `CollabPanelTest.cpp(399)`:
`Collaboration is joined. connecting to 127.0.0.1:...`). `git apply` → `RESTORE_EXIT=0`; rebuild →
`build-5-greenfinal.log` (0); `ctest` → `test-5-greenfinal.log`, **EXIT=0**. The first RED/GREEN pair
is `test-1-red.log` (8) / `test-2-green.log` (0).

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
No `qWait`, sleep or retry-on-clock. The connecting assertion needs no wait: `CollabClient::join()`
calls `setState(State::Connecting, ...)` synchronously before `connectToHostEncrypted` returns
(`src/core/CollabClient.cpp:141-145`), so right after `join->click()` the label must already say
connecting. The one wait is `waitForPeerState()` on `CollabSession::changed` via `QSignalSpy::wait`
(an event-driven hook on the product's own signal; a timeout returns false and fails the test). The
injected value is a real `ZENE1-` invite for 127.0.0.1 at a port a local `QTcpServer` holds and drops
connections from, so the attempt's target and outcome are fixed. No skip of any kind was added.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
The only producer of the status line is `CollabPanel::refresh()`; the only GUI caller of the label is
this panel. The `mode` string itself is unchanged for every other consumer (`CollabSession::state()`
at `src/core/CollabSession.cpp:313-321`, `tests/control-collab.py:81,107`, the socket/Lua/MCP surface).
Siblings on the panel: `m_leave` still keys on mode `joined` (must stay live while connecting/failed —
correct), `m_resync` already keys on `peerJoined` (cluster new-p17-259), the invite clear already keys
on `peerJoined`. `peerState` is now the single read those three share (via `peerJoined`), so they
cannot drift. No header changed, so no other target needed rebuilding; `zene` was rebuilt anyway.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
Nothing is persisted and no saved data is read or written differently; the change picks a different
already-fetched string for one label. No limit or check was added. Behaviour outside the bug is
unchanged: idle/hosting/joined wordings identical (`gui-panel-idle.png`, `gui-panel-hosting.png`, and
the test's idle/hosting assertions), invite retention still covered by `joinKeepsInviteWhenConnectionFails`.

**? Realtime, undo and commands: nothing new on the audio thread; undo is one honest step; no control command added.**
Diff touches only `src/gui/CollabPanel.cpp` (GUI thread, from the session's `changed` signal) and the
test. No command registered, so `ControlCommandsSnapshot` and the undo stack are unaffected.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
Not applicable: the verdict is REAL, evidenced by `src/gui/CollabPanel.cpp:212` (before) vs `:215-216`
(after) and the RED run (`test-1-red.log`, EXIT=8) showing `Collaboration is joined. connecting to ...`.

## Other findings

* `gui.py start` is unusable on this machine (Xvnc DRI3/GLX abort, `gui-1-start.log`) — the same
  environment fault the sibling lane recorded; `logs/gui-start.py` works around it without touching
  the shared harness. Not a product defect; left alone.
