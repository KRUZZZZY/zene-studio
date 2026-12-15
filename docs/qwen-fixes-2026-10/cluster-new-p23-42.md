FALSE-POSITIVE

# Cluster new-p23-42 — `wasm.set_param` reads `host.param` before bounds validation

Worktree `kads-new-p23-42`, branch `bugs/qwen-new-p23-42`, base and HEAD before this commit `697aa92bb9`
(`050/m0-train-58`). Logs: `~/.config/kads/zene/state/runs/new-p23-42.r1/logs/` (cited as `log NN` below).
Line numbers are today's; the finding's historical 198-217 is `handleSetParam`,
`src/core/ControlCommandsWasmEdit.cpp:188-242`.

The finding's own precondition is false: "when index is outside 0..maxParams-1 and **host.param does not
bounds-check**". `host.param` does bounds-check, and an `index` outside 0..15 cannot reach the handler at all.
No product code was changed.

## The lines the finding points at

`src/core/ControlCommandsWasmEdit.cpp:208-210`

```cpp
	const std::uint32_t slot = static_cast<std::uint32_t>(std::max(index, 0));
	const float previous = host.param(slot);
	if (!host.setParam(slot, value))
```

## 1. `host.param` bounds-checks, so the read cannot leave the 16 slots

`src/wasm/WasmSandboxHost.cpp:196-200`

```cpp
float WasmSandboxHost::param(std::uint32_t index) const
{
	if (m_sandbox == nullptr || index >= abi::maxParams) { return 0.0f; }
	return m_sandbox->param(index);
}
```

The sandbox behind it checks again, `src/wasm/WasmSandbox.cpp:242-249` (`if (index < m_impl->params.size())`); that
array is `std::array<float, abi::maxParams> params{}` (`src/wasm/WasmSandboxInternals.h:53`) and `abi::maxParams` is
16 (`src/wasm/WasmAbi.h:63`). The worst case for a slot past the range is therefore `0.0f`, not an out-of-range read.
`setParam` carries the same guard (`src/wasm/WasmSandboxHost.cpp:189-194`), and it is that guard - not `param` - that
produces the typed refusal at `ControlCommandsWasmEdit.cpp:210-217`.

## 2. `index` cannot be outside 0..15 when the handler runs

`wasm.set_param` declares `index` as `integerProperty(0, static_cast<int>(wasm::abi::maxParams) - 1)` and requires it
(`src/core/ControlCommandsWasmEdit.cpp:287-290`); `integerProperty(min, max)` writes `minimum`/`maximum` into the
schema (`src/core/ControlVocabulary.cpp:90-96`). `ControlRegistry::dispatch` runs
`validateArgs(cmd->argsSchema, args)` (`src/core/ControlRegistry.cpp:255`) and answers `invalid_args` before it calls
the handler (`:287`). `checkRange` (`src/core/ControlSchema.cpp:84-97`) refuses `16` and `-1`; `typeMatches`
(`ControlSchema.cpp:50-52`) refuses a fractional index. `ControlRegistry::invoke` is `dispatch`
(`ControlRegistry.cpp:238-240`), and the undo inverse re-enters through `registry.invoke`
(`src/core/ControlCommandsControl.cpp:391`), so no path skips the gate. The `std::max(index, 0)` at `:208` is dead
defensiveness for wire traffic - the conclusion a previous lane already reached for the negative-index variant
(`docs/bunny-fixes-2026-10-05/cmds2/batch-24.md`, cluster 4951).

## 3. Nothing observable would change even if both guards were bypassed

Slot 99 with a module hosted: `host.param(99)` returns 0.0f, `host.setParam(99, value)` returns false, and the handler
returns the typed `invalid_args` refusal without building a result or a `__transaction`. There is no read outside the
slots, and no state that differs from what the code already does - which is also why the reorder the finding suggests
has no test that could fail without it.

## 4. Callers and siblings checked

| what | where | why it stays consistent |
|---|---|---|
| `wasm.get_state` slot dump | `src/core/ControlWasmSupport.cpp:97-101` | the loop is bounded by `wasm::abi::maxParams` |
| `wasm.set_param` inverse (undo) | `src/core/ControlCommandsControl.cpp:391` | same command, so the same schema gate |
| `wasm.load` / `wasm.unload` | `ControlCommandsWasmEdit.cpp:125-187` | neither reads nor writes a slot |
| device path `wasm.device_load` | `ControlCommandsWasmEdit.cpp:309-405` | writes device settings, not `WasmSandboxHost::param` |

## 5. Test matrix, before any edit

There is no edit to make, so each cell says what the code does now and which existing test pins it; a new test would
only re-assert a guard that already exists.

