FALSE-POSITIVE

# cluster new-p21-123: deviceModule ignores QDomDocument::setContent result

The ignored return at `src/core/ControlCommandsWasmEdit.cpp:325` is real as described — the result of
`setContent` is discarded — but the defect it is said to cause is not: no reachable state makes that
`setContent` fail, and if it did fail the command would still refuse with a typed error before anything
is saved or recorded. No product code changed.

## Evidence (code)

* `src/core/ControlCommandsWasmEdit.cpp:309-319` (`withDeviceModule`) parses the SAME document with the
  result checked (`:312`) and the caller refuses, typed, when it does not parse
  (`:358-361`, `Refused` "<plugin> is not a wasm_effect device"). So a device state that is not
  parseable never reaches the read-back.
* `src/core/ControlCommandsWasmEdit.cpp:368-369` then applies that document through
  `controlRestoreEffectState`, which parses the bytes it is about to apply and refuses on failure:
  `src/core/ControlDeviceSupport.cpp:513-524` returns `InvalidArgs` "the state file is not valid XML:
  <reason> (line N, column M)". The handler returns that result (`:369`) before the read-back runs, so
  a document whose serialisation does not re-parse is caught here, with the parser's own message.
* What the read-back can contain is a subset of what already parsed at `:368`: the device serialises
  only its module path attribute and one numeric attribute per parameter
  (`plugins/WasmEffect/WasmEffectControls.cpp:147-160`), and both were present in the document that
  parsed one call earlier. The document itself is built and serialised by QDom
  (`src/core/ControlDeviceSupport.cpp:488-511`), never hand-assembled.
* The only consumer of `deviceModule()` is `:370-376`, and it converts ANY mismatch — an empty string
  included — into a typed `Refused` failure before `addUndoStep` (`:377`) and `setModified` (`:379`).
  There is no path where a failed parse is reported as success, saved as "no module", or recorded as
  an undo step: the worst case is the existing refusal with the worker-pool wording, i.e. a less
  precise message for a branch this command cannot reach.
* The "empty means no module" reading is the honest one in the reachable case: when the worker cannot
  host the module the device puts its previous module back and does not write the new path
  (`plugins/WasmEffect/WasmEffect.cpp:120-128`, `:145-146`), which is exactly what `:372-375` reports.
* The tag searched and the element restored are the same one: `kDeviceControls` is `wasmeffectcontrols`
  (`:303`) and `WasmEffectControls::nodeName()` is asserted to be that string in
  `tests/src/wasm/WasmSandboxTest.cpp:900`, which is the element `controlRestoreEffectState` finds
  through `root.firstChildElement(effect->nodeName())`.

## Why no regression test

A test that fails before and passes after needs an observable behaviour difference, and there is none
to observe here: the only change a checked `setContent` could make is which refusal message an
unparseable read-back produces, and that state cannot be constructed (see above).

The branch is also not compiled on this box, so even a deliberate failure could not be executed:
`src/core/CMakeLists.txt:103-120` puts `core/ControlCommandsWasmEdit.cpp` in `LMMS_WASM_COMMAND_SRCS`
behind `IF(WANT_WASM)`, and `tests/CMakeLists.txt:8501` registers `ControlWasmSandbox`/`ControlWasmDevice`
under the same guard. Measured here (commands and exits below): the three wasm objects are absent from
the build tree, `ctest -N -R ControlWasm` lists zero tests, and neither a system wasmtime C API nor the
vendored `third_party/wasmtime` tree exists, so a `WANT_WASM=ON` build cannot be configured in this
worktree (fetching it is out of bounds for this lane).

Test matrix I checked against, for the record: normal path (a `wasm_effect` device takes a module —
`tests/control-wasm-device.py:92`, not runnable here); failure path (probe refusal —
`tests/control-wasm-device.py:101`, `:105`, `:111`); exhaustion (worker pool full → the `:370` refusal);
reconfiguration (undo restores the previous settings document, `:331-337`); audio thread — nothing here
runs there: both functions are file-static in this translation unit's anonymous namespace (`:66`) and
`deviceModule` has exactly one caller (`:370`), so the device's render path
(`WasmEffect::processImpl`/`WasmWorker`) cannot reach this QDom work at all.

## Commands and exits

