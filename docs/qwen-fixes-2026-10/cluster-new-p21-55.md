FALSE-POSITIVE

new-p21-55: FALSE-POSITIVE

# Cluster new-p21-55: "comp.cycle is registered without mutating=true although it changes take-lane state"

## Verdict

The finding is half right. `compCycle` does change take-lane state (`src/core/ControlCommandsRecordingPass.cpp:132-133`:
a Track check point, then `TakeLaneModel::selectSegment`), but the registered `ControlCommand` for `comp.cycle` is
**mutating**. It is not set inside the `comp.cycle` block, because that block does not build a new command: it
re-identifies the ONE `ControlCommand cmd` declared at `src/core/ControlCommandsRecordingPass.cpp:146`, whose
`cmd.mutating = true;` was set at `:163` for `transport.record_options`. Nothing between `:163` and the
`registry.registerCommand(cmd)` at `:185` clears or re-initialises that object, and `ControlCommand` is default
initialised exactly once (`:146`), so `mutating` survives the re-identification. `ControlRegistry::registerCommand`
copies the struct into the map (`src/core/ControlRegistry.cpp:147-155`), `invoke` reads it at `:272`, and
`describeAll` reports it at `:677` - all of them see `true`.

So the premise "never marked mutating" is true only in the narrow lexical sense (no statement spells it inside the
`comp.cycle` block); the consequence the finding draws from it - "reversibility/mutation metadata is reported as
false" - does not happen. Verified live on this build, not only by reading:

```json
{
 "group": "comp",
 "id": "comp.cycle",
 "mutating": true,
 "requires": [],
 "result_schema": { "type": "object" }
}
```

That is the `comp.cycle` entry of `control.commands_list`, asked of the real `build/zene` binary (HEAD `3436a808b6`)
over its `--control-socket`, through `tests/control_socket_harness.py` (offscreen, dummy audio). Abridged: the
`args_schema` and `description` fields of the entry are left out here, the rest is as the reply carried it. The whole
reply and the exit code are in `logs/evidence-1.log`.

No product code was changed. The finding's proposed fix (`set cmd.mutating = true before registration`) is a no-op:
it assigns the value the field already holds, so the registered command is byte-for-byte the same before and after,
and no test can fail without it. A "fix" that cannot be distinguished by any test is not a fix - which is why the
verdict is FALSE-POSITIVE rather than FIXED.

## Evidence (file:line, read this session)

- The handler mutates: `src/core/ControlCommandsRecordingPass.cpp:132` (`track->addJournalCheckPoint()`),
  `:133` (`model.selectSegment(...)`), `:136-138` (`__transaction` payload describing the restore).
- The single command object: `src/core/ControlCommandsRecordingPass.cpp:146` (`ControlCommand cmd;`),
  `:163` (`cmd.mutating = true;`), `:175-184` (`comp.cycle`'s id/group/verb/description/schema/handler - no
  `mutating` assignment), `:185` (`registry.registerCommand(cmd);`).
- The field and its default: `include/ControlRegistry.h:83` (`struct ControlCommand`), `:97`
  (`bool mutating = false;`). Copy into the registry: `src/core/ControlRegistry.cpp:147-155`. Read by `invoke`:
  `:272` (a mutating command records a transaction). Reported on the wire: `:677`
  (`entry.insert("mutating", cmd.mutating)`).
- The contract agrees, in both places the tree states it: `src/core/ControlReversibilityTableDevices.cpp:85-86`
  declares `R("comp.cycle", RC::TrueInverse, true, ...)` - `true_inverse` and mutating - and the live reply above is
  that row's value.
- The siblings in the same function are consistent, not affected: `transport.record_options`
  (`ControlCommandsRecordingPass.cpp:163`, row at `ControlReversibilityTableDevices.cpp:78`) and
  `transport.time_format` (registered through `defineCommandWithSchema(..., true, ...)` at
  `ControlCommandsRecordingPass.cpp:167-173`, row at `ControlReversibilityTableDevices.cpp:82`) are both mutating in
  the registry and `true_inverse` in the table. The comp group's other writer, `comp.select`, sets the flag
  explicitly and is in the same class: `src/core/ControlCommandsCompEdits.cpp:136`.
- Registration is unconditional: `src/core/ControlRegistryRegistrations.cpp:123` calls
  `registerRecordingPassCommands(registry)` with no `#ifdef`, so no build option drops the group. The function
  registers exactly three ids; all three are mutating in the registry and `true_inverse` in the table.

## Commands and exit codes

There is no product change, so there is no RED/GREEN regression run, no `fix.patch`, and step 4b does not apply to a
not-real verdict.

| # | Command | Exit |
| --- | --- | --- |
| 1 | `cd .../new-p21-55.r1/logs && timeout 280 python3 evidence-1.py > evidence-1.log 2>&1; echo EXIT=$?` (starts `build/zene`, asks `control.commands_list`, prints the `comp.cycle` entry; 0 only if `mutating is True`) | `EXIT=0`; the log ends `comp.cycle mutating = True`, then `EXIT 0` |
| 2 | `sed -n '146,146p;163,166p;175,176p;183,186p' src/core/ControlCommandsRecordingPass.cpp` plus the sibling reads, redirected to `evidence-2-source.log` | `EXIT=0` (all three `sed` calls) |
| 3 | `FEATURE_CHECK_LOG_DIR=.../logs/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gate-1-feature-check.log 2>&1; echo EXIT=$?` | `EXIT=0` - `RESULT: PASS` |
| 4 | `FEATURE_CHECK_LOG_DIR=.../logs/feature-check-2 python3 .../feature_check.py <worktree> > .../logs/gate-2-feature-check.log 2>&1; echo EXIT=$?` (re-run with this report committed) | `EXIT=0` - `RESULT: PASS` |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-55 > .../logs/gate-3-submit-check.log 2>&1; echo EXIT=$?` | `EXIT=0` - `RESULT: PASS - submit` |

## Gates

`gate-1-feature-check.log`, copied whole (worktree clean, base `3436a808b`):

```
feature-check kads-new-p21-55 (base 3436a808b, 0 changed files; logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-55.r1/logs/feature-check)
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

