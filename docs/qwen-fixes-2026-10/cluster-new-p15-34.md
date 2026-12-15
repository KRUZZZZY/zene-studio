FALSE-POSITIVE

# cluster new-p15-34: `wasm.process` mutates live module state without an undo

new-p15-34: FALSE-POSITIVE

## The finding

The finding says that `wasm.process` (`src/core/ControlCommandsWasm.cpp`, then line 315) runs the
loaded singleton module, which can change its own linear memory or globals. It also says the
command is registered as non-mutating with no inverse, so `control.undo` cannot restore the
module's earlier internal state.

## Why this is not a defect: the intended contract, with code

The facts in the finding are accurate. The conclusion is not, because the undo contract
deliberately leaves a hosted module's internal state out of scope:

1. **What "not mutating" means.** `include/ControlReversibility.h:61-62` defines
   `NotMutating` as "the command changes no project state; there is nothing to reverse". The
   undo system covers *project* state. It does not cover runtime state inside the engine or the
   sandbox.
2. **The command's own row states this exact case.** `src/core/ControlReversibilityTablePassive.cpp:429-439`,
   the `wasm.process` row, reads: "The only thing it writes is the module's OWN linear memory - the
   input planes the host fills, and whatever the module itself stores there - which is not project
   state, is not serialized and is not journalled", and "nothing the project or the control surface
   holds changes, so there is nothing for control.undo to reverse". The finding's scenario (a module
   that increments a counter in its memory) is the case this row already describes and classifies.
3. **No undo in the group promises to restore module internal state.**
   `src/core/ControlCommandsWasmEdit.cpp:11-17` says the inverses for `wasm.load`, `wasm.unload` and
   `wasm.set_param` restore "the module PATH or the parameter VALUE, not a module's internal state:
   re-hosting a module instantiates it from a cold memory image". If `wasm.process` claimed to
   restore memory, it would promise more than the rest of the group does.
4. **The ABI tells modules not to rely on that state persisting.** `docs/WASM-EFFECT-ABI.md:236-240`
   (section 7) says that a re-instantiation loses all module state, so "a module must therefore be
   able to start correctly from a cold memory image".
5. **The sandbox host is not in any device's audio path.** `src/core/ControlCommandsWasm.cpp:24-27`:
   "These commands host a module in the host's own sandbox ... They do NOT put a module into a
   device's audio path". So the counter in the finding cannot change the project, the saved file or
   the audio output.
6. **Other commands follow the same precedent.** The `session.launch_slot`, `session.stop_slot` and
   `session.stop_all` rows (`src/core/ControlReversibilityTablePassive.cpp`, cited in
   `docs/reports/SESSION-API-PROOF-2026-09-15.md:101-104`) are also `NotMutating`, even though they
   change live engine state, because they write no model.

A "fix" would make things worse. Reclassifying `wasm.process` as mutating or irreversible would
change its registered `mutating` flag (`src/core/ControlCommandsWasm.cpp:407`, the `false` passed to
`wasmCommand`, `include/ControlWasmSupport.h:60-63`) and its reversibility class. That would move
the ControlCommandsSnapshot canary, the brief forbids changing it for a bug fix, and it would change
behaviour outside a defect. Snapshotting the module's memory before each call would contradict items
2 and 3. The command makes no false claim, so there is nothing to correct.

No product code was changed. Without a fix there is no regression test, and no RED/GREEN run was
done.

## Commands run (copied from logs)

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-34 > .../logs/gates-1.log 2>&1; echo EXIT=$?` → **EXIT=0**, run before this report was added (0 changed files, base 34b5e30a2):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

No build or ctest was run, because no product code or test changed.

Delegation: Haiku ran the feature_check gate and reported the exit code and the table (I re-read
the log myself). I did the diagnosis myself: it took four file reads, which was smaller than writing
a request. Sonnet and DeepSeek were not used, because there was no fix or test to write.

## Self-check

- **RED/GREEN exit codes.** Not applicable. The verdict is FALSE-POSITIVE, no product code changed,
  so there is no regression test and no RED/GREEN run. `submit_check.py` reports "claim-only
  closure", so independent QA has to verify the cited contract.
- **Deterministic test.** Not applicable: no test was added or changed.
- **Fix at the cause, callers and siblings consistent.** No fix was made. I checked the siblings
  for consistency: `wasm.get_state` and `wasm.list` are also `NotMutating`
  (`src/core/ControlReversibilityTablePassive.cpp`, the rows just above `wasm.process`), and the
  mutating half (`load`/`unload`/`set_param`) restores the path or value, never module memory
  (`src/core/ControlCommandsWasmEdit.cpp:11-17`). The current classification is consistent across
  the group.
- **No collateral damage.** No product file, schema, registration or limit changed. Only this
  report is committed. feature_check was EXIT=0 with all 8 rows PASS (`logs/gates-1.log`).
- **FALSE-POSITIVE evidence.** `include/ControlReversibility.h:61-62` (NotMutating = no *project*
  state). `src/core/ControlReversibilityTablePassive.cpp:429-439` (the `wasm.process` row names the
  module's own linear memory as its only write, and says it is not project state, not serialized
  and not journalled). `src/core/ControlCommandsWasmEdit.cpp:11-17` (no wasm undo restores a
  module's internal state). `docs/WASM-EFFECT-ABI.md:236-240` (modules must start from a cold
  memory image). `src/core/ControlCommandsWasm.cpp:24-27` (the sandbox host is not in any device's
  audio path).

## Other findings

None.
