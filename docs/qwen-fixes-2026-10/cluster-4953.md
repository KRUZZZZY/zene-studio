FIXED

# Cluster 4953 — An unreadable WASM directory is reported as an empty module list

`wasm.list` with an existing directory that the process may not read answered **ok** with
`count: 0` — "this build can host nothing" — although the directory held a `.wat`. It now
answers the documented typed `not_found`, and a regression check drives the real command
over `--control-socket` and fails without the fix.

## Evidence that it was real (code and contract)

- `src/core/ControlCommandsWasm.cpp:148-156` — `collectModules` refused only when
  `QDir::exists()` was false. `exists()` does not establish readability: the process may
  `stat` the directory (that needs only search permission on its parent) while `opendir`
  is refused, so `entryInfoList` was empty and the caller took the success path.
- The function's own doc comment (`:145-147`) promises "-1 when `root` is not a readable
  directory (which the caller reports as a typed error rather than as 'no modules')", and
  the refusal text (`:183-190`) says "no readable directory at '%1'".
- `src/core/ControlReversibilityTablePassive.cpp:412-419` states the same contract as the
  command's A16 row: "A 'root' that is not a readable directory is a typed not_found naming
  the default rather than an empty module list, so a mis-typed path cannot read as 'this
  build can host nothing'".
- Measured, not inferred (`logs/probe-1.log`, Qt 6 on this box, uid 1000): a mode-0000
  directory gives `exists=true isReadable=false entries=0 allEntries=0`.

## The fix

`src/core/ControlCommandsWasm.cpp:156` — one condition at the cause:

```cpp
if (!dir.exists() || !dir.isReadable()) { return -1; }
```

`QDir::isReadable()` is the permission rule the doc comment and the A16 row state, and the
codebase already uses it for the same question (`src/gui/FileBrowser.cpp:394`, `:1207`).
Nothing else changed: `handleList` already maps `-1` to `ErrorKind::NotFound` with the
"no readable directory" message (`:183-190`), the command stays `mutating=false`
(no undo step, no transaction), no command id was added or removed, and `wasm.list` has no
other directory-listing sibling (`QDir`/`entryInfoList`/`entryList` appear only here in the
four `wasm.*` translation units). `wasm.load` takes a file path, not a directory, and
already refuses a missing one typed `not_found`.

## Test matrix (procedure step 3)

| path | case | expectation | where it is proven |
|---|---|---|---|
| normal | existing readable root, the 8 assembled demo modules | ok, `count: 8`, every `format: "wat"` | existing check "wasm.list enumerates the eight demo modules" |
| normal | existing readable root with a non-module file | only loadable formats listed | existing check "wasm.list finds the #614 example under tests/data" |
| normal | a second root in the same session (root reconfiguration) | the new root is listed, nothing cached | existing checks: `DEMO_DIR` then `ABI_DIR` |
| failure | root that does not exist | typed `not_found` | existing check "a bad root and a bad module path are both not_found" |
| failure | root that exists but cannot be listed (mode 0000, holds a module) | typed `not_found`, NOT ok with `count: 0` | **new** "a root this process cannot list is not_found, not an empty list" |
| exhaustion | not applicable: `wasm.list` has no count or byte budget; the listing is the whole directory by contract | — | stated here rather than invented |
| audio thread | `wasm.list` is a read command (`requiresEngine=false`, never called from render code); the fix adds one `stat` on the control thread | unchanged | `src/core/ControlReversibilityTablePassive.cpp:412` |
| platform | `QDir::isReadable()` is Qt 4-era API, no Qt 6-only call; the product change stays inside the `WANT_WASM`-only translation unit | builds both ways | WASM-ON build below; the WASM-OFF tree is unaffected (the file is not compiled there) |

## Regression test

`tests/control_wasm_unlistable_root.py` — `check_unlistable_root`, appended to the existing
wasm socket transcript's check list by two lines in `tests/control-wasm-sandbox.py`
(ctest `ControlWasmSandbox`). It creates a directory with `tempfile.mkdtemp`, writes one
`.wat` into it, `chmod 0o000`, calls the registered command, and asserts the reply is
`not_found`; the bits are restored in a `finally` so the tree can be removed.

Determinism: no sleeps, no wall-clock timing and no race. The fixture is filesystem state
created before the call, the call is one synchronous control-socket round trip on an
instance the harness has already reported ready, and the rule is the directory's permission
bits (Qt's `isReadable`), so the expectation does not depend on the uid. A pre-existing
`tempfile.TemporaryDirectory` in the same file already uses the same mechanism.

The check lives in its sibling because of Gate 7: with it inline the transcript reached 540
code lines (`logs/gate-1-feature-check.log`, and 501 in an earlier shape,
`logs/gate-2-feature-check.log`), over the 500-line cap. Splitting a python test's half into
its own file is this repo's recorded practice (`tests/control_note_editor_entry.py`, noted in
`tests/fork-sources.txt`). The new file is registered in `tests/fork-sources.txt`.

