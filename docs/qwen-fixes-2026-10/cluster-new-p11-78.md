FALSE-POSITIVE

# cluster new-p11-78: "WASM device undo does not restore stateful module state"

Finding: `src/core/ControlReversibilityTableWasmRender.cpp:71` classifies `wasm.device_load` as
`true_inverse` while its mechanism text says the module is re-instantiated from a cold memory image,
so a stateful module's own runtime state does not come back. The finding says this means the
command is not a true inverse.

## Verdict: FALSE-POSITIVE (no product change)

The row matches the class contract. A WASM module's runtime memory is not device state, not
project state and not something the ABI promises to keep. Undo restores everything the device saves.

### Evidence

1. **What `true_inverse` means.** `include/ControlReversibility.h:49-53`: "a live JournallingObject
   checkpoint restores it: the engine's own ProjectJournal replays the object's saved XML. This
   covers ... the action (a recorded undo action that runs when the stack unwinds) checkpoint."
   The class is defined by the object's **saved XML**, not by DSP runtime memory.

2. **The device's saved state is the module path and 8 parameters, nothing more.**
   `plugins/WasmEffect/WasmEffectControls.cpp:147-160` (`saveSettings`) writes the `module`
   attribute (`:151`) and the `<param>` values. The module's linear memory is never saved, so saving
   and reloading the project starts the module from a cold image too. The undo restores exactly what
   a save and reload restores.

3. **The undo restores that whole saved document.** `src/core/ControlCommandsWasmEdit.cpp:355`
   captures `before = controlEffectStateXml(effect)`, and `:377-378` push
   `restoreDevice(targetId, pluginId, before)` / `(..., after)` as one undo step. `restoreDevice`
   re-resolves the device by id and calls `controlRestoreEffectState` (`:331-337`). An empty module
   in the restored document unloads the running one (`WasmEffectControls.cpp:183-188`), so the
   "first load" undo also comes back exactly.

4. **The ABI tells modules not to rely on runtime continuity.** `docs/WASM-EFFECT-ABI.md` §7
   (lines 236-241): "A sample-rate change re-instantiates the module ... all module state is lost
   ... A module must therefore be able to start correctly from a cold memory image at any rate; it
   cannot rely on continuity across a rate change."

5. **A sibling row uses the same rule.** `src/core/ControlReversibilityTableStructure.cpp:138`
   classifies `plugin.unload` as `TrueInverse`, `true`. Its undo rebuilds an effect from its state
   document (`controlEffectStateXml`), so any effect's internal DSP state (delay lines, reverb tails,
   envelopes) also starts from scratch. Reclassifying `wasm.device_load` alone would make the table
   inconsistent: the same kind of inverse would be `true_inverse` for one command and something else
   for the other.

6. **The behaviour is disclosed.** The row's mechanism text
   (`ControlReversibilityTableWasmRender.cpp:74-78`) and the command's registered description
   (`ControlCommandsWasmEdit.cpp:391-393`, "re-instantiated from a cold memory image, so a stateful
   module starts over") both say what the undo does and does not bring back. That is the honest
   disclosure the finding asks for.

The finding's first suggested fix ("preserve and restore module runtime state") would need a
save/restore export in the WASM ABI, which does not exist (§1 export table of
`docs/WASM-EFFECT-ABI.md`). That would be a new feature, not a bug fix. The second suggestion
(reclassify) would contradict the class definition (evidence 1) and its sibling `plugin.unload`
(evidence 5).

No product code, test or gate was changed, so there is no regression test (no fix to guard).

## Commands and EXIT codes

See `## Self-check` and `## Gates` below. Every number there is copied from the logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-78.r1/logs/`.

## Gates

| command | EXIT | log |
|---|---|---|
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/01-feature_check.log 2>&1` | 1 | `01-feature_check.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p11-78 > logs/02-submit_check.log 2>&1` (before the commit) | 1 | `02-submit_check.log` |
| same submit_check.py, after the commit `> logs/03-submit_check.log` | 1 | `03-submit_check.log`: PASS commits, tree clean, report, tests (claim-only closure); the only FAIL is `gates (feature_check.py)` from the refusal below |

**feature_check.py: BLOCKED, no PASS/FAIL table.** The script crashed before any gate ran. Its own
baseline step (`base_listings()`) runs `git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree
checkout -q --detach 23cd3568d9...`, which is outside this worktree, and the lane guard refused it:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568d9...']' returned non-zero exit status 97.
```

I did not work around the guard. Other lanes reported the same refusal (`cluster-2951.md:23`,
`cluster-4056.md:165`). This branch changes no product, test, list or gate file, only this report, so
no registration, complexity or file-length gate has anything new to measure. That is reasoning, not a
gate result: the gates are **unverified** in this session.

## Self-check

- *The regression test FAILS with the product change reverted and PASSES with it.* Not applicable:
  FALSE-POSITIVE, no product change, so there is no fix to revert and no regression test.
- *The test is deterministic.* Not applicable, no test was added.
- *The fix is at the cause and complete; callers and siblings checked.* No fix. Instead I checked the
  siblings of the classification: `plugin.unload` (`ControlReversibilityTableStructure.cpp:138`,
  `TrueInverse`) rebuilds an effect from its state document the same way, and also loses DSP runtime
  state. The `wasm.device_load` row is consistent with it.
- *No collateral damage.* No product file is changed (`git diff 23cd3568d9..HEAD --stat`, from the lane base, lists only this
  report), so saved data and old projects load as before.
- *If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the contract.* Contract:
  `include/ControlReversibility.h:49-53` (true_inverse = replaying the object's saved XML, action
  checkpoints included). Code: `plugins/WasmEffect/WasmEffectControls.cpp:147-160` (the saved
  device state is the module path and params only), `src/core/ControlCommandsWasmEdit.cpp:355,377-378`
  (the undo restores that whole document), `docs/WASM-EFFECT-ABI.md:236-241` (modules must start
  from a cold memory image).
- *Gates.* BLOCKED by the lane guard (see Gates); not a product issue.

Proof manifest: `logs/proof.json`, one `code-reference` artifact. The schema file named in the brief
(`schemas/proof.json` under `/home/kruzzzzy/.config/kads/zene/`) does not exist on this box (`ls` of
that directory shows only `state`), so the field names follow the brief's example.

Delegation: Haiku ran feature_check.py and submit_check.py into the log folder and reported their
exit codes and rows (I checked both logs). I kept the diagnosis and the report. I did not use Sonnet or
DeepSeek: there was no fix, test or build to hand off for a FALSE-POSITIVE.

## Other findings

- `feature_check.py` cannot run inside a lane: its baseline checkout of
  `~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree` is refused by bunny-guard (exit 97). The
  harness needs a fix (pre-materialise the baseline tree, or allow that one path).
- The proof schema `~/.config/kads/zene/schemas/proof.json` named in the brief is missing.
