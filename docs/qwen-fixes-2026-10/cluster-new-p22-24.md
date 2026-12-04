FIXED

# Cluster new-p22-24 — `window.detach` refused an explicit `screen:-1`

Verdict: **FIXED** (the finding was REAL). Worktree `kads-new-p22-24`, branch `bugs/qwen-new-p22-24`.
The finding's historical line 206 is `src/gui/ControlCommandsLayouts.cpp:210-218` today.

## Why it was real

`window.detach` carries one "no screen" value, `-1`, through three places:

- `src/gui/ControlCommandsLayouts.cpp:212` — `screenArg` answers `-1` when the `screen` key is absent.
- `src/gui/ControlCommandsLayouts.cpp:226` — `detachTo` reads `screen >= 0` as "move the window there", so `-1`
  is the value that means "float it where it is".
- `src/gui/ControlCommandsLayouts.cpp:216` (before the fix) — the bounds check `if (screen < 0 || screen >= count)`
  refused that same value when a client sent it, so the wire's own sentinel was rejected as an index:
  `window.detach {panel:"browser", screen:-1}` answered
  `{"kind":"invalid_args","message":"no screen -1: there are 1"}` and the panel stayed docked
  (`logs/repro-1.log`, EXIT=0: `screen:-1 -> {... "ok": false ...}`, `browser floating: False`), while the same
  call with the key left out answered `{"changed":true,"floating":true}`.

The published argument schema gives `screen` no lower bound — `{"type": "integer"}`
(`tools/mcp-zene-control/zene_control/commands_snapshot.json:38653-38655`, id at `:38664`, description at `:38662`)
— so `-1` is an in-domain wire value, and the product's argument schemas elsewhere give `-1` the meaning "none"
(`controller` `integerProperty(-1, 127)`, `bank_msb`/`bank_lsb` `integerProperty(-1, 127)`,
`latency_override` `integerProperty(-1, 1 << 20)`, `lane` `integerProperty(-1, MaxSongLength)`). The command
therefore had one value with two meanings: "no screen" from its own absent-key path, "invalid" from a client.

## The fix (one branch, at the cause)

`src/gui/ControlCommandsLayouts.cpp:208-218`:

```cpp
//! window.detach's 'screen' (-1 when not given, and for the -1 that asks for no screen); @a refusal is set when it
//! names no connected screen.
int screenArg(const QJsonObject& args, QString& refusal)
{
	if (!args.contains(QStringLiteral("screen"))) { return -1; }
	const int screen = args.value(QStringLiteral("screen")).toInt(-1);
	if (screen == -1) { return -1; }  // the command's own "no screen": the value the key's absence answers with
	const int count = static_cast<int>(QGuiApplication::screens().size());
	if (screen < 0 || screen >= count) { refusal = QStringLiteral("no screen %1: there are %2").arg(screen).arg(count); }
	return screen;
}
```

`-1` now means the same thing however it arrives; every other value keeps its old verdict: `0..count-1` moves the
window, `-2` and anything `>= count` are still refused `invalid_args` with the same message.

Callers and siblings checked (nothing else changed):

- The only caller of `screenArg` is `movePanel` (`:238`); its only consumer is `detachTo` (`:222-228`), whose
  `if (screen >= 0)` (`:226`) makes an accepted `-1` skip the move exactly as an omitted key does.
- `window.attach` reaches `movePanel` with a literal `-1` and never reads `screen` (`:238`) — unaffected.
- The GUI routes that pass a screen pass a real index: the header's "Move to Screen" menu loops
  `i = 0 .. screens.size()-1` and invokes `window.detach` with it (`src/gui/shell/ShellTearOff.cpp:407-428`),
  and the pop-out button/key route invokes `window.detach` with the panel only
  (`src/gui/shell/ShellFloating.cpp:240-250`, `detachPanel` at `:256-264`) — neither can send `-1`.
- `Shell::moveFloatingToScreen` (`include/Shell.h:150-153`, `src/gui/shell/ShellFloating.cpp:334-345`) still
  refuses `index < 0` at `:338`, so an accepted `-1` cannot even reach a move; `window.detach_all`
  (`src/gui/ControlCommandsShell.cpp:487`, no arguments) was not touched.
- No header, no schema, no command id and no description changed, so the command catalogue and its committed
  snapshot are byte-identical: `ControlCommandsSnapshot` passes (`logs/test-11-canary.log`, EXIT=0). The published
  description stays true — it describes what a screen index does; `-1` is now the absent key by another spelling.

