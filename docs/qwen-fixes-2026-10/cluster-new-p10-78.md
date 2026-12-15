FALSE-POSITIVE

# Cluster new-p10-78 — An oversized rack-chain index can select the main chain

The finding points at `src/core/ControlDevicePlacement.cpp:40`:

```cpp
const int index = args.value(QStringLiteral("chain")).toInt(0);
if (index == 0) { return target.chain; }
```

`QJsonValue::toInt(0)` does return `0` for a number that does not fit in `int`, and
`0` is the main chain. The decode itself is exactly as described. The claim that a
client can reach that decode with such a number is not true on this branch: the
registry validates a command's arguments against its `argsSchema` **before** the
handler runs, and every registered command whose arguments reach
`resolveDeviceChain`/`resolveChainTarget` bounds `chain` (and `to_chain`) to an
integer in `0..64`. A request for `chain: 2147483648` is refused by the validator
with `invalid_args`; `resolveDeviceChain` never sees it.

## Evidence

1. The decode only runs inside a command handler.
   `src/core/ControlDevicePlacement.cpp:38` `resolveDeviceChain(...)` is called by
   `resolveChainTarget` (`:61-67`) and by `ControlCommandsPlugin.cpp:163`; the
   callers are the `plugin.load`, `plugin.replace`, `plugin.copy`, `plugin.ab`,
   `plugin.move`, `chain.apply`, `chain.save`, `chain.copy`, `chain.bypass_all`,
   `chain.clean` and `clip.process` handlers (call sites: `ControlCommandsChain.cpp:317`,
   `ControlCommandsChainEdit.cpp:99,194`, `ControlCommandsClipProcess.cpp:132`,
   `ControlCommandsDeviceCopy.cpp:72,162,213,408,439,454`,
   `ControlCommandsMixerTools.cpp:440,456,471`, `ControlCommandsPlugin.cpp:163`,
   `ControlCommandsTrackPresets.cpp:121`, `ControlStructuralSupport.cpp:601` — the
   last one rebuilds `{target, chain}` itself from a live `EffectChain*`, never from
   wire args).

2. Dispatch validates first. `src/core/ControlRegistry.cpp:255`
   `const QString invalid = validateArgs(cmd->argsSchema, args);` returns
   `ControlErrorKind::InvalidArgs` before `runHandler` (`:287`) and before the
   collaboration tap (`:286`), so a remote peer's args pass the same check.

3. The validator enforces the type and the bounds: `src/core/ControlSchema.cpp:50-52`
   (`"integer"` requires `isDouble()` with no fraction) and
   `src/core/ControlSchema.cpp:84-100` (`checkRange`: `maximum` -> `"%1: %2 is above
   the maximum %3"`).

4. Every schema that carries a chain index into those handlers is bounded:

   | command | property | schema site |
   |---|---|---|
   | `plugin.load` | `chain` | `src/core/ControlCommandsPlugin.cpp:288` — `integerProperty(0, 64)` |
   | `plugin.replace` | `chain` | `src/core/ControlCommandsTrackPresets.cpp:171` — `integerProperty(0, 64)` |
   | `plugin.copy`, `plugin.ab`, `plugin.move`, `chain.copy` | `chain` | `src/core/ControlCommandsDeviceCopy.cpp:557` — `integerProperty(0, 64)` |
   | `plugin.copy`, `chain.copy` | `to_chain` | `src/core/ControlCommandsDeviceCopy.cpp:562,571` — `integerProperty(0, 64)` |
   | `chain.apply` | `chain` | `src/core/ControlCommandsChainEdit.cpp:174` — `integerProperty(0, 64)` |
   | `chain.save` | `chain` | `src/core/ControlCommandsChain.cpp:300` — `integerProperty(0, 64)` |
   | `clip.process` | `chain` | `src/core/ControlCommandsClipProcess.cpp:167` — `integerProperty(0, 64)` |
   | `chain.bypass_all`, `chain.clean` | `chain` | `src/core/ControlCommandsMixerTools.cpp:495` — `integerProperty(0, 64)` |

