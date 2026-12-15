FIXED

# Re-sync stays enabled when a peer cannot re-sync (BUG 8, cluster new-p17-259)

## Verdict: REAL

The finding is the panel's one-line enable rule. Before this change, `src/gui/CollabPanel.cpp:200` was:

```cpp
m_resync->setEnabled(!idle);
```

so the button was live in every non-idle mode, and the mode says only *joined*, not *joined and connected*:
`include/CollabSession.h:71` documents `Joined` as "connecting, joined, or failed and not yet left". The command the
button runs refuses exactly the states that hide behind that mode, `src/core/CollabSession.cpp:287-292`:

```cpp
ControlResult CollabSession::resync()
{
    if (m_mode == Mode::Hosting) { scheduleResync(...); return ControlResult::success(state()); }
    if (m_mode != Mode::Joined || m_client->state() != CollabClient::State::Joined)
    {
        return refused(QStringLiteral("not connected to a session"));
    }
    ...
```

with the peer state names at `src/core/CollabClient.cpp:95-104` (`idle`, `connecting`, `joined`, `failed`) and the
mode names at `src/core/CollabSession.cpp:110-118`. A peer that is connecting, or whose join failed, therefore had
a live Re-sync button whose command answers "not connected to a session". Measured, not inferred: with the product
at its base and the new test in the tree, `CTest` exits 8 at exactly that assertion
(`logs/test-7-red-dropping.log`):

```
FAIL!  : CollabPanelTest::resyncIsOfferedOnlyWhenTheSessionCanResync() '!resync->isEnabled()' returned FALSE.
         (Re-sync is live while the peer is still connecting, which resync() refuses)
   Loc: [../../tests/src/gui/CollabPanelTest.cpp(337)]
```

Every sibling button on the panel already agrees with its command's own guard (`m_host`/`m_join`/`m_invite` for
`idle` = `host()`/`join()` at `CollabSession.cpp:176`/`:245`; `m_stop`/`m_copy`/`m_copyLan`/`m_role` for `hosting`
= `stop()`/`invite()`; `m_leave` for mode `joined` = `leave()`); Re-sync was the one that did not.

## Fix, at the cause

`src/gui/CollabPanel.cpp:192-213` (`CollabPanel::refresh`):

* `:196-198` — the peer's own client state is read once into `peerJoined`; it was already read (inline) to decide
  whether to clear the invite field, so the two uses cannot drift apart.
* `:209-211` — `m_resync->setEnabled(hosting || (mode == QLatin1String("joined") && peerJoined));`, i.e. exactly
  the two states `resync()` accepts.
* `include/CollabPanel.h` is unchanged: no declaration moved, so no other target includes a changed header.

Nothing else changed: the other enables, the status line, the peer list and the invite retention
(`joinKeepsInviteWhenConnectionFails`) are byte-for-byte as before, and no command, undo step or audio-path file was
touched.

## Regression test

`tests/src/gui/CollabPanelTest.cpp:305-358`, `resyncIsOfferedOnlyWhenTheSessionCanResync`, with four file-local
helpers in the same file (`:91-138`): `shownCollabPanel()`, `peerState()`, `droppingHostInvite()`,
`waitForPeerState()`.

It drives the panel's **own** widgets — its `Join` and `Leave` buttons, its invite field — and asserts the button's
enabled state against the session state the panel is showing:

1. idle (fresh session): Re-sync off, and `resync()` refuses (this held before the fix too);
2. a peer still **connecting** (the panel's Join button, an invite to a local `QTcpServer` that holds the port and
   drops the connection): Re-sync off, `resync()` refuses — **this is the RED assertion**;
3. the same peer **failed**: Re-sync off, `resync()` refuses;
4. the panel's Leave button: back to idle, Re-sync off;
5. **hosting** (`host(0, false, ...)`, port 0 so no fixed port is taken): Re-sync on and `resync()` accepted;
6. stopped: Re-sync off.

Determinism: no `QTest::qWait`, no sleep, no retry loop on a clock. `CollabSession::join()` sets `Connecting`
synchronously (`CollabClient.cpp:141-145`), so step 2 is asserted without waiting; the only wait is
`waitForPeerState()` (`:129-138`), which spins the event loop on the product's own `changed` signal
(`QSignalSpy::wait`) and treats a timeout as a failure, not as a pass. The dropping host holds its ephemeral port
for the whole attempt, so nothing races for it. No skip of any kind was added.