## The regression test

`tests/control-customisation.py:200-214` (`check_screen_argument`, called from `main` right after `check_floating`):
one `window.detach {panel:"browser", screen:-1}` must succeed with `floating:true` and the shell must report the
Browser floating; then `screen:100000` and `screen:-2` must still be `invalid_args`. Deterministic: five synchronous
request/response calls over the control socket, no sleeps, no polling, no wall clock; the out-of-range probe is
`100000`, past the last screen on any machine, so the check does not depend on how many screens the box has (this
one has 1, offscreen). The test drives the command the finding names — the bug is that command's argument handling.

## Commands run, with exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-24.r1/logs`)

| Step | Command (from the worktree) | Exit |
| --- | --- | --- |
| Repro, unfixed binary | `QT_QPA_PLATFORM=offscreen python3 LOG/probe_screen.py $PWD/build/zene LOG/before > LOG/repro-1.log` | 0 (output: `screen:-1 -> {... "ok": false ...}`, `floating: False`) |
| Baseline of the test file, unfixed | `cd build/tests && ctest -R '^ControlCustomisation$' --output-on-failure > LOG/test-0-baseline.log` | 0 |
| RED: test in, product unfixed | `cd build/tests && ctest -R '^ControlCustomisation$' --output-on-failure > LOG/test-1-red.log` | **8** (`window.detach takes screen:-1 ... FAILED`, every other check ok) |
| Build with the fix | `cmake --build build --target zene -j4 > LOG/build-1.log` | 0 |
| GREEN | `cd build/tests && ctest -R '^ControlCustomisation$' --output-on-failure > LOG/test-2-green.log` | 0 |
| 4b: product diff | `git diff -- src/gui/ControlCommandsLayouts.cpp > LOG/fix.patch` | 0 |
| 4b: revert | `git apply -R LOG/fix.patch` | 0 |
| 4b: rebuild | `cmake --build build --target zene -j4 > LOG/build-2-reverted.log` | 0 |
| 4b: RED again | `cd build/tests && ctest -R '^ControlCustomisation$' --output-on-failure > LOG/test-3-red-reverted.log` | **8** (same check FAILED) |
| 4b: reapply | `git apply LOG/fix.patch` | 0 |
| 4b: rebuild | `cmake --build build --target zene -j4 > LOG/build-3-reapplied.log` | 0 |
| 4b: GREEN again | `cd build/tests && ctest -R '^ControlCustomisation$' --output-on-failure > LOG/test-4-green-reapplied.log` | 0 |
| Family: build the C++ shell tests | `cmake --build build --target ShellTest ShellLayoutTest ShellSecondScreenTest ShellHomesTest -j4 > LOG/build-4-shelltests.log` | 0 |
| Family: run them | `cd build/tests && ctest -R '^(ControlCustomisation\|ControlShell\|ControlAccessibleShell\|ShellTest\|ShellLayoutTest\|ShellSecondScreenTest\|ShellHomesTest)$' > LOG/test-6-family.log` | 0 (7/7) |
| Family on the final binary | same ctest > `LOG/test-10-family-final.log` | 0 (7/7) |
| Driver transcript | `QT_QPA_PLATFORM=offscreen python3 tests/control-customisation.py $PWD/build/zene > LOG/test-8-driver-direct.log` | 0 (`window.detach takes screen:-1 as "no screen" ... ok`) |
| Command catalogue canary | `cd build/tests && ctest -R '^ControlCommandsSnapshot$' --output-on-failure > LOG/test-11-canary.log` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $PWD > LOG/gates-1.log` | 0 — all 8 rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`) |