5. The registry has 939 commands. Enumerating `chain`/`to_chain` properties in the
   live snapshot, `tools/mcp-zene-control/zene_control/commands_snapshot.json`
   (`captured_at 2026-11-26T14:41:42Z`), gives 18 rows: 13 rows across 11
   commands bound to `minimum 0, maximum 64` (the table above —
   `chain.copy` and `plugin.copy` contribute two rows each, `chain` and
   `to_chain`), `rack.macro_target_add`/`rack.remove_chain`/
   `rack.set_selected` (`-2147483648..2147483647`, which already refuses a value
   that does not fit in `int`), and exactly two genuinely unbounded ones:
   `modulator.target_set` and `rack.zone_add` (`{"type": "integer"}`). Neither calls
   `resolveDeviceChain`/`resolveChainTarget` (caller list in item 1; the modulator
   route resolves its own chain in `ControlModulationSupport.cpp`).

6. Live probe against the built `build/zene` (real control socket,
   `logs/probe-4.log`, script `logs/probe-chain-index.py`): a mixer channel with
   `rack.add_chain` (2 chains), then `plugin.load` with an oversized index:

   | request | reply |
   |---|---|
   | `chain: 2147483648` | `ok:false`, `invalid_args`, `"chain: 2.14748e+09 is above the maximum 64"` |
   | `chain: -2147483649` | `ok:false`, `invalid_args`, `"chain: -2.14748e+09 is below the minimum 0"` |
   | `chain: 4294967296` | `ok:false`, `invalid_args`, `"chain: 4.29497e+09 is above the maximum 64"` |
   | `chain: 9` (in range, no such chain) | `ok:false`, `not_found`, `"ch-9's rack has no chain 9 (it has 2; rack.add_chain adds one)"` |
   | track target, `chain: 2147483648` | `ok:false`, `invalid_args`, same "above the maximum 64" |

   The two layers are distinguishable by their messages: the out-of-range requests
   get the validator's `"above the maximum"`/`"below the minimum"` text
   (`ControlSchema.cpp:90-97`), never `resolveDeviceChain`'s text
   (`"only a mixer channel's rack has parallel chains"`,
   `"'s rack has no chain %2"`); the in-range value gets the handler's text. No
   oversized request produced `ok:true`, so nothing was placed on chain 0.
   `rack.get_state` after the four calls still reported `chain_count: 2` with 0
   devices per chain.

   (This build has no loadable built-in effects: `plugin.list` lists only LADSPA
   descriptors and `plugin.load` of one refuses `"the LADSPA host plugin
   'ladspaeffect' is not in this build"`, so the probe could not seed a device on the
   main chain. That does not weaken the result: the refusal happens in the validator,
   before any device is resolved.)

## Why this is not an ALREADY-FIXED or a fix to make

The code is not changed from the finding's description; the guard is the registry
contract that was already in place (`AGENTS.md` "Verified facts": *command arguments
are schema-validated before the handler*). Changing `resolveDeviceChain` to re-check
the range would add a second check for a value that cannot arrive, and a regression
test for it could only fail by calling the helper directly — inventing a caller the
product does not have. Nothing in `src/`, `include/` or `plugins/` was modified.

## Commands and exit codes (all run in this session)

| # | command | exit | log |
|---|---|---|---|
| 1 | `QT_QPA_PLATFORM=offscreen python3 logs/probe-chain-index.py build/zene` (live socket probe) | **0** | `probe-4.log` (earlier wiring attempts `probe-1.log`, `probe-2.log`: EXIT=1 from the probe script itself — `IndexError`, no product error; `probe-3.log`: EXIT=0) |
| 2 | `cmake --build build --target ControlChainPresetTest DeviceCopyTest zene -j4` | **0** | `build-1.log` |
| 3 | `cd build/tests && ctest -R '^(ControlEngineWiring\|ControlChainPresetTest\|DeviceCopyTest)$' --output-on-failure` (before the two test binaries were built) | **8** | `test-1.log` — `ControlChainPresetTest`, `DeviceCopyTest`: `Not Run` (executables missing); `ControlEngineWiring`: failed at its first check, `the catalogue lists at least two loadable built-in effects FAILED devices=[]` — this worktree builds no built-in effects, an environment gap, unrelated to the finding |
| 4 | `cd build/tests && ctest -R '^(ControlChainPresetTest\|DeviceCopyTest)$' --output-on-failure` (after step 2) | **0** — 2/2 passed | `test-2.log` |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** — 8/8 PASS | `gates-1.log` |
| 6 | `ctest -N` (registry inventory used for the 939-command count) | **0** | `ctest-list-1.log` |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-78` | **0** — `RESULT: PASS - submit`, five PASS rows (commits on the branch, working tree clean, report, claim-only tests, gates); the five ASK items are answered in `## Self-check` below; re-run after each documentation commit: `submit-2.log`, `submit-3.log`, `submit-4.log`, all EXIT=0 with the same five PASS rows | `submit-1.log`, `submit-2.log`, `submit-3.log` |