## Test matrix

| Path | What is exercised | Result |
|---|---|---|
| Normal | idle → off (nothing to re-sync); hosting → on, `resync()` accepted; stop → off | PASS with the fix (`test-8-green-dropping-final.log`, TEST_EXIT=0) |
| Failure | peer **connecting** → off; peer **failed** → off; `resync()` refuses both | RED at base (`test-7-red-dropping.log`, TEST_EXIT=8), PASS with the fix |
| Reconfiguration | join → failed → Leave → idle → Host → hosting → stop, the button re-derived at each transition off the session's `changed` signal | PASS (same test) |
| Exhaustion | no limit, pool or counter is involved (a two-state enable rule); nothing to exhaust | not applicable, stated |
| Audio thread | GUI-only change; `git diff --stat` lists `src/gui/CollabPanel.cpp`, `tests/src/gui/CollabPanelTest.cpp`, `tests/upstream-modifications.txt` only — no process/render/mixer file | `git status --porcelain` (below) |
| Platforms | `QJsonObject`/`QLatin1String` comparisons and `QPushButton::setEnabled`: Qt 5.15 and Qt 6. `QSignalSpy::wait` is Qt 5.0+. No Qt-6-only call, no new include beyond `<QSignalSpy>` | builds here with Qt 6.12.0 |
| Siblings | Every other panel button was checked against its command's guard (above) and left untouched; `collab.resync` has no other GUI caller (`src/gui/CollabPanel.cpp:157` is the only one) | consistent |

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-259.r1/logs/`.

| # | Command | Log | Exit |
|---|---|---|---|
| 1 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` (baseline, before any change) | `test-0-baseline.log` | 0 |
| 2 | `cmake --build build --target CollabPanelTest -j4` (baseline) | `build-1-baseline.log` | 0 ("Built target CollabPanelTest") |
| 3 | `cmake --build build --target CollabPanelTest -j4` (test added, product at base) | `build-2-red.log` | 0 |
| 4 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` (RED, first run) | `test-1-red-base.log` | FAIL at `CollabPanelTest.cpp(330)`; that run's exit code was not captured, which is why the same state was re-run as #10 |
| 5 | `cmake --build build --target zene CollabPanelTest -j4` (fix applied) | `build-3-green.log` | 0 |
| 6 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` | `test-2-green.log` | 0 |
| 7 | `git diff -- src/gui/CollabPanel.cpp > logs/fix.patch` (before the commit) | — | DIFF_EXIT=0 |
| 8 | `git apply -R logs/fix.patch` | — | REVERT_EXIT=0 (product diff empty) |
| 9 | `cmake --build build --target CollabPanelTest -j4` (product reverted) | `build-4-red-proof.log` | 0 |
| 10 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` (RED proof) | `test-3-red-proof.log` | **8** (`TEST_EXIT=8` in the log) |
| 11 | `git apply logs/fix.patch` | — | RESTORE_EXIT=0 |
| 12 | `cmake --build build --target zene CollabPanelTest -j4` | `build-5-green-final.log` | **0** (`BUILD_EXIT=0`) |
| 13 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` | `test-4-green-final.log` | **0** (`TEST_EXIT=0`) |
| 14 | `cmake --build build --target zene CollabPanelTest CollabPolicyTest CollabTransportTest MenuRefusalNoticeTest -j4` | `build-6-family.log` | **0** (`BUILD_EXIT=0`) |
| 15 | `cd build/tests && ctest -R '^(CollabPanelTest\|CollabPolicyTest\|CollabTransportTest\|ControlCollab\|MenuRefusalNoticeTest)$' --output-on-failure` — 5/5 passed | `test-5-family.log` | **0** (`TEST_EXIT=0`) |
| 16 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check-logs python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (3 changed files) | `feature-check-1.log` | **0** (`FEATURE_CHECK_EXIT=0`) |

The invite the first version of the test used was a port that had been bound and then closed. That leaves a
hairline race (another process could take the port), so the test now points at a `QTcpServer` that keeps the port
and drops whatever connects — the shape `joinKeepsInviteWhenConnectionFails` already uses. Rows 17-23 redo the
RED/GREEN proof with that final test; the product file is unchanged between them (`git diff HEAD~1 --
src/gui/CollabPanel.cpp` is the same 29-line patch).

