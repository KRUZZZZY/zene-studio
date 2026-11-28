FALSE-POSITIVE

# Cluster new-p20-5: "Rendering is registered without mutation handling"

## Verdict

FALSE-POSITIVE. No product code was changed.

The finding's *observation* is accurate: `registerRenderRender` never assigns `cmd.mutating`
(`src/core/ControlCommandsProject.cpp:514-565`), so `cmd.mutating` keeps its default `false`
(`include/ControlRegistry.h:96-97`) and `control.commands_list` publishes the command as
read-only (`src/core/ControlRegistry.cpp:677`).

Its *inference* is not. In this tree `mutating` does not mean "touches the filesystem"; it means
"records a SPEC A16 transaction / undo step for a change to project state". `render.render` writes
an OUTPUT ARTEFACT at a path the caller chose, changes no project state, and its honest
reversibility class is already declared, published and anti-drift tested: `not_mutating`
(`src/core/ControlReversibilityTablePassive.cpp:208-221`,
`docs/A16-REVERSIBILITY.md:132-136` and `:163`). Registering the file write as a mutation, as the
finding asks, would contradict that contract and is precisely what an existing gate rejects
(`tests/src/core/ReversibilityContractTest.cpp:400-426`).

## Evidence (file:line, all read in this session)

### 1. What `mutating` means in this tree

- `include/ControlRegistry.h:96-97` — `//! records a transaction per SPEC A16` / `bool mutating = false;`.
- `src/core/ControlRegistry.cpp:441-449` — `runHandler` uses `mutating` for the locked-track refusal
  and opens the project journal around the handler; `:487` — `const EditBracket edit(journal, mutating, commandId);`
  pushes the undo step. A `not_mutating` command takes no checkpoint and records no transaction.
- `include/ControlReversibility.h:61-69` — the class's own definition: "`NotMutating` the command
  changes no project state; there is nothing to reverse. (A command is not 'reversible' for doing
  nothing.)"
- `src/core/ControlRegistry.cpp:666-679` — `describeAll()` publishes exactly one mutation field per
  command, `entry.insert("mutating", cmd.mutating)` (`:677`).

### 2. The honest class is already declared, in the table and in the docs

- `src/core/ControlReversibilityTablePassive.cpp:208-221` — the row
  `R("render.render", RC::NotMutating, false, ...)`, reason: "it writes an OUTPUT ARTEFACT; the
  session it renders is not modified (it serialises to a temp file and removes it) ... A render
  RANGE ... is an ARGUMENT of this same command ... the loop points the range rides are set in the
  render's own CHILD process, which then exits, so this instance's timeline is untouched";
  mechanism: "the project is unchanged; the rendered file is an output, not project state, and
  overwriting it is the caller's decision".
- `docs/A16-REVERSIBILITY.md:39-41` — "The three classes SPEC A16 names apply to the 64 rows that
  write something. The other 47 write nothing ... and are classed `not_mutating`, because a command
  that changes no project state is not 'reversible', it is *not a mutation*."
- `docs/A16-REVERSIBILITY.md:132-136` — §1.4 `not_mutating - nothing to reverse` names
  "`render.render` (an output artefact)"; `:163` is its row in the doc's table ("rev" = no).
- `tools/mcp-zene-control/zene_control/commands_snapshot.json:27866-27867` — the live-registry
  snapshot: `"id": "render.render"`, `"mutating": false`. The metadata an agent reads already says
  what the class says, and both agree with the table.

### 3. The handler really does not change project state

- `src/core/ControlCommandsProject.cpp:456-469` — the handler serialises the session to a temp
  project (`Engine::getSong()->saveProjectFile(tempProject)`), runs the render in a CHILD process
  (`runCliRender`), then `QFile::remove(tempProject)`. The rendered audio never passes through this
  instance's engine, so no clip, model or transport state is written.