`gate-2-feature-check.log`, copied whole (this report committed, 1 changed file):

```
feature-check kads-new-p21-55 (base 3436a808b, 1 changed files; logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-55.r1/logs/feature-check-2)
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

`gate-3-submit-check.log`, copied whole (completion check):

```
PRE-SUBMIT CHECK for new-p21-55
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p21-55.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
ASK (answer each in the report's 'Self-check' section, with the evidence):
  ?     The regression test FAILS with your product change reverted and PASSES with it (exit codes).
  ?     The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).
  ?     The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.
  ?     No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.
  ?     If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.
RESULT: PASS - submit
```

## Test matrix (procedure step 3, for a not-real verdict)

| Path | What it is here | Evidence |
| --- | --- | --- |
| normal | live registry metadata for `comp.cycle` on the built binary | `"mutating": true`, `evidence-1.log`, `EXIT=0` |
| failure | the finding's scenario would surface as `"mutating": false` in the same reply; the assertion in `evidence-1.py` is `entries[0].get("mutating") is True` and would exit 1 | same script, same reply |
| exhaustion | `neighbourLane` wraps over the lane list (`ControlCommandsRecordingPass.cpp:101-111`); the handler refuses `< 2` lanes (`:121-125`) | code read |
| reconfiguration | registration is unconditional (`ControlRegistryRegistrations.cpp:123`); no build option removes `comp.*` | code read |
| audio thread | command handlers run on the UI thread (`include/ControlRegistry.h:108`, "Handlers always run on the UI thread"); nothing was added to any render path | code read; no diff |
| supported platforms | no code change, so Qt 5.15 / MSVC / macOS behaviour is unchanged | `git status` clean |

Dependencies exist: the harness (`tests/control_socket_harness.py`), its modules (`control_vendor_libs`,
`control_instance_diagnosis`), a configured build tree and `build/zene` (built 2026-11-27 08:35, newer than every file
it is built from). Nothing was missing, so this is not NEEDS-CONTEXT.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes):** not applicable,
  and that is the point of the verdict. There is no product change to revert. Any test asserting
  `command("comp.cycle")->mutating == true` passes on the unmodified tree (that is what `evidence-1.log` shows), and
  the finding's one-line "fix" leaves the registered struct identical, so it can never be the RED half of a
  regression pair. A test that passes without the fix is a wrong test; I did not add one to dress up a no-op.
- **The test is deterministic:** the evidence run holds no timing assertion and no sleep of its own. It uses the
  shared bounded harness: connect on the socket, poll `control.ping` until `engine_ready`, then one
  `control.commands_list` request with a bounded read. The only state read is a registry flag that does not depend
  on the clock.
- **The fix is at the cause and complete:** there is no fix. I checked every registration in the changed function
  (three ids, all mutating in the registry and `true_inverse` in the table), the sibling `comp.select` in the same
  group (`ControlCommandsCompEdits.cpp:136`), and the table rows that describe them
  (`ControlReversibilityTableDevices.cpp:78, 82, 85`). They agree with the live reply; nothing is left inconsistent.
- **No collateral damage:** the only file this session adds is this report. No source, header, test, schema or data
  file changed, so old projects load exactly as before and no limit or check has been touched.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) that shows it:**
  `src/core/ControlCommandsRecordingPass.cpp:146` (one `ControlCommand`), `:163` (`cmd.mutating = true;`),
  `:175-185` (re-identification and registration, no reset in between), `include/ControlRegistry.h:97` (the field),
  `src/core/ControlRegistry.cpp:677` (it is what `control.commands_list` returns). Live proof:
  `logs/evidence-1.log`, `comp.cycle mutating = True`, exit 0.

## Other findings (not fixed here)

- **No test exercises `comp.cycle` at all.** The only caller in the tree is the GUI strip
  (`src/gui/CompSwipeStrip.cpp:519`), and no `tests/` file names the id, so the cycle path's behaviour (and its single
  undo step) is not covered by ctest. That gap is a real one, but it is not this finding and writing that test here
  would change nothing about the metadata claim.
- **The family's safety net is one-directional.** `tests/src/core/ReversibilityContractTest.cpp:404-425`
  (`theOnlyUnclassedMutatingCommandsAreTheRefusals`) fails when a command is mutating but classed `not_mutating`; it
  does not fail when a command is classed `true_inverse` in the table but registered with `mutating = false`. That
  second drift would be exactly the state the finding describes, and today nothing would catch it.
- **The registration is correct by carry-over, not by statement.** `comp.cycle` inherits `mutating = true` from the
  `transport.record_options` block above it. A reordering, or a second `ControlCommand` declaration in that function,
  would silently flip the flag. An explicit `cmd.mutating = true;` in the block would say what the code means, but
  behaviour is unchanged today and the job is to change only buggy behaviour, so I left the product code alone and
  record it here.
