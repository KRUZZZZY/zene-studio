FIXED

# Cluster new-p22-24 — `window.detach` refused an explicit `screen:-1`

Verdict: **FIXED** (the finding was REAL). Worktree `kads-new-p22-24`, branch `bugs/qwen-new-p22-24`.
The finding's historical line 206 is `src/gui/ControlCommandsLayouts.cpp:210-218` today.

## Why it was real

`window.detach` carries one "no screen" value, `-1`, through three places:

- `src/gui/ControlCommandsLayouts.cpp:212` — `screenArg` answers `-1` when the `screen` key is absent.
- `src/gui/ControlCommandsLayouts.cpp:232` — `detachTo` reads `screen >= 0` as "move the window there", so `-1`
  is the value that means "float it where it is".
- `src/gui/ControlCommandsLayouts.cpp:217-222` — the bounds check `if (screen < 0 || screen >= count)` refused that
  same value when a client sent it (the round-1 state), so the wire's own sentinel was rejected as an index:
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

`src/gui/ControlCommandsLayouts.cpp:208-224` as it stands after round 2:

```cpp
//! window.detach's 'screen' (-1 when not given, and for the -1 that asks for no screen); @a refusal is set when it
//! names no connected screen.
int screenArg(const QJsonObject& args, QString& refusal)
{
	if (!args.contains(QStringLiteral("screen"))) { return -1; }
	const QJsonValue value = args.value(QStringLiteral("screen"));
	if (value.toDouble() == -1) { return -1; }  // only the actual sentinel, not a failed integer conversion
	const int screen = value.toInt(-1);
	const int count = static_cast<int>(QGuiApplication::screens().size());
	if (screen < 0 || screen >= count)
	{
		// The schema's integer has no bounds (ControlSchema.cpp:50-53), so a value outside int's range converts to
		// -1 here: refuse it as the screen that was asked for, never as the -1 the conversion gives back.
		refusal = QStringLiteral("no screen %1: there are %2").arg(QString::number(value.toDouble(), 'f', 0)).arg(count);
	}
	return screen;
}
```

`-1` now means the same thing however it arrives; every other value keeps its old verdict: `0..count-1` moves the
window, `-2`, an index past the last screen and an integer outside `int`'s range are refused `invalid_args`, and the
refusal names the value that was asked for. Round 1 tested the sentinel after `toInt(-1)`; the round-2 section below
explains why the raw value has to be tested first.

Callers and siblings checked (nothing else changed):

- The only caller of `screenArg` is `movePanel` (`:244`); its only consumer is `detachTo` (`:228-234`), whose
  `if (screen >= 0)` (`:232`) makes an accepted `-1` skip the move exactly as an omitted key does.
- `window.attach` reaches `movePanel` with a literal `-1` and never reads `screen` (`:244`) — unaffected.
- The GUI routes that pass a screen pass a real index: the header's "Move to Screen" menu loops
  `i = 0 .. screens.size()-1` and invokes `window.detach` with it (`src/gui/shell/ShellTearOff.cpp:407-428`),
  and the pop-out button/key route invokes `window.detach` with the panel only
  (`src/gui/shell/ShellFloating.cpp:240-250`, `detachPanel` at `:256-264`) — neither can send `-1`.
- `Shell::moveFloatingToScreen` (`include/Shell.h:150-153`, `src/gui/shell/ShellFloating.cpp:334-345`) still
  refuses `index < 0` at `:338`, so an accepted `-1` cannot even reach a move; `window.detach_all`
  (`src/gui/ControlCommandsShell.cpp:487`, no arguments) was not touched.
- No header, no schema, no command id and no description changed, so the command catalogue and its committed
  snapshot are byte-identical: `ControlCommandsSnapshot` passes (`logs/test-11-canary.log` round 1,
  `logs/test-6-family.log` round 2). The published description stays true — it describes what a screen index does;
  `-1` is now the absent key by another spelling.