```
cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-123/build/tests \
  && ctest -N -R ControlWasm > <logs>/evidence-1-wasm-tests.log 2>&1; echo EXIT=$?
EXIT=0        -> "Total Tests: 0"

cd <worktree> && { ls -la build/src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsWasmEdit.cpp.o;
  ls -la build/src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsWasm.cpp.o;
  ls -la build/src/CMakeFiles/lmmsobjs.dir/core/ControlWasmSupport.cpp.o;
  ls -d third_party; ls /usr/lib/libwasmtime.so /usr/include/wasmtime.h; } \
  > <logs>/evidence-2-wasm-not-built.log 2>&1; echo EXIT=$?
EXIT=2        -> "No such file or directory" for all six paths

python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> \
  > <logs>/gates-1-feature-check.log 2>&1; echo EXIT=$?
EXIT=0        -> one PASS table, RESULT: PASS
                 (base 34b5e30a2, 1 changed file - this report; logs in build/feature-check)
                 PASS fork-sources, PASS all-sources-reproduce, PASS no-upstream-regression,
                 PASS check-namespace, PASS no-tautology, PASS doc-figures, PASS complexity
                 ("no new item in your files"), PASS file-length ("no new item in your files")

python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-123 \
  > <logs>/submit-N-submit-check.log 2>&1; echo EXIT=$?
EXIT=0        -> "RESULT: PASS - submit", run four times this session (submit-1 on f4f2256e5,
                 submit-2 on c97bd0f10, submit-3 on 09f8c7e23, submit-4 on this commit), every run with
                 the same table: commits on the branch, working tree clean, report present,
                 "tests added or changed - claim-only closure: independent QA must verify its cited
                 code/contract", gates. The five ASK items are answered in Self-check below.
```

`<logs>` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-123.r1/logs`; `<worktree>` is
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-123`.

## Not done

* Step 4/4b (RED, GREEN, reverse-apply of a product patch) — no product patch exists to reverse.
* No build was run: nothing in this change compiles, so `zene` and its tests are untouched.

## Other findings

* `deviceModule()` could return a tri-state (`parsed && element found`, `parsed && no element`,
  `not parseable`) so the `:370` refusal distinguishes "the worker could not host it" from "the
  device's settings could not be read back". It is defensive hardening of an unreachable branch, not a
  behaviour fix: it cannot be covered by a test on any build this box can make, so it does not belong
  in a fix whose definition of done requires a red/green regression test.
* `withDeviceModule()` (`:312`) folds "not parseable" into "not a wasm_effect device" the same way; the
  same reasoning applies, and one hardening would have to cover both to stay consistent.

## Self-check

* Regression test fails without the change and passes with it (exit codes): not applicable. The verdict
  is FALSE-POSITIVE and no product file changed, so there is no red/green pair; the proof manifest
  carries `code-reference` artifacts instead (`logs/proof.json`). It also could not exist: the
  translation unit is behind `IF(WANT_WASM)` (`src/core/CMakeLists.txt:111`) and this build tree has no
  wasm objects and no wasm ctests (`evidence-1-wasm-tests.log`: "Total Tests: 0";
  `evidence-2-wasm-not-built.log`, EXIT=2).
* Deterministic: no test was added, so no clock, sleep or race is involved. The evidence is code plus
  the `ctest -N` listing above.
* Fix at the cause and complete: nothing was changed. The complete set of code that reads a device
  state document for this command is `withDeviceModule` (`:309`), `controlRestoreEffectState`
  (`src/core/ControlDeviceSupport.cpp:513`) and `deviceModule` (`:322`); I read all three, and they are
  consistent — the two parse-checked ones bracket the unchecked one.
* No collateral damage: no product, save-format, command or test file was touched, so projects load and
  render exactly as before and the `ControlCommandsSnapshot` canary is untouched.
* Verdict evidence (file:line): `src/core/ControlCommandsWasmEdit.cpp:312` (same document parsed, result
  checked), `:358-361` (typed refusal when it does not parse), `:368-369` with
  `src/core/ControlDeviceSupport.cpp:519-523` (the applied document is parsed, `InvalidArgs` with line
  and column on failure), `plugins/WasmEffect/WasmEffectControls.cpp:147-160` (what the read-back can
  contain), `:370-376` (any mismatch, empty included, becomes a typed `Refused`), and the build guard
  `src/core/CMakeLists.txt:111`.
* Sibling commands in the wasm group (`wasm.load`, `wasm.unload`, `wasm.set_param`,
  `wasm.render_offline`, `wasm.pool`, `wasm.list`, `wasm.get_state`, `wasm.process`): not affected — no
  file in this commit touches them, and the report is the only changed file.