| # | Command | Log | Exit |
|---|---|---|---|
| 17 | `cmake --build build --target CollabPanelTest -j4` (final test, fix in place) | `build-7-dropping-host.log` | **0** (`BUILD_EXIT=0`) |
| 18 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` | `test-6-green-dropping.log` | **0** (`TEST_EXIT=0`) |
| 19 | `git diff HEAD~1 -- src/gui/CollabPanel.cpp > logs/fix.patch` (the product fix now lives in commit `9cebda8577`) | — | DIFF_EXIT=0, 29 lines |
| 20 | `git apply -R logs/fix.patch` | — | REVERT_EXIT=0 (`git diff --stat`: 1 file changed, 5 insertions(+), 6 deletions(-)) |
| 21 | `cmake --build build --target CollabPanelTest -j4` (product reverted) | `build-9-red-dropping.log` | **0** (`BUILD_EXIT=0`) |
| 22 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` (RED proof, final test) | `test-7-red-dropping.log` | **8** (`TEST_EXIT=8`), FAIL at `CollabPanelTest.cpp(337)` |
| 23 | `git apply logs/fix.patch` | — | RESTORE_EXIT=0 (product diff empty again) |
| 24 | `cmake --build build --target CollabPanelTest -j4` | `build-10-green-dropping.log` | **0** (`BUILD_EXIT=0`) |
| 25 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` (GREEN proof, final test) | `test-8-green-dropping-final.log` | **0** (`TEST_EXIT=0`) |
| 26 | `cd build/tests && ctest -R '^(CollabPanelTest\|CollabPolicyTest\|CollabTransportTest\|ControlCollab\|MenuRefusalNoticeTest)$' --output-on-failure` — 5/5 passed | `test-9-family-final.log` | **0** (`TEST_EXIT=0`) |
| 27 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check-logs2 python3 .../feature_check.py <worktree>` (4 changed files, report included) | `feature-check-2.log` | **0** (`FEATURE_CHECK_EXIT=0`) |
| 28 | `python3 .../submit_check.py <worktree> new-p17-259` | `submit-check-1.log` | **0** (`SUBMIT_CHECK_EXIT=0`, `RESULT: PASS - submit`) |
| 29 | `gui.py start build/zene --size 1600x1000` (the harness's own start) | `gui-1-start.log` | **1** — its Xvnc aborts (below), so #30 starts the same screen |
| 30 | `venv/bin/python logs/gui-start.py <worktree> <logs>/gui-state.json` | `gui-5-start.log` | **0** (`GUI_START_EXIT=0`), `zene running: pid 34372, vnc 127.0.0.1:5981` |
| 31 | `gui.py windows` | `gui-6-windows.log` | 0, `MAIN 'Untitled - Zene Studio ...' at 0,0 size 1600x1000` |
| 32 | `gui.py click 73 14` (the Edit menu) | `gui-8-click-edit.log` | 0, popup `at 58,27 size 434x657` |
| 33 | `gui.py click 132 287` (the **Collaborate...** row) | `gui-11-click-collaborate.log` | 0, window `'Collaborate' at 535,346 size 528x307` |
| 34 | `gui.py raise Collaborate` + `window.screenshot {"window":"active"}` (idle panel) | `gui-13-raise-panel.log`, `gui-14-panel-idle.log` | 0 |
| 35 | `gui.py click 685 631` (the invite field) then `gui.py type <ZENE1- invite to 127.0.0.1:38383>` | `gui-16-click-field.log`, `gui-17-type-invite.log` | 0, 0 |
| 36 | `gui.py click 870 628` (the panel's **Join** button) | `gui-19-click-join.log` | 0 — panel shows `host at 127.0.0.1:38383 - failed` |
| 37 | `gui.py raise Collaborate` + `window.screenshot {"window":"active"}` after the failed join | `gui-22-raise.log`, `gui-23-panel-failed.log` | 0, `SHOT_EXIT=0` |
| 38 | `gui.py click 934 628` (Leave) then `gui.py click 581 596` (**Host...**) | `gui-24-click-leave.log`, `gui-25-click-host.log` | 0, 0 |
| 39 | `gui.py state collab.get_state` | `gui-26-state.log` | 0, `"mode": "hosting"`, `"listening": true` |
| 40 | `window.screenshot {"window":"active"}` while hosting | `gui-27-panel-hosting.log` | `ok:true`, 528x307 |
| 41 | `gui.py stop` | `gui-31-stop.log` | **0** (`GUI_STOP_EXIT=0`, `stopped`) |

`git status --porcelain` before the commit: `M src/gui/CollabPanel.cpp`, `M tests/src/gui/CollabPanelTest.cpp`,
`M tests/upstream-modifications.txt`; the report and the tree are committed together and the tree is clean after it.

## GUI harness and the driven entry point

`gui.py start` cannot run on this box **today**: its `Xvnc` aborts while initialising DRI3/GLX on the NVIDIA driver,
so Zene never gets a display and the harness exits 1 (`logs/gui-1-start.log`, `GUI_START_EXIT=1`,
`Blocked: the instance exited (code -6) before its control socket was usable`; the Xvnc itself segfaults,
`Could not find any render nodes` / `Failed to initialize DRI3 extension`). The same screen with
`-extension GLX` and `LIBGL_ALWAYS_SOFTWARE=1` stays up, so `logs/gui-start.py` starts that Xvnc and then spawns
Zene through the harness's own `Instance` (`tests/control_socket_harness.py`, the same config/HOME/Dummy-audio
recipe `gui.py start` uses, plus `os.setsid()` as `gui.py` does) and writes the `gui-state.json` the harness's own
subcommands read. Every click, keystroke and raise after that is `gui.py`'s.

The entry point driven is the panel's own controls, never a control command: the Edit menu, the **Collaborate...**
row, the panel's invite field, its **Join**, **Leave** and **Host...** buttons. `collab.get_state` is used once,
after the fact, only to record that the panel was really hosting (`"mode": "hosting"`).

* `logs/gui-14-panel-idle.png` — 528x307,
  `sha256 9a8dceda9f192b665148621c7b446983c45936d64903aae88c525dca5211071f` (byte-identical to the idle panel the
  gui-1201 lane recorded, `docs/qwen-fixes-2026-10/cluster-gui-1201-menu-edit-collaborate-b09-005dcb217181.md`):
  Host and Join live, Re-sync greyed — unchanged behaviour.
* **`logs/gui-23-panel-failed.png`** — 528x307, `sha256 f47ee9ec2757dbb751d91e3285944713cf538e4680b1d90609a19ed7fed5b490`:
  after the panel's Join button, `Collaboration is joined. nothing is listening at 127.0.0.1:38383 ...`,
  `host at 127.0.0.1:38383 - failed`, Leave live and **Re-sync greyed**. This is the state the finding describes
  ("after a failed join; the button is active but the command cannot run"); with the old rule it was active.
* **`logs/gui-27-panel-hosting.png`** — 528x307,
  `sha256 6f8c80e9464369183887802a460a43eaf289f80e336a23d5515675a347a7aaac`: after the panel's Host... button,
  `Collaboration is hosting. hosting on TCP port 41740 ...`, Stop hosting and Copy invite live and **Re-sync
  live** — the normal path is untouched.

I opened both images and checked the changed label in each: `Re-sync` is drawn muted in the failed shot and bright in
the hosting shot (the idle shot, unchanged by this fix, is muted too). The transition to `connecting` lasts
milliseconds on a refused local port and could not be captured as a separate picture; the unit test asserts it.

## Gates

```
feature-check kads-new-p17-259 (base 8e48d6bd3, 5 changed files; logs in .../logs/feature-check-logs3)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
FEATURE_CHECK_EXIT=0
```

(`logs/feature-check-3.log`, verbatim, over the final tree; `git diff --name-only 8e48d6bd3` lists the four paths
this lane changed — `src/gui/CollabPanel.cpp`, `tests/src/gui/CollabPanelTest.cpp`,
`tests/upstream-modifications.txt`, this report. `logs/feature-check-1.log` and `-2.log` are earlier runs of the same
gates over the same code, both `FEATURE_CHECK_EXIT=0`.)

No new product file: `src/gui/CollabPanel.cpp` is fork-NEW (`tests/fork-sources.txt:2381`). The inherited test file
is declared in `tests/upstream-modifications.txt` (last line) with this cluster's reason; the file still ends with a
newline.

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Yes, seen this session on the final test: `git diff HEAD~1 -- src/gui/CollabPanel.cpp > logs/fix.patch` →
`DIFF_EXIT=0` (29 lines); `git apply -R logs/fix.patch` → `REVERT_EXIT=0` (`git diff --stat`: 1 file changed, 5
insertions(+), 6 deletions(-)); rebuild → `build-9-red-dropping.log`, `BUILD_EXIT=0`;
`ctest -R '^CollabPanelTest$'` → `logs/test-7-red-dropping.log`, **`TEST_EXIT=8`**, failing at
`CollabPanelTest.cpp(337)` with "Re-sync is live while the peer is still connecting, which resync() refuses".
`git apply logs/fix.patch` → `RESTORE_EXIT=0` (product diff empty); rebuild →
`build-10-green-dropping.log`, `BUILD_EXIT=0`; `ctest` → `logs/test-8-green-dropping-final.log`,
**`TEST_EXIT=0`**. The same pair with the earlier invitation helper is `test-3-red-proof.log` (8) and
`test-4-green-final.log` (0).

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
No `qWait`, `sleep`, timer, thread or retry-on-time. The connecting state is synchronous: `CollabClient::join()`
calls `setState(State::Connecting, ...)` before `connectToHostEncrypted` returns, so the assertion after
`join->click()` needs no wait (the sibling case `joinKeepsInviteWhenConnectionFails` already relies on this). The
one wait is `waitForPeerState()` on `CollabSession::changed` through `QSignalSpy::wait` — an event-driven
synchronisation hook on the product's own signal; a timeout returns false and fails the test instead of passing it.
The only injected value is the invite: a real `ZENE1-` string for 127.0.0.1 at a port a local `QTcpServer` is
listening on and drops connections from, so the attempt has a definite, held target and the outcome is the same
every run. Repeated runs produced the same outcome (RED three times: `test-1`, `test-3`, `test-7`; GREEN four
times: `test-2`, `test-4`, `test-6`, `test-8`, plus the two family runs `test-5` and `test-9`).

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
consistent.**
`collab.resync` has exactly one GUI caller — the panel's Re-sync button (`src/gui/CollabPanel.cpp:157`); the other
callers are the socket/Lua/MCP surface and tests, which do not read the button. The enable rule now mirrors
`CollabSession::resync()`'s own guard (`src/core/CollabSession.cpp:287-292`), and the peer-state string comes from
`CollabClient::stateName()` (`src/core/CollabClient.cpp:95-104`), which `CollabSession::peerState()` already
publishes. Every sibling enable on the panel was read against its command's guard and left alone (`m_host`,
`m_join`, `m_invite` ↔ idle; `m_stop`, `m_copy`, `m_copyLan`, `m_role` ↔ hosting; `m_leave` ↔ joined — the panel's
Leave must stay live in the failed state, and it does). No header changed, so no other target needed rebuilding;
`zene` and the four related test targets were rebuilt anyway.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does
not hit other callers that legitimately exceed it.**
The change reads the session state object the panel already fetched and toggles one widget; nothing is persisted,
so saved projects, layouts and session state are untouched. No limit or check was added anywhere. Behaviour outside
the bug is unchanged: idle, hosting and joined peers behave as before (the hosting and idle shots above, and the
untouched invite retention in `joinKeepsInviteWhenConnectionFails`, all pass in `test-5-family.log`).

**? Realtime, undo and commands: nothing new on the audio thread; undo is one honest step; no control command
added.**
No audio-path file is in the diff; `refresh()` runs on the GUI thread from the session's `changed` signal. No new
command is registered (`collab.resync` is unchanged), so `ControlCommandsSnapshot` and the undo stack are
unaffected.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
it.**
Not applicable: the verdict is REAL, with the base measurement (`TEST_EXIT=8`, the FAIL line above) and the
before/after code (`src/gui/CollabPanel.cpp:200` before, `:209-211` after).

## Other findings

* `gui.py start` is unusable on this machine as of this run: its Xvnc aborts in the DRI3/GLX initialisation
  (`logs/gui-1-start.log`). Other lanes' reports (`docs/qwen-fixes-2026-10/cluster-gui-1201-*.md`) recorded the
  same harness working earlier, so this looks like a driver/environment change, not a product defect. Untouched
  here: the shared harness was not edited.
* `collab.host` / `collab.join` show no consent dialog when the instance was started with `--control-socket`
  (`isUnattendedRun()`), which is why the driven Join ran without a prompt. That is the existing, documented
  design (`src/core/ControlCommandsCollab.cpp:73-76`), not part of this finding.
