FIXED

# Cluster gui-1129-session-start-the-opt-in-osc-control-ser-34b5e30a245f: OSC State feedback omits the running flag

Worktree `kads-gui-1129-session-start-the-opt-in-osc-control-ser-34b5e30a245f`, branch
`bugs/qwen-gui-1129-session-start-the-opt-in-osc-control-ser-34b5e30a245f`, base `34b5e30a2`.
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-start-the-opt-in-osc-control-ser-34b5e30a245f.r1/logs/`.

## Verdict: REAL

The path, traced through this tree and then measured:

1. Customise > OSC Control Server > State is `add(osc, "State", "osc.get_state", {}, false, {}, true)`
   (`src/gui/shell/ShellCommandMenusCustomise.cpp:63`): run at once, `showResult = true`.
2. `add` -> `addCommandAction` -> `runCommand(hostOf(menu), call)` -> `announce`
   (`src/gui/CommandRun.cpp:123-131`, `:93-113`).
3. `announce` renders a success as `resultSummary(result.result, MaxLines)` with `MaxLines = 8`
   (`src/gui/CommandRun.cpp:104-107`).
4. `resultSummary` reads a nested `summary` object first when there is one, then every reply key in
   `QJsonObject`'s sorted order, stopping at `maxLines` and appending `…`
   (`src/gui/CommandMetadata.cpp:434-458`).
5. `osc::OscServer::state()` answers ten fields - running, address, port, scope, received, succeeded,
   errors, oversized, last_error, prefix (`src/core/OscServer.cpp:135-144`) - and `osc.get_state`
   added `available`, so the reply has eleven (`src/core/ControlCommandsOsc.cpp:97-101` before this fix).
6. Sorted, `running` is the ninth key (address, available, errors, last_error, oversized, port, prefix,
   received, **running**, scope, succeeded). The eight-line notice stops before it.

Measured, not argued (`logs/test-1-red.log`, the RED run of the regression test below):

```
State
Address: 127.0.0.1
Available: yes
Errors: 0
Last error:
Oversized: 0
Port: 48217
Prefix: /zene/
Received: 0
…
```

No running flag, exactly as the finding reports. The stopped reply is different: `stopped()` is three
fields (`running`, `prefix`, plus `available`), so "Running: no" is visible there already.

## Fix, at the cause

`src/core/ControlCommandsOsc.cpp:62-74` (`runningReply`) and `:100-107` (`oscState`): a running server's
reply now carries its answer in brief - a nested `summary` object holding the reply's own `running`
value - which `resultSummary` reads before the alphabetical keys
(`src/gui/CommandMetadata.cpp:442-450`). That is the mechanism the accessibility audit's five counts
already use for the same capped notice (`src/gui/AccessibilityAudit.cpp:255`,
`src/gui/CommandMetadata.cpp:442-444`), so no GUI code and no notice cap changed.

The notice after the fix reads `Running: yes`, then `Address`, `Available`, `Errors`, `Last error`,
`Oversized`, `Port: <the chosen port>`, `Prefix` - the flag and the port the specification asks for.

What deliberately did not change:

| Path | Why |
| --- | --- |
| `osc.get_state` with nothing listening (`ControlCommandsOsc.cpp:104-107`) | three fields; "Running: no" is already inside the cap, and a headline would print the same line twice |
| `osc.start` (`ControlCommandsOsc.cpp:76-90`) | its reply is the form's answer panel, `resultSummary` with the 24-line default (`src/gui/CommandForm.cpp:333`), which is not truncated; a headline there would repeat "Running: yes" |
| `osc.stop` | four fields (`running`, `prefix`, `was_running`, `available`); nothing is cut |
| the reply's existing fields | all still present, so `ControlOscServerTest`'s field reads and any OSC client see what they saw; the new key is additive |
| `resultSummary`, `announce`, the 8-line cap | unchanged - the notice's cap is a design decision, not the defect |

Realtime: nothing added runs on the audio thread; this is a command handler on the UI thread and a
`QJsonObject` in the reply. Undo: `osc.get_state` stays `not_mutating` (`ControlReversibilityTableOsc.cpp:51`),
no project write, no new command, so the ControlCommandsSnapshot canary does not move
(`logs/test-6-snapshot.log`, EXIT 0).

## Regression test

`tests/src/gui/OscServerMenuTest.cpp` - the existing file for this area - now builds the real
`GuiApplication` (`guitest::startGui`, as `GrooveMenuTest` does) and tells the registry there is a
display, then drives the real entries:

- `theStateEntryReportsTheRunningServerOnItsPort` (`:185-206`): triggers Customise > OSC Control Server
  > Start..., sets the form's port to 0, clicks the form's Run button, closes the form, triggers State
  and reads the floating message: `Running: yes` must be its first body line and `Port: <the bound port>`
  must be in it.
- `theStateEntryReportsAStoppedServer` (`:209-217`): with no listener, State's notice says `Running: no`.
- `cleanup()` stops the listener after each test, so the two do not depend on order.

The test matrix behind the assertions: normal path (start via the form, State notice), the stopped path
(State with no listener), reconfiguration (`osc.start` replacing a running server: the headline is read
from the live `state()`, so it follows the new port - not asserted separately, `ControlOscServerTest`
owns that path), failure path (`osc.start` refusing a host name or `full` off loopback: unchanged and
covered by `ControlOscServerTest`), exhaustion (none: the reply has a fixed eleven fields and is 1 KiB
class, far under the OSC bridge's 16 KiB `too_large` bound), audio thread (not involved), platform (the
change is inside `#ifdef ZENE_HAVE_COLLAB`; without Qt Network `osc.get_state` still answers
`available:false` unchanged, and no Qt-6-only API or platform-specific code is used).