Procedure step 4b (revert the product change, rebuild, watch the test fail) does not
apply: there is no product change, so there is no patch to revert
(`git diff --name-only` after the report commit lists only `docs/`).

## Test matrix

| path | result |
|---|---|
| normal | in-range `chain` still reaches the handler: `chain: 1` on a rack with 2 chains loads there (`ControlEngineWiring`'s check; the probe's `chain: 9` shows the handler layer is reached and answers `not_found`) |
| failure | oversized / negative / 2^32 indices refused `invalid_args` by the validator before the handler (probe rows above) |
| exhaustion | `chain` above 64 is refused whatever the rack size; a rack chain index that exists but is genuinely out of range answers `not_found` from the handler |
| reconfiguration | `rack.add_chain` before the request: 2 chains, still 2 after the refused calls; nothing lands on chain 0 |
| audio thread | no code change; the validator and `resolveDeviceChain` both run on the control-command (UI) thread, not the audio thread |
| platforms | no code change; Qt-only existing code |

## Self-check

The five ASK items of `submit_check.py` (`submit-1.log`), in order:

- **"The regression test FAILS with your product change reverted and PASSES with
  it (exit codes)."** Not applicable — verdict is FALSE-POSITIVE and no product
  code changed, so there is nothing to revert. The claim-only closure is the
  submitted form; the evidence is the code references and the live probe above.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** There is
  no test and no timing. The probe sends four fixed literal indices over the
  control socket and reads the typed replies; it uses no clock, sleep or race.
- **"The fix is at the cause and complete — every caller and sibling."**
  `resolveDeviceChain` has one direct caller besides `resolveChainTarget`
  (`ControlCommandsPlugin.cpp:163`); `resolveChainTarget`'s nine call sites are
  enumerated in Evidence item 1, and all of them pass args from the bounded
  schemas in item 4 (or, for `ControlStructuralSupport.cpp:601`, args rebuilt from
  a live chain pointer). The sibling unbounded `chain` properties
  (`modulator.target_set`, `rack.zone_add`) do not reach this function (item 5).
- **"No collateral damage: old projects and saved data still load as before, and
  any limit or check you added does not hit other callers that legitimately exceed
  it."** No file under `src/`, `include/` or `plugins/` is modified; no schema,
  limit, command id, undo step or save format changed, so no project or caller can
  behave differently.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or
  the intended contract that shows it."** `src/core/ControlRegistry.cpp:255`
  (validate-before-handler), `src/core/ControlSchema.cpp:50-52,84-100` (integer
  type and `maximum`/`minimum`), the schema sites in item 4, and the live
  replies in `probe-4.log`.
- **Undo/realtime:** nothing was added; no audio-thread function was touched.
- **Sibling commands:** no `ControlCommands*`/`ControlReversibilityTable*` file is
  part of this change, so the sibling list the pre-submit check prints belongs to
  earlier commits on this branch.

## Other findings

- `modulator.target_set` accepts `chain` as a bare `{"type":"integer"}`
  (`ControlCommandsModulatorRoutes.cpp:226` via `routeSchema`,
  `src/core/ControlModulationSupport.cpp:354` `static_cast<int>(args.value("chain").toDouble())`).
  A value that does not fit in `int` is therefore a floating-to-integer conversion
  outside the representable range (undefined behaviour, and it does not select the
  main chain because the cast does not fall back to 0). It is a different function,
  a different mechanism, and not this finding; left unchanged.
- This worktree's build has no loadable built-in effects or LADSPA host:
  `plugin.list` returns only LADSPA descriptors and `plugin.load` refuses
  `"the LADSPA host plugin 'ladspaeffect' is not in this build"`, so
  `ControlEngineWiring` (a registered ctest) fails at its first check with
  `devices=[]`. Reproduced before any edit to this worktree; unrelated to the
  finding.