| path | state the finding is about | what the code does now | pinned by |
|---|---|---|---|
| normal | loaded module, `index` 0..15 | `host.param(slot)` returns the slot's value, `setParam` writes, `previous` and the undo inverse are reported | `tests/control-wasm-sandbox.py:307-327`, `:482-492` (needs a WASM build) |
| failure | `index` 16 or -1 (and a fractional index) | refused `invalid_args` by `validateArgs` before `handleSetParam`; no result, no transaction | `tests/control-wasm-sandbox.py:323-325` |
| failure | no module hosted | typed `not_found` at `ControlCommandsWasmEdit.cpp:191-196`, before any slot is read | `tests/control-wasm-sandbox.py:245-257` |
| limit / exhaustion | `value` outside the f32 range or non-finite | refused `invalid_args` at `:200-206`, slot untouched; the handler has no exhaustion path of its own - it writes one of the 16 slots and spends no fuel | `tests/control-wasm-sandbox.py:318-322` |
| reconfiguration | `wasm.load` / `wasm.unload` between writes | slots belong to the hosted sandbox; the load path replaces it whole (`WasmSandboxHost.cpp:144-147`), so no stale slot value survives | `tests/control-wasm-sandbox.py:291-306` |
| audio thread | none of this runs there | `WasmSandboxHost` is control-thread only (`src/wasm/WasmSandboxHost.h:86-89`): no allocation, lock or queue is added to an audio path by anything here | design note in that header; nothing changed |
| platform/build | any supported platform | needs a WASM-enabled configure; this tree has `WANT_WASM:BOOL=OFF`, so no cell above can be run here | log 01 |

## Why there is no regression test

A regression test has to fail without the change. The change the finding asks for - validate the index before reading,
or call `setParam` first - cannot alter any observable value: the read is bounded and the refusal already happens
before a result exists, so such a test passes both ways and would prove nothing. This build tree also cannot run a
wasm test: `WANT_WASM:BOOL=OFF` (log 01), so `ControlCommandsWasmEdit.cpp` is not compiled - no `Wasm` object under
`build/src/CMakeFiles/lmmsobjs.dir/core`, no `lmmsobjs.dir/wasm` directory, `ctest -N -R Wasm` reports `Total Tests: 0`,
and `strings build/zene` holds no `wasm.set_param` while its positive control `control.undo` is present. The contract
is already covered by `tests/control-wasm-sandbox.py:323-325` ("an index past the 16 slots is invalid_args"), an
integration test that needs a WASM build; it was not run here and this report does not claim it was.

## Commands run in this session

log 01 - `logs/01-build-config.log`, all output saved there:

```
$ sed -n '/WANT_WASM/p' build/CMakeCache.txt                        -> WANT_WASM:BOOL=OFF          EXIT=0
$ ls build/src/CMakeFiles/lmmsobjs.dir/core | sed -n '/Wasm/p'      -> (no output)                 EXIT=0
$ ls build/src/CMakeFiles/lmmsobjs.dir/wasm                         -> No such file or directory    EXIT=2
$ (cd build/tests && ctest -N -R Wasm)                              -> Total Tests: 0               EXIT=0
$ strings -a build/zene | sed -n '/wasm\.set_param/p'               -> (no output)                 EXIT=0
$ strings -a build/zene | sed -n '/control\.undo/p' | head -3        -> control.undo, ...           EXIT=0
```

log 02 - `logs/02-feature-check.log`, the whole table and the unpiped exit code:

```
$ FEATURE_CHECK_LOG_DIR=<logs> python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
feature-check kads-new-p23-42 (base 697aa92bb, 1 changed files; logs in .../new-p23-42.r1/logs)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

log 03 - `logs/03-submit-check.log`, the completion check over the commit that carries this report:

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-42
PRE-SUBMIT CHECK for new-p23-42
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-42.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

## Self-check

1. **The regression test fails with the product change reverted and passes with it.** No test and no product change:
   this is a claim-only FALSE-POSITIVE closure. The reordered read/write the finding proposes has no observable
   effect (section 3), so no red/green pair can exist; saying otherwise would be a fabricated result. `submit_check.py`
   accepts a claim-only closure only when no `src/`, `include/` or `plugins/` file changed, which holds here.
2. **The test is deterministic.** No test was added, so there is no timing, sleep, seam or injected value to name. The
   evidence is source lines plus the build-configuration commands in log 01, all deterministic.
3. **The fix is at the cause and every caller and sibling is consistent.** There is no fix to make: the cause the
   finding names ("host.param does not bounds-check") does not exist (`WasmSandboxHost.cpp:196-200`). Section 4 lists
   the callers and siblings walked, and section 5 is the test matrix for this handler - normal, failure, limit,
   reconfiguration, audio-thread and build - with each cell's existing pin. Those siblings are `wasm.get_state`
   (`ControlWasmSupport.cpp:97-101`), the undo inverse (`ControlCommandsControl.cpp:391`), `wasm.load`/`wasm.unload`,
   and `wasm.device_load`, and none of them reads a slot out of range.
4. **No collateral damage.** No product file, no saved format and no command changed; the commit carries this report
   only (`git show --stat` names one file), so old projects and saved data load exactly as before and no new limit or
   check exists to reject a legitimate caller.
5. **FALSE-POSITIVE evidence.** `src/wasm/WasmSandboxHost.cpp:196-200` (the read is bounded), `WasmSandbox.cpp:242-249`
   (the second bound), `src/core/ControlCommandsWasmEdit.cpp:287-290` + `ControlRegistry.cpp:255` +
   `ControlSchema.cpp:84-97` (an out-of-range index is refused before the handler), and
   `tests/control-wasm-sandbox.py:323-325` (the contract the code meets).

## Other findings

- This build tree cannot exercise the `wasm.*` group at all (`WANT_WASM:BOOL=OFF`, log 01): `src/wasm/*` and
  `src/core/ControlCommandsWasm*.cpp` are not compiled and no `Wasm*` test target exists. Any future job on those
  files needs a WASM-enabled configure first; no regression test for them can run in this tree.