## Commands and exit codes (all logs in /home/kruzzzzy/.config/kads/zene/state/runs/4953.r1/logs)

| What | Exact command | Exit | Log |
|---|---|---:|---|
| WASM-ON configure (this tree came configured `WANT_WASM:BOOL=OFF`; the wasm command group is not compiled there) | `cmake -S . -B build -DWANT_WASM=ON` (with a copy of the pinned wasmtime C API at `third_party/wasmtime`, see the build note) | 0 | `configure-1.log` |
| Build the sandbox binary and fixtures | `cmake --build build --target zene wasm-modules -- -j4` | 0 | `build-1.log` |
| **RED, first shape** (check inline in the transcript) | `ctest -R ControlWasmSandbox --output-on-failure` | **8** | `test-1-red.log` |
| GREEN build | `cmake --build build --target zene -- -j4` | 0 | `build-2-green.log` |
| **GREEN** | `ctest -R ControlWasmSandbox --output-on-failure` | **0** | `test-2-green.log` |
| GREEN, transcript table | `ctest -V -R ControlWasmSandbox` | 0 | `test-3-green-verbose.log` |
| 4b — product diff saved | `git diff -- src/core/ControlCommandsWasm.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| 4b — reversed | `git apply -R .../logs/fix.patch` | 0 | `reversal-1.log` |
| 4b — rebuilt without the fix | `cmake --build build --target zene -- -j4` | 0 | `build-3-reversed.log` |
| 4b — **test FAILS without the fix** | `ctest -R ControlWasmSandbox --output-on-failure` | **8** | `test-4-red-reversed.log` |
| 4b — restored | `git apply .../logs/fix.patch` | 0 | `reversal-2.log` |
| 4b — rebuilt with the fix | `cmake --build build --target zene -- -j4` | 0 | `build-4-restored.log` |
| 4b — **test PASSES with the fix** | `ctest -R ControlWasmSandbox --output-on-failure` | **0** | `test-5-restored.log` |
| Family, first pass (before the C++ test targets and the `wasm_effect` plugin were built) | `ctest -R 'ControlWasm' --output-on-failure` | 8 | `test-6-family.log` |
| Missing family targets built | `cmake --build build --target ControlWasmRenderTest wasm_effect WasmSandboxTest WasmAbiConformanceTest -- -j4` | 0 | `build-5-wasmtargets.log` |
| Family, second pass | `ctest -R 'Wasm' --output-on-failure` | 8 | `test-7-wasm-family.log` |
| Missing pool/fuel targets built | `cmake --build build --target WasmWorkerPoolTest WasmSandboxHostFuelTest -- -j4` | 0 | `build-6-wasmtest-targets.log` |
| **Whole WASM family with the fix** — 6 of 7 pass; only `ControlWasmDevice` fails | `ctest -R 'Wasm' --output-on-failure` | 8 | `test-8-wasm-family-withfix.log` |
| `ControlWasmDevice` with the product patch reversed (pre-existing proof) | `git apply -R .../fix.patch`, `cmake --build build --target zene -- -j4`, `ctest -R '^ControlWasmDevice$' --output-on-failure` | 0 / 0 / **8** | `test-9-device-reversed.log` |
| `ControlWasmDevice` with the patch restored — the same two checks fail | `git apply .../fix.patch`, rebuild, `ctest -R '^ControlWasmDevice$' --output-on-failure` | 0 / 0 / **8** | `test-10-device-restored.log` |
| Gates, first shape | `python3 .../feature_check.py <worktree>` | **1** (file-length: transcript 540) | `gate-1-feature-check.log` |
| Gates, second shape | `python3 .../feature_check.py <worktree>` | **1** (file-length: transcript 501) | `gate-2-feature-check.log` |
| **Gates, final** (all eight rows PASS) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-3-feature-check.log` |
| **4b on the final shape** — reversed | `git apply -R .../fix.patch`, `cmake --build build --target zene -- -j4`, `ctest -R '^ControlWasmSandbox$' --output-on-failure` | 0 / 0 / **8** | `build-11-final-red.log`, `test-15-final-red.log` |
| **4b on the final shape** — restored | `git apply .../fix.patch`, `cmake --build build --target zene -- -j4`, `ctest -R '^ControlWasmSandbox$' --output-on-failure` | 0 / 0 / **0** | `build-12-final-green.log`, `test-16-final-green.log` |

The failing run's own words, verbatim from `test-15-final-red.log`:

```
FAIL: wasm.* control-surface transcript
  - a root this process cannot list is not_found, not an empty list (kind='ok' count=0)
```