## The regression test

`tests/control-customisation.py:200-223` (`check_screen_argument`, called from `main` right after `check_floating`):
one `window.detach {panel:"browser", screen:-1}` must succeed with `floating:true` and the shell must report the
Browser floating; then `screen:100000`, `screen:-2`, `screen:2147483648` and `screen:-2147483649` must still be
`invalid_args` (with the panel still docked), and the two out-of-`int` refusals must name the value that was asked
for (`:215-223`). Deterministic: seven synchronous request/response calls over the control socket, no sleeps, no
polling, no wall clock; the out-of-range probes are fixed literals past the last screen on any machine (`100000`,
`2147483648`, `-2147483649`), so the check does not depend on how many screens the box has (this one has 1,
offscreen). The test drives the command the finding names — the bug is that command's argument handling.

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

## Round 2: the review's blocking regression, and a refusal that named the wrong screen

The review sent the fix back for one blocking regression: with the round-1 code `screenArg` converted the argument with
`toInt(-1)` **before** testing the sentinel, and `QJsonValue::toInt(default)` answers the default for a number outside
C++ `int`'s range — so `screen: 2147483648` and `screen: -2147483649` also became `-1`, were taken for "no screen", and
**detached the panel** instead of returning `invalid_args` (`ok:true` in the review's probe). Why they get that far:
the published schema types `screen` as `integer` (`tools/mcp-zene-control/zene_control/commands_snapshot.json:38653-38655`)
and `ControlSchema.cpp:50-53` accepts any JSON number with `floor(v) == v`, with no bounds, so both values are
schema-valid and reach the handler.

That regression is corrected on this branch by commit `570f914d94` ("qa-fix(new-p22-24): reject out-of-range screen
values"): the raw value is tested (`value.toDouble() == -1`) before any conversion, so only the actual `-1` is the
sentinel; every other value goes through the bounds check and is refused. Verified this session against that code
(`logs/probe-1-head.log`, EXIT=0): `screen:-1` → `ok:true, floating:true`; `screen:0` → accepted; `screen:1`,
`screen:-2`, `screen:100000` → `invalid_args`; `screen:2147483648` and `screen:-2147483649` → `invalid_args`, panel not
floating.

One conflation was left in the reply: both out-of-range refusals said `no screen -1: there are 1` — naming the screen
the conversion produced, not the one the client asked for. This round fixes that in the same function
(`src/gui/ControlCommandsLayouts.cpp:217-222`): the refusal is built from the value asked
(`QString::number(value.toDouble(), 'f', 0)`), so `logs/probe-2-green.log` (EXIT=0) answers
`no screen 2147483648: there are 1` and `no screen -2147483649: there are 1`, while `no screen 1`, `no screen -2` and
`no screen 100000` keep the exact text they had and `screen:-1` still floats the panel. The regression test gained the
matching assertion (`tests/control-customisation.py:222-225`).

Round-2 commands, with exit codes (`LOG` in this section is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-24.r2/logs`;
the round-1 table above used the `new-p22-24.r1/logs` folder):

| Step | Command (from the worktree) | Exit |
| --- | --- | --- |
| Build at the branch head (with `570f914d94`) | `cmake --build build --target zene -j4 > LOG/build-1-head.log` | 0 |
| Probe the values above | `QT_QPA_PLATFORM=offscreen python3 LOG/probe_screen_range.py $PWD/build/zene > LOG/probe-1-head.log` | 0 |
| RED of the message assertion | `cd build/tests && ctest -R '^ControlCustomisation$' --output-on-failure > LOG/test-1-red-message.log` | **8** (`the refusal names the screen that was asked for ... FAILED`, `messages=['no screen -1: there are 1', ...]`) |
| Build with the message fix | `cmake --build build --target zene -j4 > LOG/build-2-green.log` | 0 |
| GREEN | `cd build/tests && ctest -R '^ControlCustomisation$' --output-on-failure > LOG/test-2-green.log` | 0 |
| 4b: product diff | `git diff -- src/gui/ControlCommandsLayouts.cpp > LOG/fix.patch` | 0 |
| 4b: revert | `git apply -R LOG/fix.patch` | 0 |
| 4b: rebuild | `cmake --build build --target zene -j4 > LOG/build-3-reverted.log` | 0 |
| 4b: RED again | `cd build/tests && ctest -R '^ControlCustomisation$' --output-on-failure > LOG/test-3-red-reverted.log` | **8** (only that check FAILED) |
| 4b: reapply | `git apply LOG/fix.patch` | 0 |
| 4b: rebuild | `cmake --build build --target zene -j4 > LOG/build-4-reapplied.log` | 0 |
| 4b: GREEN again | `cd build/tests && ctest -R '^ControlCustomisation$' --output-on-failure > LOG/test-4-green-reapplied.log` | 0 |
| The review's regression, rebuilt from round-1 code | `git show 570f914d94 -- src/gui/ControlCommandsLayouts.cpp > LOG/qa-fix.patch` (0), `git apply -R LOG/qa-fix.patch` (0), `cmake --build build --target zene -j4 > LOG/build-5-round1.log` (0) | 0 |
| … its test run | `cd build/tests && ctest -R '^ControlCustomisation$' --output-on-failure > LOG/test-5-red-round1.log` | **8** (`window.detach refuses screen values outside the integer range FAILED`, `screen:2147483648={... 'ok': True ...} screen:-2147483649={... 'ok': True ...}`, and the message check FAILED with empty messages) |
| Restore both changes | `git apply LOG/qa-fix.patch` (0), `git apply LOG/fix.patch` (0) | 0 |
| Final build | `cmake --build build --target zene -j4 > LOG/build-6-final.log` | 0 |
| Family + catalogue canary | `cd build/tests && ctest -R '^(ControlCustomisation\|ControlShell\|ControlAccessibleShell\|ShellTest\|ShellLayoutTest\|ShellSecondScreenTest\|ShellHomesTest\|ControlCommandsSnapshot)$' --output-on-failure > LOG/test-6-family.log` | 0 (8/8 Passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $PWD > LOG/gates-1.log` | 0 — all 8 rows PASS |

The `test-5` run is the proof the test catches the review's regression: on the round-1 code the two out-of-int values
were **accepted** (`ok:true`) and the check failed; on the current code the same check passes (`LOG/test-6-family.log`).
The `test-3`/`test-4` pair is the mandated 4b cycle for this round's product change.

GUI proof for this round (same command entry point, `window.detach`; driver
`QT_QPA_PLATFORM=offscreen python3 LOG/probe_detach_proof.py $PWD/build/zene LOG/detach-screen-minus-one
> LOG/proof-1-drive.log`, EXIT=0):

- `LOG/detach-screen-minus-one-sentinel-before.png` (sha256 `07b5876c734855e9a7a2837c90c77c6e025c4921c2dad2239fa0b81d63d5bba8`):
  the Browser docked in the main window.
- `LOG/detach-screen-minus-one-sentinel-after.png` (sha256 `3b05148486003ee47cbf25e844a423e463a2e6de3f43f3fea36f03e408b3c141`):
  after `screen:-1` (`ok:true, floating:true`) the Browser is gone from the main window and the arranger is wider.
- `LOG/detach-screen-minus-one-beyond-refused.png` (sha256 `ca327768abbb72b250c6de544084c90c3d38354f0d07bbce18a12e63ef792739`):
  after `screen:2147483648` was refused (`invalid_args`, `no screen 2147483648: there are 1`) the Browser is still
  docked — the out-of-range value changed nothing. Opened and checked all three.

Worktree hygiene: `git status` is clean at the round-2 commits and there is no untracked `Testing/` directory in the
worktree (`ls Testing` → "No such file or directory"); ctest's `Testing/` lives under `build/`, which is ignored.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Round 2, the same
  test file against two binaries built from the same tree: product change reverted
  (`git apply -R .../new-p22-24.r2/logs/fix.patch`) and rebuilt -> `new-p22-24.r2/logs/test-3-red-reverted.log`, ctest
  exit **8** (only `the refusal names the screen that was asked for ... FAILED`, `messages=['no screen -1: there are
  1', ...]`); reapplied and rebuilt -> `.../new-p22-24.r2/logs/test-4-green-reapplied.log`, exit **0**. The review's
  own regression is caught too: with the whole `screenArg` correction reverted to the round-1 code
  (`git apply -R .../new-p22-24.r2/logs/qa-fix.patch`) and rebuilt, `.../new-p22-24.r2/logs/test-5-red-round1.log` exits
  **8** — `window.detach refuses screen values outside the integer range FAILED` with
  `screen:2147483648={... 'ok': True ...} screen:-2147483649={... 'ok': True ...}` — and the same check passes on the
  current code (`.../test-6-family.log`, exit 0). Round 1's pair is in the r1 folder (`test-3-red-reverted.log` exit 8,
  `test-4-green-reapplied.log` exit 0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Seven blocking request/response calls on the
  control socket (`session.call`/`session.result`), each bounded by the harness's own socket timeout; no `sleep`, no
  polling, no clock read. Every out-of-range probe is a fixed literal past the last screen on any machine (`100000`,
  `2147483648`, `-2147483649`), so nothing depends on the host's screen count; the only seam is the offscreen
  platform's single screen, and the check never needs a second one.
- **The fix is at the cause and complete: every caller and sibling checked.** `screenArg` (`:210-224`) is called once,
  from `movePanel` (`:244`), and its result is consumed once, in `detachTo` (`:232`). `window.attach` passes a literal
  `-1` and never reads the argument (`:244`). The GUI routes pass real indices (`ShellTearOff.cpp:407-428`,
  `ShellFloating.cpp:240-250`). `Shell::moveFloatingToScreen` (`ShellFloating.cpp:334-345`) and `window.detach_all`
  (`ControlCommandsShell.cpp:487`) are untouched. The only other change this round is the refusal text at `:217-222`,
  which is built from the value asked instead of the converted one. No header changed, so no other target had to be
  rebuilt; the only rebuilt product target is `zene`.
- **No collateral damage.** The inputs that were accepted still are (`screen:-1`, `0..count-1`), and the refusals that
  were already right keep their exact text: `no screen 1`, `no screen -2`, `no screen 100000` are byte-identical
  between the pre-change probe (`new-p22-24.r2/logs/probe-1-head.log`) and the post-change one
  (`.../probe-2-green.log`) — only the two out-of-`int` messages changed, from `no screen -1` to the value asked.
  Nothing is persisted, so old projects and saved layouts load as before. The command catalogue is unchanged:
  `ControlCommandsSnapshot` passes in the family run. Sibling suites stay green (r2 `test-6-family.log`, 8/8; r1
  `test-10-family-final.log`, 7/7).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — the verdict is FIXED. Within it, the review's blocking
  regression is corrected by commit `570f914d94` on this branch: its absence is reproduced (`test-5-red-round1.log`,
  both out-of-`int` values `ok: True`) and its presence is verified (`probe-1-head.log` before this round's change,
  `test-6-family.log` after it), not inferred.

## Other findings

- `ControlSocketIntegration` fails on `plugin.list is not broken down by format: {'ladspa': 10}` and
  `ControlSuccessPaths` on `project.import` / `project.export_midi` ("no import filter in this build"). Both fail
  identically at the reverted base (`LOG/test-9-socket-baseline.log`), so they are this box's plugin/filter
  discovery, not this change. Not touched here.
- `src/gui/ControlCommandsLayouts.cpp:208`'s old comment ("-1 when not given") is what made the sentinel look
  internal-only; it now says both readings explicitly.