- `src/core/Song.cpp:2500-2541` — `saveProjectFile` writes the file it is given and sets only
  `m_lastSavedFormat` (`:2539`), then returns. The project's *file name* and the *modified* flag are
  set by `Song::noteProjectSaved` (`Song.cpp:2745-2749`), which is called only from
  `Song::guiSaveProjectAs` (`Song.cpp:2733-2737`) — never from the render path. So a render does not
  mark the project saved, does not rename it and does not touch an undo step.
- `src/core/Song.cpp:2722-2725` — the undo history is carried by a real save only: "templates,
  autosave and render temporaries hold none and never do".

### 4. The requested change is rejected by an existing gate

`tests/src/core/ReversibilityContractTest.cpp:400-426` (DIRECTION 2) walks every table row and
fails when a command is registered with `cmd.mutating == true` while its row is `NotMutating`,
unless the command is one of the three documented refusals (`track.set_arm`,
`automation.mode_set`, `crash.upload_report`). `render.render` is not one of them, so setting
`cmd.mutating = true` fails that test with "render.render is mutating but classed not_mutating and
is not a documented refusal". It would also add a transaction/undo step for a render (the opposite
of requirement 5, "undo stays one honest step") and change how the command form treats the reply
(`src/gui/CommandForm.cpp:303-305` shows the result of a `not_mutating` command without asking to
show it).

### 5. The family is consistent, so this is not an inconsistency between siblings

Same write-an-artefact rule, same class: `sample.split_stereo`
(`ControlReversibilityTablePassive.cpp:202-207`, writes two WAVs), `render.realtime` (`:222`),
`render.stems` (`:232`), `render.sections` (`:244`), `bounce.in_place` (`:258`),
`dawproject.export` (`ControlReversibilityTableDawProject.cpp:88`),
`interchange.smf_export` (`ControlReversibilityTableInterchange.cpp:82`). Neither
`src/core/ControlCommandsProject.cpp` nor `src/core/ControlCommandsRenderStems.cpp` contains a
single `cmd.mutating` assignment (searched with the fff tools: 0 matches each). Contrast
`project.save`, which *is* `Snapshot` (`ControlReversibilityTableSnapshot.cpp:73`) because it
overwrites the project's own file in place and flips the modified flag.

### 6. The identical claim was already adjudicated in this tree

`docs/qwen-fixes-2026-10/cluster-1057.md:1` — verdict `FALSE-POSITIVE` for "DAWproject export
overwrites files without a transaction"; `:22-24` and `:81-83` cite `render.render` as the shipped
precedent for exactly this classification. That report was accepted on the same contract.

## Why there is no new regression test

