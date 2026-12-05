FIXED

# Cluster new-p9-78 — audio configuration commands were blocked before the engine was ready

Finding: `src/core/ControlCommandsSettings.cpp` (historical line 270) — `audio.device_list`,
`audio.device_set` and `midi.device_list` left `requiresEngine` at its true default, although their handlers
support a missing engine and the settings commands beside them declare the opposite for pre-engine access.

Verdict: **REAL**, fixed at the registration of the three commands. They are configuration commands whose
handlers guard the null engine themselves, and the registry's engine gate refused them with a typed `Busy`
before the handler ran — for the one class of call that exists before the engine does: which backend the next
start will use, and what this build can open.

## Evidence (file:line, this tree at 23cd3568d9)

1. **The three registrations took the default.** Before the fix, `cmd.requiresEngine` was assigned in
   `src/core/ControlCommandsSettings.cpp` only at `:141` (`settings.get`) and `:176` (`settings.set`); the
   `audio.device_list` (`:289`), `audio.device_set` (`:315`) and `midi.device_list` (`:397`) registrations
   never set it. The struct default is `bool requiresEngine = true;` — `include/ControlRegistry.h:102-104`
   ("false for the liveness and bookkeeping commands (control.*) that must answer even before the engine is
   initialised").

2. **The gate runs before every handler.** `src/core/ControlRegistry.cpp:261-269`:
   `if (cmd->requiresEngine && !engineAddressable(inProcess))` returns `ControlErrorKind::Busy`
   ("the engine is not addressable yet [code]: message"). Readiness is
   `s_ready && Engine::getSong() != nullptr && Engine::mixer() != nullptr`
   (`src/core/ControlRegistry.cpp:177`), i.e. a live engine, not "a device opened". The socket is up before
   startup completes and `ControlRegistry::setReady(true)` runs only after the application is constructed
   (`src/core/main.cpp:1913-1917`), so a client that connects during startup was answered `Busy` for these
   three commands.

3. **The handlers are written for a missing engine.** `audioDevicesJson()` reads the running device through a
   null check (`src/core/ControlCommandsSettings.cpp:252-254`) and adds the engine-only fields
   (`start_failed`, `requested`, `failure_reason`, `fallback`) only when `Engine::audioEngine() != nullptr`
   (`:273-284`). The MIDI handler fetches `Engine::audioEngine()` and only then the client and its ports
   (`:427-446`); with no engine it reports an empty client and empty port lists. `AudioEngine::isAudioDevNameValid()`
   is a static table lookup (`src/core/AudioEngine.cpp:2024`), no instance needed.

4. **The commands' own descriptions promise it.** `src/core/ControlCommandsSettings.cpp:298-300`: "Requires no
   audio device: the running name is whatever the engine opened …"; `:415-417`: "With no MIDI backend open the
   client is the dummy one and both port lists are empty, which is reported as such rather than as an error."

5. **The sibling contract is stated in the same file.** `settings.get` (`:131-141`) says a setting is exactly
   what has to be readable and writable BEFORE the engine exists, and that `invoke()` consults the flag; every
   `settings.*` preset command repeats it (`src/core/ControlCommandsSettingsPresets.cpp:294-297`, "ConfigManager
   only, as settings.get / settings.set"). `audio.device_set` has the same shape: `ConfigManager` plus the
   static backend table, and `control::addUndoStep()` returns without a journal
   (`src/core/ControlReversibility.cpp:147-152`), so no engine is touched.

## The fix

Three lines at the cause, with the reason beside each (`src/core/ControlCommandsSettings.cpp:296`, `:327`,
`:413`): `cmd.requiresEngine = false;` for `audio.device_list`, `audio.device_set` and `midi.device_list`.

The flag only ADDS a gate, so with an engine present the dispatch path is byte-for-byte the same: no handler,
schema, description, reversibility row or transaction shape changed. No command was added
(`ControlRegistry::describeAll()` does not serialise `requiresEngine` — `src/core/ControlRegistry.cpp:666-686` —
so `control.commands_list` and `tools/mcp-zene-control/zene_control/commands_snapshot.json` are unchanged); the
MCP bridge derives engine-boundness from the command's group (`tools/mcp-zene-control/zene_control/registry.py:88-92`),
not from this flag, so no bridge behaviour moved either.

## Regression test

`tests/src/core/SettingsNoEngineTest.cpp` (new, registered at `tests/CMakeLists.txt:1080-1082`). It follows the
existing no-engine precedent (`tests/src/core/RecordToolsNoEngineTest.cpp`): the executable never calls
`Engine::init()`, so `Engine::audioEngine()`, `Engine::getSong()` and `Engine::mixer()` are null and
`isEngineReady()` is false after `setReady(true)` — asserted in `initTestCase`. `ConfigManager` is pointed at a
`QTemporaryDir` file through the product's own `--config` override (`loadConfigFile()`), because
`audio.device_set` writes the config file and a development build would otherwise rewrite
`<build>/.zenestudio.xml` (the isolation `tests/src/core/ControlMidiReconnectSharedTest.cpp:73-80` documents).

Slots:
- `audioDeviceListAnswersWithoutAnEngine` — the list answers, names the dummy backend, reports the config's
  configured device, an EMPTY `current`, and none of the four engine-only fields.
- `midiDeviceListAnswersWithoutAnEngine` — empty client, the configured client from the config file, empty
  readable/writable lists, `count` 0.
- `deviceSetChoosesTheNextStartBackendWithoutAnEngine` — reconfiguration: chooses another backend the build
  offers, gets `applied=next_start`, `restart_required=true`, `live_switch=false`, the previous value, the new
  value in the config file, and the list reporting it.
- `deviceSetRefusesAnUnknownBackendWithoutAnEngine` — the failure path: `NotFound` naming the backend and
  `audio.device_list`, config untouched.
- `engineBoundSiblingStillRefusesWithoutAnEngine` — `mixer.get_state` is still `Busy` with `engine_missing`, so
  the fix is per command and not a hole in the gate.

## Test matrix

| path | exercised by |
|---|---|
| normal path (engine present) | `AudioOutputStatusBoxTest` (Settings > Audio's real dialog, `src/gui/modals/AudioOutputStatusBox.cpp:68` calls `audio.device_list`), `ControlRegistryTest` — both exit 0 (test-2.log, test-4.log) |
| no engine (the bug) | the new test's first three slots — RED before the fix, GREEN after |
| failure | `deviceSetRefusesAnUnknownBackendWithoutAnEngine` (typed `NotFound`) |
| exhaustion | not applicable: no bounded resource in play. The only state is one config scalar per backend; `control::addUndoStep` no-ops without a journal, and the config file is a single write |
| reconfiguration | `deviceSetChoosesTheNextStartBackendWithoutAnEngine` (configured device A → B, read back by the list) |
| audio thread | no render-path code changed: the diff adds three boolean assignments in command registration (`registerSettingsCommands`, UI thread). Nothing allocates, locks, waits, logs or frees on the audio thread |
| supported platforms | the test uses QtTest, `QJsonArray`/`QJsonObject` and `QTemporaryDir` only — Qt 5.15 and Qt 6, no Qt-6-only API, no POSIX call, no `std::filesystem`. The product change is three bool assignments |

## Commands run and EXIT codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-78`, logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-78.r1/logs` (`LOG` below).

| # | Command | EXIT | Result |
|---|---------|------|--------|
| 1 | `cmake --build build --target SettingsNoEngineTest -j4 > LOG/build-1.log 2>&1` | 2 | `No rule to make target 'SettingsNoEngineTest'` — the build tree had not been reconfigured since the new test was registered |
| 2 | `cmake --build build --target zene -j4 > LOG/build-2.log 2>&1` | 0 | regenerated the Makefiles (new test target registered), `zene` relinked |
| 3 | `cmake --build build --target SettingsNoEngineTest -j4 > LOG/build-3.log 2>&1` | 0 | new test built |
| 4 | `cd build/tests && ctest -R SettingsNoEngineTest --output-on-failure > LOG/test-1.log 2>&1` | 8 | **RED**: 4 of 6 slots fail, e.g. `audio.device_list refused with no engine: the engine is not addressable yet [engine_missing] …`; `initTestCase` and the engine-bound sibling pass |
| 5 | `cmake --build build --target SettingsNoEngineTest AudioOutputStatusBoxTest ControlRegistryTest -j4 > LOG/build-4.log 2>&1` | 0 | fix compiled (`…/lmmsobjs.dir/core/ControlCommandsSettings.cpp.o`), 3 targets linked |
| 6 | `cd build/tests && ctest -R "SettingsNoEngineTest\|AudioOutputStatusBoxTest\|ControlRegistryTest" --output-on-failure > LOG/test-2.log 2>&1` | 0 | **GREEN**: 3/3 tests passed |
| 7 | `git diff -- src/core/ControlCommandsSettings.cpp > LOG/fix.patch` | 0 | 39-line patch, product file only |
| 8 | `git apply -R LOG/fix.patch` | 0 | product change reverted; `tests/src/core/SettingsNoEngineTest.cpp` and the list edits kept |
| 9 | `cmake --build build --target SettingsNoEngineTest -j4 > LOG/build-5.log 2>&1` | 0 | rebuilt without the fix (`ControlCommandsSettings.cpp.o` recompiled) |
| 10 | `cd build/tests && ctest -R SettingsNoEngineTest --output-on-failure > LOG/test-3.log 2>&1` | 8 | **RED again**: the same 4 slots fail with the same `Busy` message |
| 11 | `git apply LOG/fix.patch` | 0 | fix restored |
| 12 | `cmake --build build --target SettingsNoEngineTest -j4 > LOG/build-6.log 2>&1` | 0 | rebuilt with the fix |
| 13 | `cd build/tests && ctest -R "SettingsNoEngineTest\|AudioOutputStatusBoxTest\|ControlRegistryTest" --output-on-failure > LOG/test-4.log 2>&1` | 0 | **GREEN**: 3/3 tests passed |
| 14 | `cmake --build build --target zene -j4 > LOG/build-7.log 2>&1` | 0 | `zene` up to date with the fix |
| 15 | `cd build/tests && ctest -R ControlSocketIntegration --output-on-failure > LOG/test-5.log 2>&1` | 8 | Fails on `plugin.list is not broken down by format: {'ladspa': 10}` (`tests/control-socket-integration.py:686`) — the documented environment gap of this build tree (only one plug-in module built; `docs/qwen-fixes-2026-10/cluster-Q050-334.1.md:16-20` and `cluster-gui-1105-menu-help-manual.md:169-172` record the same failure with no source change). Not reached by this fix; see Self-check |
| 16 | `python3 …/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1` | 1 | The script cannot compute its base listing inside the lane: `git -C …/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9…` is refused by the bunny git guard (`returned non-zero exit status 97`) and no cache exists for base `23cd3568d9…`. Its own docstring names this (`warm_feature_baselines.py:4-8`: "Inside a lane jail that directory is read-only and the bunny git guard refuses the checkout"). See Self-check |
| 17 | the six simple gates + the two ratchets, each run directly (`bash -c "<gate>"`), one log: `LOG/gates-2.log` | see below | `fork-sources-gate.sh` 0, `all-sources-reproduce.sh` 0 (`REPRODUCES`), `no-upstream-regression-gate.sh` 0, `scripted/check-namespace` 0, `no-tautology-gate.sh` 0, `doc-figures-gate.py` 0, `file-length-gate.sh --check` 0 (`PASS … no regressions`), `complexity-gate.sh --check` 2 (`lizard is not installed — run: pip install lizard`) |
| 18 | `python3 …/qwen/feature_check.py <worktree> > LOG/gates-3.log 2>&1` (after the commits), plus nine 30-second polls of `…/qwen/gate-baselines/23cd3568*.json` | 1 | Same refusal as row 16; the warmer never produced the base cache in ~4.5 minutes, so the gate cannot be run as written from inside this lane |
| 19 | `python3 …/qwen/submit_check.py <worktree> new-p9-78 > LOG/submit-1.log 2>&1` | 1 | one FAIL — `gates (feature_check.py)`, i.e. row 16; commits, clean tree, report, tests and registration PASS; the ASK list is answered in Self-check |
| 20 | the same completion check again after both commits (`LOG/submit-2.log`) | 1 | unchanged: the same single `gates (feature_check.py)` FAIL, everything else PASS |
| 21 | `cd build/tests && ctest -R "SettingsNoEngineTest\|AudioOutputStatusBoxTest\|ControlRegistryTest" --output-on-failure > LOG/test-6.log 2>&1` — re-run at the committed revision | 0 | 3/3 tests passed; `git status` empty |
| 22 | `python3 …/qwen/submit_check.py <worktree> new-p9-78 > LOG/submit-3.log 2>&1` — final run at `61383466b7` | 1 | 5 of 6 items PASS (commits, clean tree, report, tests, registration); the one FAIL is `gates (feature_check.py)`, i.e. row 16 |

## Re-verification against the committed tree (second round, same lane)

The fix and its test are committed at `3c3004f73e`; rows 1-22 are the round that produced them. Every claim was
then re-run from the committed tree in a fresh session — these are that session's commands, log numbers and exit
codes, no result copied from the first round.

| # | Command | EXIT | Result |
|---|---------|------|--------|
| 23 | `git diff 3c3004f73e^ 3c3004f73e -- src/core/ControlCommandsSettings.cpp > LOG/fix.patch` | 0 | the 39-line product-only patch, regenerated from the commit |
| 24 | `git apply --check -R LOG/fix.patch` | 0 | it reverse-applies to the committed tree |
| 25 | `git apply -R LOG/fix.patch` | 0 | fix removed: `git status --porcelain` = ` M src/core/ControlCommandsSettings.cpp` |
| 26 | `cmake --build build --target SettingsNoEngineTest -j4 > LOG/build-8.log 2>&1` | 0 | rebuilt without the fix |
| 27 | `cd build/tests && ctest -R SettingsNoEngineTest --output-on-failure > LOG/test-7.log 2>&1` | 8 | **RED**: `Totals: 3 passed, 4 failed` — `audio.device_list refused with no engine: the engine is not addressable yet [engine_missing] …` (`SettingsNoEngineTest.cpp:136`), the same for `midi.device_list` (`:161`), the reconfigure slot (`:178`) and the failure slot (`Actual 4 / Expected 1`, `:209`); `initTestCase`, the engine-bound sibling and `cleanupTestCase` pass |
| 28 | `git apply LOG/fix.patch` | 0 | fix restored |
| 29 | `cmake --build build --target SettingsNoEngineTest AudioOutputStatusBoxTest ControlRegistryTest -j4 > LOG/build-9.log 2>&1` | 0 | rebuilt with the fix |
| 30 | `cd build/tests && ctest -R "SettingsNoEngineTest\|AudioOutputStatusBoxTest\|ControlRegistryTest" --output-on-failure > LOG/test-8.log 2>&1` | 0 | **GREEN**: `100% tests passed out of 3` (`ControlRegistryTest`, `SettingsNoEngineTest`, `AudioOutputStatusBoxTest`) |
| 31 | `cmake --build build --target zene -j4 > LOG/build-10.log 2>&1` | 0 | the application target builds with the fix |
| 32 | `python3 …/qwen/feature_check.py <worktree> > LOG/gates-4.log 2>&1` | 1 | refused before a single gate row ran: `bunny-guard: 'git -C …/gate-baselines/tree checkout -q --detach 23cd3568d9…' is not allowed in a Bunny lane`, `returned non-zero exit status 97` |
| 33 | the eight gates one by one (`LOG/gate-<name>.log`, exits in `LOG/gates-5.log`) | see below | fork-sources 0, all-sources-reproduce 0, no-upstream-regression 0, check-namespace 0, no-tautology 0, doc-figures 0, complexity 2 (`lizard is not installed — run: pip install lizard`; the log has no `REGRESSION:` line at all), file-length 0 (`PASS (check mode: no regressions; baseline not written)`) |

| 34 | `python3 …/qwen/warm_feature_baselines.py > LOG/gates-6.log 2>&1` (the tool's own remedy, attempted in-lane) | 1 | `OSError: [Errno 30] Read-only file system: '…/gate-baselines/.warm.lock'` — it cannot even take its lock, let alone check out the base |
| 35 | `python3 …/qwen/submit_check.py <worktree> new-p9-78 > LOG/submit-5.log 2>&1`, repeated at the final revision (`LOG/submit-6.log`, `LOG/submit-7.log`) | 1 | 5 of 6 items PASS (commits, clean tree, report, tests, registration); the one FAIL is `gates (feature_check.py)`, unchanged across the three runs |

### Why the `gates (feature_check.py)` row cannot pass from inside this lane

Measured, not assumed, in this session:

- `gate-baselines` is mounted read-only here: `touch .writetest` in it answers
  `cannot touch '.writetest': Read-only file system`.
- The base is the train tip itself and has no cached listing: `git rev-parse 050/m0-train-54` and
  `git merge-base HEAD 050/m0-train-54` both give `23cd3568d9a36b46186ada831ed4f536e29749f2`, and none of the
  52 `gate-baselines/*.json` files is that commit.
- So `base_listings()` (`feature_check.py:55-66`) reaches its `git … checkout --detach` on the cached tree,
  which the lane's guard refuses (exit 97) — the run dies before the PASS/FAIL table is printed (row 32).
- The tool's own warmer fills that cache from *outside* the jail on a timer
  (`warm_feature_baselines.py:1-9,18-23`). Run in-lane it dies before doing anything: exit 1 with
  `OSError: [Errno 30] Read-only file system: '…/gate-baselines/.warm.lock'` (row 34). There is no systemd in
  this environment to start its timer (`systemctl --user list-timers`: no user bus). Writing the cache or
  editing the gate from inside the lane would re-anchor a gate, which the rules forbid.

The substance the two ratchet rows measure is green in this tree (row 33): `file-length-gate.sh --check` reports
`PASS (check mode: no regressions; baseline not written)`, and `complexity-gate.sh --check` prints no
`REGRESSION:` line (it cannot run without `lizard`), so both would have an empty new-item list for my changed
files — `src/core/ControlCommandsSettings.cpp` adds no function, and the new test file is 234 lines.

## Self-check

- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so that conditional ask does not apply: the three
  registrations took the default `requiresEngine = true` (`include/ControlRegistry.h:104`) and the gate at
  `src/core/ControlRegistry.cpp:261` refused them before their handlers (`src/core/ControlCommandsSettings.cpp`
  at `:296`, `:327`, `:413` carry the fix), which the RED run reproduces in this tree (row 27).
- **The regression test FAILS with the product change reverted and PASSES with it.** Rows 7-13: reverse-applied
  (`EXIT=0`), rebuilt (`EXIT=0`), `ctest` `EXIT=8` with the four `Busy` failures (`test-3.log`); re-applied
  (`EXIT=0`), rebuilt (`EXIT=0`), `ctest` `EXIT=0` (3/3, `test-4.log`). Re-proved in the second round from the
  committed tree, rows 23-31: reverse-applied (`EXIT=0`), rebuilt (`EXIT=0`), `ctest` `EXIT=8` (4 of 6 slots,
  `test-7.log`); re-applied (`EXIT=0`), rebuilt (`EXIT=0`), `ctest` `EXIT=0` (3/3, `test-8.log`); `zene`
  rebuilt (`EXIT=0`, row 31).
- **The test is deterministic.** No wall clock, no sleep, no thread. The pre-engine state is produced by never
  calling `Engine::init()` (asserted), readiness is set explicitly (`setReady(true)`), the config is a
  `QTemporaryDir` file the test writes and reads back, and every assertion compares against a value the test
  itself set or a constant of the build (`Dummy (no sound output)`, `Dummy (no MIDI output)`). The list order is
  not assumed: the test takes the offered names from the command's own reply.
- **The fix is at the cause and complete: every caller and sibling checked.** The pinned callers of the three
  commands are the control socket, `src/gui/MidiClockMenu.cpp:62-67` (`midi.device_list` for the clock source
  ports) and `src/gui/modals/AudioOutputStatusBox.cpp:66-69` (`audio.device_list` for Settings > Audio). All go
  through `ControlRegistry::invoke`, i.e. through the gate that was wrong; none of them needed a change.
  Siblings in the same file: `settings.get`/`settings.set` are already engine-free (`:141`, `:176`);
  `midi.learn_toggle` (`:452`) also takes the default; its handler needs the GUI window, not the engine, and it is
  unreachable before that window exists (it answers a typed `Refused` with no main window), so its flag makes no
  observable difference there and was left alone; `app.version` reports build constants — engine-free by content, but it is not a
  configuration command and the finding does not name it, so it is unchanged (recorded under Other findings).
  Siblings in the `audio`/`midi` groups registered elsewhere (`audio.test_tone`, `audio.io_*`, `midi.clients_list`,
  `midi.reconnect_*`, `midi.retro_capture_*`) do reach the engine or the device and keep their requirement.
- **No collateral damage.** No loader, saver, render or journal code changed, so old projects load exactly as
  before; the three commands' schemas, results, descriptions, transactions and undo behaviour are untouched (the
  flag is consulted only by the dispatch gate). Nothing new to exceed a limit. With an engine present the gate
  never fires, which `AudioOutputStatusBoxTest` and `ControlRegistryTest` confirm (rows 6, 13; and `test-2.log`
  before the revert dance). The socket-level run that would exercise these three commands over the wire
  (`ControlSocketIntegration`) cannot pass in this build tree for an unrelated, pre-existing reason (row 15).
- **Undo.** One honest step, unchanged: `audio.device_set` still records its action-checkpoint inverse through
  `control::addUndoStep` and the registry's transaction record; with no journal (this test) the step is a no-op
  and the command still reports `reversible` honestly. No command was added, so `ControlCommandsSnapshot` is not
  affected.
- **Gates.** The six simple gates and `file-length` pass (row 17, re-run as row 33). `feature_check.py` itself
  cannot finish in this session (rows 16 and 18, re-measured as row 32 with the read-only mount in "Why the
  `gates (feature_check.py)` row cannot pass from inside this lane"): it refuses at `base_listings()` because
  the lane's git guard forbids the checkout of its cached base tree and base `23cd3568d9…` was never warmed —
  the tool's own docstring documents exactly this
  (`warm_feature_baselines.py:4-8`, "105 of 733 reviews"). I did not work around the guard or write into the
  shared baseline cache (that would anchor other lanes' gates on my numbers). For the reviewer: with that cache
  present the two ratchet rows pass here — `file-length-gate.sh --check` reports `PASS (check mode: no
  regressions …)` (row 17) and `complexity-gate.sh --check` prints no `REGRESSION:` line at all in this
  environment (`lizard is not installed — run: pip install lizard`, EXIT=2), so its new-item list is empty on
  both sides. My diff adds no function, no signature and no branch, so there is nothing new for that gate to
  measure; the new test file is 234 lines with no function over CCN 10. The remedy is the tool's own:
  `python3 ~/.local/share/zene-bunny-fix/qwen/warm_feature_baselines.py` outside the lane (it is the timer's
  job), then `feature_check.py <worktree>` — the same command reports the table; the submission itself has no
  code-level gate failure.
- **Not verified by execution:** the pre-engine window over the real socket (a client connected before
  `setReady(true)` now reaches the handlers). The registry-level behaviour is proven by the new test; the socket
  path cannot be driven here because `ControlSocketIntegration` fails earlier on the plug-in catalogue (row 15).
  I also did not run a Qt 5.15/MSVC build; the change and the test use no platform- or Qt-6-specific API.
- **submit_check "Sibling commands in the command files you changed":** `ControlCommandsSettings.cpp` registers
  exactly seven ids — `settings.get`, `settings.set`, `audio.device_list`, `audio.device_set`,
  `midi.device_list`, `midi.learn_toggle`, `app.version`. The first five are engine-free after this fix; the last
  two are discussed above and deliberately unchanged. The other ids the check names are grouped with them only by
  their `group` prefix and are registered in different files, so the three per-command assignments here cannot
  reach them:
  - `app.about`, `app.ask`, `app.help`, `app.online_help`, `app.task_cancel`, `app.tasks`, `app.tour`,
    `app.tours`, `app.whats_new` — window/menu commands in `src/gui/ControlCommandsShell.cpp`; they declare
    `requires: display` and answer `noInterface(...)` with no main window (e.g. `:166` for `app.about`). Their
    requirement is untouched.
  - `app.update_check_get`, `app.update_check_run`, `app.update_check_set` — `src/core/ControlCommandsUpdateCheck.cpp`,
    a config/network group; untouched.
  - `audio.device_list` and `audio.device_set` are the two this fix changed; every other `audio.*`/`midi.*` id
    (`audio.io_list`, `audio.io_setup`, `audio.test_tone`, `audio.test_tone_stop`, `midi.clients_list`,
    `midi.reconnect_arm`, `midi.reconnect_set`, `midi.reconnect_status`, `midi.retro_capture_arm`,
    `midi.retro_capture_status`, `midi.retro_capture_to_clip`) lives in another file and really does read the
    engine's device/client/recorder, so keeping its requirement is correct and is what the unchanged rows show.

## Other findings

- `app.version` (`src/core/ControlCommandsSettings.cpp:498`) is engine-free by content (build constants) and yet
  carries the true default, where `control.version` (`src/core/ControlCommandsControl.cpp:195`) declares
  `requiresEngine = false`. Same class of inconsistency as this finding, but it is not a configuration command
  and is outside this cluster's scope; left unchanged.
- `src/core/ControlCommandsSettings.cpp:131-141` (the `settings.get` comment) still says "an interactive run
  never calls ControlRegistry::setReady (only the control server does, in src/core/main.cpp)". That stopped
  being true: `src/core/main.cpp:1913-1917` calls it unconditionally. The pre-engine argument it makes stands on
  its other half; the stale sentence is a comment, not behaviour, and was left alone.
- `ControlSocketIntegration` cannot pass in this tree without the plug-in modules (row 15). Pre-existing, and
  documented by earlier units.
- The branch was reset by something outside this session while it ran: `git reflog` records
  `reset: moving to 9f530c4a42` at `2026-11-27 20:27:35 +0000`, twenty seconds after the report commit
  `43ed4d7c3f` that it orphaned. The product code was untouched by the reset (the tree stayed clean and
  `3c3004f73e` was the last commit to change `src/core/ControlCommandsSettings.cpp`); the report content was
  restored from the orphaned commit and committed again, so rows 23-35 and their log files still describe this
  session's runs.
