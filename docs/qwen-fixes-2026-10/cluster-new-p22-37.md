FIXED

# cluster new-p22-37 — `mixer.create_return` accepted an explicit empty name

new-p22-37: FIXED

Finding (Luna patrol, BUG 14): "`createReturn` accepts an empty name — `name` defaults to `Return` only when
absent; an explicit empty string is accepted and stored as the channel name … fix: trim and reject empty
names." It names `src/core/ControlCommandsMixerTools.cpp:176`; the line has moved to `:179-180` on this branch.

## Verdict: REAL (before the fix, in this worktree)

| Evidence | Where |
|---|---|
| the handler read the name *with a default*, so only a value of another JSON type fell back: `const QString name = args.value(QStringLiteral("name")).toString(QStringLiteral("Return"));` and then stored it: `made->m_name = name;` in `buildReturn` | `src/core/ControlCommandsMixerTools.cpp:179` (base; guard added at `:180`), `:154` |
| Qt's contract: "If type() is not String, the defaultValue will be returned" — an empty string **is** a String, so `""` is returned, never `"Return"` | Qt 6.12 `QJsonValue::toString(const QString &defaultValue) const`, `qjsonvalue.html#toString-1` (qt_documentation_read, this session) |
| the schema cannot catch it: `name` is declared `stringProperty()` = `{"type":"string"}` | `src/core/ControlVocabulary.cpp:70-73`, `:504-507` |
| and the validator only checks the type name, not the length: `if (type == QLatin1String("string")) { return value.isString(); }` | `src/core/ControlSchema.cpp:42`; the check runs before the handler at `src/core/ControlRegistry.cpp:255-259` |
| observed, not inferred: at base a call with `name: ""` returned `ok` and created the channel — the new regression slot failed exactly there | `logs/test-8-red-moved.log`, `FAIL! : MixingRoutingTest::aReturnNameMustNotBeEmpty() '!refused.ok' returned FALSE` at `MixingRoutingTest.cpp(521)` |

## Fix (product code, 4 lines, one file)

`src/core/ControlCommandsMixerTools.cpp:176-180`:

```cpp
	// 'name' defaults only when it is LEFT OUT: an explicit empty or blank one was
	// stored as the channel's name, making a return that no strip, mixer.find or
	// project file can tell apart from any other nameless bus (BUG 14).
	const QString name = args.value(QStringLiteral("name")).toString(QStringLiteral("Return"));
	if (name.trimmed().isEmpty()) { return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'name' must not be empty")); }
```

The refusal runs before `buildReturn()`, so a refused call creates no channel, adds no send and records no
undo step. The name left out still becomes `"Return"`; a real name is stored exactly as given, because the
trim is only the emptiness test (the same rule `src/core/ControlCommandsDrumRack.cpp:371` already uses:
`edit->name.trimmed().isEmpty()` refuses, the raw name is what is stored). No schema, description, result
key, undo step or save format changed — `tools/mcp-zene-control/zene_control/commands_snapshot.json:14729`
(the ControlCommandsSnapshot canary) is untouched.

## Test matrix

| Path | What it pins | Where |
|---|---|---|
| normal | `name` left out is `"Return"`: the reply's `name`, the channel's `m_name`, `isBus()`, and one `control.undo` removes the channel again | `MixingRoutingTest::aReturnNameMustNotBeEmpty` |
| normal | a named return (`"Plate"`) keeps its name and is a bus fed by a send from the chosen channel | existing `MixerToolsTest::aReturnIsABusyFedByASend` (passes, `test-9-green-family.log`) |
| failure | `name: ""` → `!ok`, `InvalidArgs`, no channel, no undo step | `aReturnNameMustNotBeEmpty` |
| failure | `name: "   "` (blank) → same refusal | `aReturnNameMustNotBeEmpty` |
| reconfiguration | `control.redo` after the undo rebuilds the return **with the recorded name** (the redo lambda re-runs `buildReturn` with the captured `name`), then one undo puts the mixer back | `aReturnNameMustNotBeEmpty` |
| exhaustion | none exists: mixer channels are an unbounded vector, `Mixer::createChannel()` has no failure return (`docs/specs/SPEC-dynamic-routing.md:32`, `cluster-new-p21-30.md`) — nothing to exhaust | — |
| audio thread | untouched: `createReturn` is a control-command handler on the control thread; the added work is one `QString::trimmed()` before any channel is built. Nothing in `process()`, `mixMaster()`, a play handle or a channel render path changed | `git diff` in `fix.patch` |
| platforms | one `QString::trimmed()` and one `QJsonObject::value` — Qt 4-era API present in Qt 5 and Qt 6, no platform branch, no new include, no new build requirement | — |
| timing | the slot injects nothing: no sleep, no timer, no thread, no tolerance; every value it reads (`numChannels`, `undoDepth`, `m_name`) is written synchronously by `ControlRegistry::instance()->invoke()` | — |