and from `test-16-final-green.log`: `100% tests passed out of 1`. The verbose green run on
the final shape (`test-17-final-verbose.log`, EXIT=0) lists the new check as `ok` beside the
pre-existing ones:

```
1017:   a root this process cannot list is not_found, not an empty list ok
```

## Build note: this finding needed a WASM-ON build tree

The lane's tree was configured `WANT_WASM:BOOL=OFF` (`build/CMakeCache.txt`), and
`src/core/CMakeLists.txt:111-121`, `src/CMakeLists.txt:163-168` and
`tests/CMakeLists.txt:8773-8790` compile and register the whole `wasm.*` surface only under
`if(WANT_WASM)`, and `ctest -N -R 'Wasm|wasm'` printed `Total Tests: 0`: the sandbox had no
test in this tree, so no test of it could have failed. The pinned wasmtime
C API was already installed elsewhere on this machine
(`.../zene-cachyos/third_party/wasmtime`, v48.0.1, the archive `scripts/fetch-wasmtime.sh`
pins); I copied it to this worktree's gitignored `third_party/wasmtime` and reconfigured only
this tree, which is how the `configure-1.log` line reads `WASM DSP sandbox : Enabled`. This
was the first time these translation units compiled here, and they compiled clean.

`ControlWasmDevice`'s two failures ("a non-wasm device to refuse exists in this build — no
other built-in effect", and the `control.undo` check that depends on it) are pre-existing in
this tree: this configure builds no second built-in effect plugin. They fail identically with
the fix (`test-8-wasm-family-withfix.log`, `test-10-device-restored.log`) and with it
reversed (`test-9-device-reversed.log`). The same two checks are recorded as pre-existing in
the accepted `docs/qwen-fixes-2026-10/cluster-new-p8-249.md`. Nothing in this change touches
plugin registration, a command id or an undo step.

## Self-check

ASK: *The regression test FAILS with your product change reverted and PASSES with it (exit codes).*
Reverted and rebuilt: `ctest -R '^ControlWasmSandbox$' --output-on-failure` → **EXIT=8**
(`test-15-final-red.log`), failing exactly the new check with `kind='ok' count=0`. Restored
and rebuilt: the same command → **EXIT=0** (`test-16-final-green.log`). The earlier shapes
agree: `test-4-red-reversed.log` 8, `test-5-restored.log` 0.

ASK: *The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).*
No sleep and no clock read in the new code. The "seam" is the filesystem fixture: a
`tempfile.mkdtemp` directory (mode 0000 after `os.chmod`) holding one `.wat`, so the
condition is state, not timing. The command is one synchronous JSON-RPC call on an instance
the harness has already reported ready (`H.wait_ready`), and the answer depends only on the
directory's permission bits — the same predicate in every run and for any uid.

ASK: *The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.*
One caller, `handleList` (`src/core/ControlCommandsWasm.cpp:176`), which already turns `-1`
into `ErrorKind::NotFound` with the "no readable directory" text — unchanged. Siblings: a
`QDir`/`entryInfoList`/`entryList` search over the four `wasm.*` translation units finds
`collectModules` only; `wasm.load`/`wasm.unload`/`wasm.set_param`/`wasm.process`/
`wasm.get_state` take a file path or no path at all. The A16 row
(`ControlReversibilityTablePassive.cpp:412`) needed no edit: it already describes the
behaviour the fix now delivers, and `wasm.list` stays `NotMutating` with no transaction
recorded (the transcript's "the read half records no transaction" check still passes).

ASK: *No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.*
No limit or count was added and nothing about save/load changed. A readable root follows the
same path as before — the whole pre-existing `wasm.list` transcript still passes (eight demo
modules, the #614 example, ABI surface, limits, the second root in the same session). A root
that does not exist still gives the same `not_found`. The only behavioural difference is the
one the contract already promised, for an unlistable root. No control command was added, so
the `ControlCommandsSnapshot` canary does not move (`tests/control-commands-snapshot.py`
unchanged, and no id is added or removed anywhere).

ASK: *If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.*
Not applicable — verdict FIXED.

ASK: *Sibling commands in the command files you changed — confirm each is consistent with your fix (or say why it is not affected).*
Only `wasm.list` gained a check. `wasm.get_state` (no path), `wasm.load`/`wasm.unload`
(module file paths; a missing file is already typed `not_found` — "a bad root and a bad module
path are both not_found", and the device transcript's "a module file that is not there:
not_found"), `wasm.set_param`, `wasm.process` (no path), `wasm.render_offline` and
`wasm.device_load` (module paths) are all untouched and do not list a directory.

## Other findings

- `src/core/ControlCommandsScript.cpp:74-90` (`resolveScriptDir`) also treats `QDir::exists()`
  as the test for a usable directory, but its contract is different ("the first candidate that
  holds at least one .lua file") and it reports no typed refusal, so it is not the same defect
  and was left alone.