## Commands and exit codes

| Step | Command | EXIT |
| --- | --- | --- |
| gates, before any change | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` > `logs/gates-0-baseline.log` | 0 - all 8 rows PASS |
| RED build (test only, no product change) | `cmake --build build --target OscServerMenuTest -j4` > `logs/build-1-test-red.log` | 0 |
| RED | `cd build/tests && ctest -R '^OscServerMenuTest$' --output-on-failure` > `logs/test-1-red.log` | 8 - `'notice.contains("\nRunning: yes\n")' returned FALSE`, notice = the truncated text above (`OscServerMenuTest.cpp:204`) |
| GREEN build (fix + both osc test targets) | `cmake --build build --target zene OscServerMenuTest ControlOscServerTest -j4` > `logs/build-2-green.log` | 0 |
| GREEN | `cd build/tests && ctest -R '^(OscServerMenuTest\|ControlOscServerTest)$' --output-on-failure` > `logs/test-2-green.log` | 0 - 2/2 passed |
| GREEN again, after tightening the assertion to the first body line | build > `logs/build-3-green.log`; test > `logs/test-3-green.log` | 0; 0 - 2/2 passed |
| 4b, snapshot the product change | `git diff -- src/core/ControlCommandsOsc.cpp > logs/fix.patch` | 0 |
| 4b, revert it | `git apply -R logs/fix.patch` | 0 |
| 4b, rebuild the reverted tree | `cmake --build build --target zene OscServerMenuTest ControlOscServerTest -j4` > `logs/build-4-reverted.log` | 0 |
| 4b, RED again | `cd build/tests && ctest -R '^OscServerMenuTest$' --output-on-failure` > `logs/test-4-red.log` | 8 - same assertion, `Running: yes` absent, notice ends at `Received: 0 / …` |
| 4b, restore it | `git apply logs/fix.patch` | 0 |
| 4b, rebuild the fixed tree | `cmake --build build --target zene OscServerMenuTest ControlOscServerTest -j4` > `logs/build-5-reapplied.log` | 0 |
| 4b, GREEN again | `cd build/tests && ctest -R '^(OscServerMenuTest\|ControlOscServerTest)$' --output-on-failure` > `logs/test-5-green.log` | 0 - 2/2 passed |
| command surface canary | `cd build/tests && ctest -R '^ControlCommandsSnapshot$' --output-on-failure` > `logs/test-6-snapshot.log` | 0 - 1/1 passed |
| gates, after the change | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` > `logs/gates-1.log` | 0 - fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your files"), file-length: PASS |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** EXIT 8 without the
  fix (`logs/test-1-red.log`, `logs/test-4-red.log`), EXIT 0 with it (`logs/test-2-green.log`,
  `logs/test-3-green.log`, `logs/test-5-green.log`). The reverted runs fail on
  `OscServerMenuTest.cpp:204` and print the notice they saw.
- **Deterministic, no wall-clock timing.** The test binds port 0 (the kernel picks a free port) and reads
  the bound port back from `OscServer::state()`; no sleeps, no fixed port, no ordering between the two
  tests (`cleanup()` stops the listener). The only waits are `QTRY_VERIFY_WITH_TIMEOUT` on real state
  transitions (form visible, server bound), the same pattern the file already used.
- **At the cause and complete; every caller and sibling checked.** The cause is `resultSummary`'s
  eight-line, key-ordered cap over an eleven-field reply (`CommandRun.cpp:104-107`,
  `CommandMetadata.cpp:434-458`), so the fix gives the reply its answer in brief instead of changing what
  the cap does for every other command. Siblings: `osc.get_state` stopped (`ControlCommandsOsc.cpp:105`),
  `osc.start` (`:76-90`) and `osc.stop` (`:92-98`) are each unchanged, with the reason in the table above
  and in `runningReply`'s comment. Callers of the reply: `ControlOscServerTest` (field reads, passes),
  `OscServerMenuTest` (passes), the OSC bridge (`OscBridge.h`, passes the JSON through), the manual text
  (`data/manual/index.html:1051`, still accurate).
- **No collateral damage.** No save/load path, no project format, no undo entry, no limit or check added;
  the notice cap and `announce` are untouched, so every other command's message is unchanged. The reply
  gains one additive key: every field an existing reader names is still there
  (`ControlOscServerTest` 2/2, `ControlCommandsSnapshot` exit 0).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable - the verdict is FIXED and the defect was measured in
  `logs/test-1-red.log`.
- **Sibling commands in the changed command file.** `osc.start`, `osc.stop`, `osc.get_state`: consistent
  and each deliberate (table above). `osc.start` returns the same ten-field `state()` reply plus
  `available`, but it is shown in the form's uncapped answer panel, so it needs no headline; `osc.stop`
  and the stopped `osc.get_state` are short enough to fit the notice whole.

## Other findings

- `resultSummary` prints a top-level line even when the nested `summary` object already carried the same
  key with the same value (it only skips the `summary` key itself), so a reply whose summary repeats
  top-level names prints those lines twice when the cap is not reached. It is why `osc.start`'s reply was
  left without a headline. Pre-existing, unrelated to this finding - not changed here.
- `ctest -N` in this build tree prints "Could not find executable" for every test target that has not been
  built in this worktree; it is noise from unbuilt targets, not a failure (the runs above name their
  targets explicitly).