## Commands and results

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-37.r1/logs`.

### Where the test lives, and why (two attempts)

The test was first written in `tests/src/core/MixerToolsTest.cpp` (the file that covers the command). It
worked (RED 8, GREEN 0 below) but the file-length ratchet refused the tree:

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target MixerToolsTest -j4` | 0 | `build-1-red.log` |
| 2 | `cd build/tests && ctest -R "^MixerToolsTest$" --output-on-failure` | **8** — `FAIL! : anEmptyReturnNameIsRefused() '!refused.ok' returned FALSE`, `Loc: [MixerToolsTest.cpp(229)]` | `test-1-red.log` |
| 3 | `cmake --build build --target MixerToolsTest zene -j4` | 0 | `build-2-green.log` |
| 4 | `cd build/tests && ctest -R "^MixerToolsTest$" --output-on-failure` | 0 | `test-2-green.log` |
| 5 | `cd build/tests && ./MixerToolsTest -v1` | 0 — `PASS : MixerToolsTest::anEmptyReturnNameIsRefused()` | `test-3-green-direct.log` |
| 6 | `python3 …/feature_check.py <worktree>` | **1** — `FAIL file-length  NEW: new file over 500 lines: tests/src/core/MixerToolsTest.cpp (521)` | `gates-1.log` |