There is no product change to regress. The classification this finding disputes is already covered
by a test that runs on this branch: `ReversibilityContractTest` (ctest #248) compares the whole
table with the whole registry, both directions, and passed in this session (`test-1.log`, EXIT=0).
A test asserting "`cmd.mutating` is true for `render.render`" would fail today and must keep
failing, because the contract forbids it; a test asserting the current classification already
exists inside `ReversibilityContractTest::theOnlyUnclassedMutatingCommandsAreTheRefusals`.
I did **not** run the counterfactual of flipping `cmd.mutating` and re-running the suite: the
statement that DIRECTION 2 would fail is read from the test source at
`tests/src/core/ReversibilityContractTest.cpp:416-425`, not measured.

## Commands run in this session (unpiped exit codes)

| command | log | exit |
|---|---|---|
| `cmake --build build --target ReversibilityContractTest -j4` | `logs/build-1.log` | 0 (process exit) |
| `cmake --build build --target ReversibilityContractTest -j4` (no-op rerun with `echo EXIT=$?`) | `logs/build-2.log` | `EXIT=0` |
| `cd build/tests && ctest -R ReversibilityContractTest --output-on-failure` | `logs/test-1.log` | `EXIT=0` (`1/1 Test #248 ... Passed`) |
| `FEATURE_CHECK_LOG_DIR=...logs/feature-check python3 .../feature_check.py <worktree>` (pre-commit, 0 changed files) | `logs/gates-1.log` | `EXIT=0` (all 8 rows PASS, `RESULT: PASS`) |
| the same gates after this report's commit (1 changed file, `doc-figures` included) | `logs/gates-2.log` | `EXIT=0` (all 8 rows PASS, `RESULT: PASS`) |
| `python3 .../submit_check.py <worktree> new-p20-5` | `logs/submit-1.log` | `EXIT=0` (`RESULT: PASS - submit`, no FAIL) |

`build-1.log` was started through a background runner, so its `EXIT=` line is the runner's
`exit_code: 0`; `build-2.log` is the same command with `echo EXIT=$?` inside the log and records
`EXIT=0`. Builds were started before any edit (there is no edit).

## Self-check

**1. The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Not applicable: this is a claim-only closure with no product change (`git status` clean, no
`src/`, `include/` or `plugins/` file touched). The proof is the contract citation above, plus
`ReversibilityContractTest` passing on the unmodified branch (`test-1.log`, EXIT=0). I did not
fabricate a test for a change the tree rejects.

**2. The test is deterministic: no wall-clock timing, sleeps or races.** The test I ran,
`ReversibilityContractTest`, reads the table and the registry synchronously with no timing
dependence; the run took 0.55 s and passed. No new test was added.

**3. The fix is at the cause and complete: every caller and sibling checked and consistent.**
No fix was made. Siblings verified as consistent with the same contract: `render.realtime`,
`render.stems`, `render.sections`, `bounce.in_place`, `sample.split_stereo`, `dawproject.export`,
`interchange.smf_export` — all `NotMutating` with their rows naming the artefact rule
(`ControlReversibilityTablePassive.cpp:202-258`, `ControlReversibilityTableDawProject.cpp:88`,
`ControlReversibilityTableInterchange.cpp:82`). The other callers of `render.render` (the GUI's
Render with Preset and Render Selection actions, `src/gui/RenderPresetMenu.cpp:129`,
`src/gui/RenderRangeMenu.cpp:104`, and `render.sections`) invoke it through the registry and read
only its result, not its mutation flag, so nothing depends on a flag this report declines to flip.

**4. No collateral damage.** Nothing in the product changed, so old projects, saved data and every
limit behave exactly as before. This is the point: flipping `cmd.mutating` would have added an undo
step and a transaction record per render, i.e. exactly the collateral the contract prevents.

**5. If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it.** `src/core/ControlReversibilityTablePassive.cpp:208-221` (the row and its
reason), `docs/A16-REVERSIBILITY.md:39-41`, `:132-136`, `:163` (the contract), and
`tests/src/core/ReversibilityContractTest.cpp:400-426` (the gate that keeps it that way).

**Sibling commands in the command files I changed.** None: this report changes no command file.

## Other findings

- `render.render` passes the caller's `out` straight to the render child and has no "the file
  already exists" gate (`src/core/ControlCommandsProject.cpp` has no `overwrite` or
  `already exists` branch; the child writes `out` in place), while its sibling `render.sections`
  refuses the whole batch when a target exists (`src/core/ControlCommandsRenderSections.cpp:280-285`).
  That is an overwrite-gate question, not this finding (the contract assigns the overwrite decision
  to the caller: `ControlReversibilityTablePassive.cpp:215-216`), and it needs its own verdict.
- `control.commands_list` publishes only the boolean `mutating`, not the A16 class
  (`src/core/ControlRegistry.cpp:677`), so an agent that wants the honest class of a `not_mutating`
  command must read the contract table or the docs. That is a metadata improvement, not this bug,
  and adding a control command or a result field for it is out of scope here (it would move the
  `ControlCommandsSnapshot` canary).
- `Song::saveProjectFile` sets `m_lastSavedFormat` even for the render's temporary file
  (`src/core/Song.cpp:2539`). It is write bookkeeping, not a serialized field or a journal
  checkpoint, so it does not make the render a mutation — noted only so a reviewer is not surprised
  by it.