`LOG` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-24.r1/logs`.

Pre-existing environment failures, checked both ways: `ControlSocketIntegration` and `ControlSuccessPaths` fail in
this environment with and without the fix, on the same lines — `FAIL: plugin.list is not broken down by format:
{'ladspa': 10}` and `project.import`/`project.export_midi` (`no import filter in this build ...`). Fixed binary
`LOG/test-7-socket.log` EXIT=8; product reverted and rebuilt `LOG/test-9-socket-baseline.log` EXIT=8, identical
`FAIL:` lines. Neither test calls `window.detach`.

## GUI proof (a change under `src/gui`)

Driver: `QT_QPA_PLATFORM=offscreen python3 LOG/probe_detach_proof.py $PWD/build/zene LOG/detach-screen-minus-one
> LOG/proof-1-drive.log` → EXIT=0. It starts the real `zene` headless, screenshots the main window, sends the exact
call the finding names, and screenshots again:

```
browser floating before: False
window.detach {panel: browser, screen: -1} -> {"changed": true, "floating": true, "panel": "browser", "id": 3, "ok": true}
browser floating after: True
```

- `LOG/detach-screen-minus-one-before.png` (sha256 `07b5876c734855e9a7a2837c90c77c6e025c4921c2dad2239fa0b81d63d5bba8`):
  the main window with **BROWSER** docked on the right.
- `LOG/detach-screen-minus-one-after.png` (sha256 `3b05148486003ee47cbf25e844a423e463a2e6de3f43f3fea36f03e408b3c141`):
  the same window after the accepted `screen:-1`; the Browser is gone from the main window, its region is closed
  and the arranger is wider (bars 1-8 instead of 1-6). I opened both images and checked that the pair shows the
  state the fix changes: before the fix this same call answered `invalid_args` and the panel stayed docked, so the
  main window kept looking like the `before` image (`logs/repro-1.log` records `floating: False` after the refused
  call, and `logs/before-main.png` is that window, taken from the unfixed binary).

## Realtime, undo, saved data

- The change is in a control-command handler on the GUI thread; no process/render/play-handle code, no
  `AudioEngine`, no per-period path. Nothing new allocates, locks, waits or logs on the audio thread.
- No undo step added or removed: `window.detach` is non-mutating interface state
  (`src/core/ControlReversibilityTableCustomisation.cpp:97`, unchanged).
- No persisted state, schema, project or clip format changed; `screen` is a call argument only. Old projects and
  saved layouts load exactly as before (nothing reads it).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted and
  rebuilt: `LOG/test-3-red-reverted.log`, ctest exit **8**, `window.detach takes screen:-1 as "no screen" and still
  refuses -2 and an index past the last FAILED` with `screen:-1={'error': {'kind': 'invalid_args', 'message': 'no
  screen -1: there are 1'}, ...}`. Reapplied and rebuilt: `LOG/test-4-green-reapplied.log`, exit **0**. Both runs
  are the same test file against two binaries built from the same tree.
- **The test is deterministic: no wall-clock timing, sleeps or races.** Five blocking request/response calls on the
  control socket (`session.call`/`session.result`), each bounded by the harness's own socket timeout; no `sleep`, no
  polling; the out-of-range probe is the fixed literal `100000`, so no dependency on the host's screen count; the
  only "seam" is the offscreen platform's single screen, and the check never needs a second one.
- **The fix is at the cause and complete: every caller and sibling checked.** `screenArg` (`:210-218`) is called
  once, from `movePanel` (`:238`), and its result is consumed once, in `detachTo` (`:226`). `window.attach` passes a
  literal `-1` and never reads the argument (`:238`). The GUI routes pass real indices
  (`ShellTearOff.cpp:407-428`, `ShellFloating.cpp:240-250`). `Shell::moveFloatingToScreen` (`ShellFloating.cpp:334-345`)
  and `window.detach_all` (`ControlCommandsShell.cpp:487`) are untouched. No header changed, so no other target had
  to be rebuilt; the only rebuilt product target is `zene`.
- **No collateral damage.** The only behaviour that changed is the one input the finding names: `-1` used to be
  refused and now means what the absent key means. `0..count-1` still moves the window, `-2`/`>= count` still get
  the same `invalid_args` message, so no caller that legitimately passes an index is hit and the check is not
  weakened for other values (it is narrowed by exactly one accepted value, which the schema already allows and
  which the handler's own sentinel defines). Nothing is persisted, so old projects and saved layouts load as
  before. Sibling suites stay green (`LOG/test-10-family-final.log`, 7/7) and the command catalogue is unchanged
  (`LOG/test-11-canary.log`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — the verdict is FIXED. The pre-fix refusal is
  reproduced from the shipped binary (`LOG/repro-1.log`) and from the regression run (`LOG/test-1-red.log`,
  `LOG/test-3-red-reverted.log`), not inferred.

## Other findings

- `ControlSocketIntegration` fails on `plugin.list is not broken down by format: {'ladspa': 10}` and
  `ControlSuccessPaths` on `project.import` / `project.export_midi` ("no import filter in this build"). Both fail
  identically at the reverted base (`LOG/test-9-socket-baseline.log`), so they are this box's plugin/filter
  discovery, not this change. Not touched here.
- `src/gui/ControlCommandsLayouts.cpp:208`'s old comment ("-1 when not given") is what made the sentinel look
  internal-only; it now says both readings explicitly.