`MixerToolsTest.cpp` was at 498 of the 500 **code** lines the gate counts (its header: blank and
comment-only lines do not count, `tests/file-length-gate.sh:9-16`), so it has room for 2 more. A separate
binary was the next attempt — the precedent in this tree (`tests/src/core/MixerOrderByTracksTest.cpp`,
`tests/fork-sources.txt:52` "Its own binary because LibraryBrowserTest.cpp … is at the file-length
ratchet") — and it cannot be built in this lane:

| # | Command | EXIT | Log |
|---|---|---|---|
| 7 | `cmake -S . -B build` | **97** — `bunny-guard: configuring is the parent's job; the lane build tree is already configured.` | `build-7-configure.log` |
| 8 | `cmake --build build --target MixerReturnNameTest MixerToolsTest -j4` | **2** — `make: *** No rule to make target 'MixerReturnNameTest'.  Stop.` | `build-6-newtest.log`, `build-8-newtest.log` |

The new-file route was dropped and its drafts reverted (`git checkout --` the four manifests, the file
removed and unstaged; the abandoned file is kept verbatim as `abandoned-new-file-route.log`). The test moved
into `tests/src/core/MixingRoutingTest.cpp` — the routing file that already exercises sends and returns
(its header: "the return the faders show by name") and has headroom:

| # | Command | EXIT | Log |
|---|---|---|---|
| 9 | `bash tests/file-length-gate.sh --check --scope fork` | 0 — `PASS (check mode: no regressions)`; 4 fork files exceed 500, none of them the two touched here | `gates-0-file-length.log` |
| 10 | `cmake --build build --target MixingRoutingTest -j4` | 0 | `build-9-moved-test.log` |
| 11 | `cd build/tests && ctest -R "^MixingRoutingTest$" --output-on-failure` | 0 | `test-7-green-moved.log` |

### 4b — the delivered test fails without the fix and passes with it

| # | Command | EXIT | Log |
|---|---|---|---|
| 12 | `git diff -- src/core/ControlCommandsMixerTools.cpp > …/logs/fix.patch` | 0 (`DIFF_EXIT=0`) | `fix.patch`, `fix.patch.steps` |
| 13 | `git apply -R …/logs/fix.patch` | 0 (`APPLY_R_EXIT=0`); `git diff --stat` then showed only `tests/src/core/MixingRoutingTest.cpp` | `fix.patch.steps` |
| 14 | `cmake --build build --target MixingRoutingTest -j4` | 0 | `build-10-red.log` |
| 15 | `cd build/tests && ctest -R "^MixingRoutingTest$" --output-on-failure` | **8** — `FAIL! : MixingRoutingTest::aReturnNameMustNotBeEmpty() '!refused.ok' returned FALSE. (mixer.create_return must refuse an empty name)`, `Loc: [../../tests/src/core/MixingRoutingTest.cpp(521)]`; `Totals: 15 passed, 1 failed` | `test-8-red-moved.log` |
| 16 | `git apply …/logs/fix.patch` | 0 (`APPLY_EXIT=0`) | `fix.patch.steps` |
| 17 | `cmake --build build --target MixingRoutingTest zene -j4` | 0 | `build-11-green.log` |
| 18 | `cd build/tests && ctest -R "^(MixingRoutingTest\|MixerToolsTest\|MixerStripTest\|MixerOrderByTracksTest\|ControlVcaCommandsTest)$" --output-on-failure` | 0 — `100% tests passed out of 5` | `test-9-green-family.log` |
| 19 | `cd build/tests && ./MixingRoutingTest -v1` | 0 — `PASS : MixingRoutingTest::aReturnNameMustNotBeEmpty()` | `test-10-green-direct.log` |

The same loop was run earlier on the in-file version of the test (steps 2/4/5 above and
`test-4-red-reverted.log`, exit 8, `Loc: [MixerToolsTest.cpp(229)]` after the identical revert/rebuild).

### Gates

| # | Command | EXIT | Log |
|---|---|---|---|
| 20 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — `PASS` on fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length; `RESULT: PASS` | 0 | `gates-2.log` (2 changed files, before this report existed) |
| 21 | the same command after this report was committed and registered — same table, `RESULT: PASS` | 0 | `gates-3.log` (4 changed files) |

## Audit — callers, siblings, and what else could see the value

- **Callers of `mixer.create_return`** (searched for `create_return` over the worktree): the command table
  itself (`ControlCommandsMixerTools.cpp:504-507`), the GUI menu item
  `src/gui/shell/ShellCommandMenus.cpp:422` which passes `name: "Return"` explicitly, the reversibility
  record (`src/core/ControlReversibilityTableDevices.cpp:259`), the MCP snapshot (description only), and the
  tests. No internal caller passes an empty name, so no caller is newly refused; the GUI keeps working and a
  user who clears the dialog's `name` field now gets a typed refusal instead of a nameless bus.
- **The one function both paths share**: `buildReturn()` (`:144-166`) is called only by `createReturn` and by
  the redo lambda that `createReturn` records (`:188-194`). The redo runs with the name that already passed
  the guard, so undo and redo stay one honest step and cannot resurrect an empty name. `tests/src/core/
  MixingRoutingTest.cpp` pins that redo.
- **Siblings in the same command file** (`mixer.options`, `send_enable`, `find`, `adjust`,
  `order_by_tracks`, `vca.color_members`, `chain.bypass_all`, `chain.clean`): none of them takes a channel
  name, so none needs the same guard. No other control command stores a name into `MixerChannel::m_name`
  (the GUI's rename line edit owns that, journalless, and is outside this finding).
- **No collateral damage to data**: nothing here is serialised. A project saved before this fix with an
  empty-named return loads exactly as before (the loader does not call the command); only new calls with an
  explicit empty or blank name are refused, and a name of one or more non-space characters is stored
  unchanged, including surrounding spaces.
- **Realtime and undo**: the handler is control-thread code; nothing was added to a process/render path, no
  allocation, lock, wait or log on the audio thread, and the undo step count is unchanged (the slot asserts
  `undoDepth` does not move on a refusal). No control command was added.

## Other findings

- This lane's build tree cannot gain a CMake target: `cmake -S . -B build` is refused by the guard
  (`build-7-configure.log`, exit 97) and `cmake --build` answers `No rule to make target`
  (`build-8-newtest.log`, exit 2). Any future fix in this lane that needs a new test binary will have the
  same wall; registering a test in an existing target is the only route.
- `tests/file-length-gate.sh --check` reports one unrelated improvement, `src/wasm/WasmSandbox.cpp` is now at
  or below 500 code lines (`gates-0-file-length.log`). Not touched here; a re-anchor is the owner's call.

## Self-check

Answers to the pre-submit check's six ASK items, in its own order, each with the evidence above.

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** RED:
   `git apply -R logs/fix.patch` (`fix.patch.steps`, `APPLY_R_EXIT=0`) → `cmake --build build --target
   MixingRoutingTest -j4` (exit 0, `build-10-red.log`) → `ctest -R "^MixingRoutingTest$" --output-on-failure`
   **exit 8**, `FAIL! : MixingRoutingTest::aReturnNameMustNotBeEmpty() '!refused.ok' returned FALSE`,
   `Loc: [../../tests/src/core/MixingRoutingTest.cpp(521)]` (`test-8-red-moved.log`). GREEN: `git apply
   logs/fix.patch` (`APPLY_EXIT=0`) → `cmake --build build --target MixingRoutingTest zene -j4` (exit 0,
   `build-11-green.log`) → same ctest **exit 0** (`test-9-green-family.log`) and `./MixingRoutingTest -v1`
   **exit 0** with `PASS : MixingRoutingTest::aReturnNameMustNotBeEmpty()` (`test-10-green-direct.log`).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It uses no seam and needs none: every
   value it asserts (`numChannels()`, `Engine::projectJournal()->undoDepth()`, `MixerChannel::m_name`) is
   written synchronously by `ControlRegistry::instance()->invoke()` on the calling thread; there is no timer,
   no sleep, no thread, no tolerance window and no injected timestamp. `initTestCase` stops the audio device
   (`stopProcessing()`), so no render thread can move the channel list while the slot runs.
3. **The fix is at the cause and complete: every caller and sibling of what was changed was checked and stays
   consistent.** Callers of `mixer.create_return`: the command table (`ControlCommandsMixerTools.cpp:504-507`),
   the GUI menu item (`src/gui/shell/ShellCommandMenus.cpp:422`, `name: "Return"`), the reversibility record
   (`src/core/ControlReversibilityTableDevices.cpp:259`) and the tests — none passes an empty name, so none is
   newly refused. The one shared worker, `buildReturn()` (`:144-166`), is reached only from the handler and
   from the undo step's redo lambda (`:188-194`), which re-runs with the already-validated name; the
   regression's redo case pins that. The wider value, `QString name`, flows into `MixerChannel::m_name` and
   into the reply's `name`; both are now non-blank on every successful call. No other control command writes a
   channel name from its arguments (searched `m_name = args` and the mixer command files).
4. **No collateral damage.** Nothing is serialised: a project saved before this fix, including one with an
   empty-named return, loads exactly as before because the loader does not call the command. The checks added
   are an emptiness test on a *name*, not a numeric limit, so no caller that legitimately exceeds a bound is
   affected; a name with any non-space character — including surrounding spaces and a name of one character —
   is accepted and stored exactly as given (`name.trimmed().isEmpty()` is the test, the raw `name` is stored),
   the same rule `ControlCommandsDrumRack.cpp:371` already uses. The schema, description, result keys, undo
   step count and the `commands_snapshot.json` canary are unchanged.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The code that showed the
   finding REAL is quoted in "Verdict" (`ControlCommandsMixerTools.cpp:179` at base, `:154`,
   `ControlVocabulary.cpp:70-73`, `ControlSchema.cpp:42`, `ControlRegistry.cpp:255`, Qt's
   `QJsonValue::toString(defaultValue)` contract) and the failing run is `test-8-red-moved.log`.
6. **Sibling commands in the command files changed.** Only `src/core/ControlCommandsMixerTools.cpp` changed,
   and only its `createReturn` handler (`:176-180`). Of the listed siblings, `chain.bypass_all` and
   `chain.clean` are the two that also live in this file (registered at `:542-547`, handlers `bypassAll` and
   `clean`); each only toggles or removes devices in a chain (the latter through `removeDevicesRecorded`) and
   neither creates a channel nor reads a `name`, so neither is affected — and `MixerToolsTest`, which
   exercises both, still passes (`test-9-green-family.log`).
   The rest are in other files and cannot reach this code: `chain.apply`, `chain.copy`, `chain.get_state`,
   `chain.list`, `chain.receive`, `chain.remove`, `chain.rename`, `chain.save` are the chain-preset and
   chain-copy commands (`ControlChainPresetTest` / `tests/control-chain-presets.py`), and `meter.arm`,
   `meter.get_state`, `meter.input`, `meter.inputs`, `meter.measure_file` are the meter commands — none calls
   `createReturn` or `buildReturn` (no match for either name outside this file), and none was edited. The
   mixer-tool siblings in the same file (`mixer.options`, `mixer.send_enable`, `mixer.find`, `mixer.adjust`,
   `mixer.order_by_tracks`, `vca.color_members`) take no channel name and are untouched.

Registration and gates, for completeness: no new product or test source was added, so no manifest entry was
needed for them — both changed files are already registered (`tests/fork-sources.txt:2964-2965` for
`MixerToolsTest.cpp` / `MixingRoutingTest.cpp`; `src/core/ControlCommandsMixerTools.cpp` in the sorted block) —
and this report is registered at the end of `tests/fork-sources.txt`, as the other cluster reports are.
`python3 …/feature_check.py <worktree>` printed `RESULT: PASS` with all eight rows PASS (exit 0,
`gates-2.log`). The temporary `tests/CMakeLists.txt`, `tests/all-sources.txt`, `tests/fork-sources.txt` and
`tests/upstream-modifications.txt` edits made for the abandoned new-file route were reverted before the
commit. No skip and no `QEXPECT_FAIL` was added anywhere.

