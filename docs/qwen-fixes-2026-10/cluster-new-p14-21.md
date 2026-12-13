FIXED

# new-p14-21: groove.remove inverse did not preserve pool order

## Verdict evidence (REAL, reproduced)

- `src/core/ControlCommandsGroovePool.cpp:244` (before fix): `grooveRemove`
  advertised `groovePoolInverse(before, "groove.set", grooveWriteArgs(removed))`.
  Replaying `groove.set` for a name the pool no longer holds APPENDS it:
  `src/core/GroovePool.cpp:74` (`m_templates.push_back(groove)` when the name
  is new; only an existing name is replaced in place at `:68`).
- Removing the middle groove of three and re-issuing the advertised inverse
  therefore returned it at the END. The action checkpoint
  (`recordGroovePoolRestore`, `src/core/ControlGrooveSupport.cpp:68`) writes
  the captured `<groove-pool>` XML back and does restore position, but only
  via `control.undo` - the finding is about the advertised inverse command
  itself, which did not.
- Contract text already promised position: `src/core/ControlReversibilityTableAction.cpp`
  `groove.remove` row said "the removed groove returns at its own position in
  the pool", and `docs/GROOVE-POOL.md` section 5 says the descriptor names a
  real command a reader can re-issue. The `groove.set` replay broke that
  promise for order.

## Fix (smallest at the cause, no new command, no schema change)

- `src/core/ControlCommandsGroovePool.cpp:240-246`: `groove.remove` now
  advertises `control.undo` (empty args) as its inverse - the exact recorded
  checkpoint - with a comment recording why a `groove.set` replay is wrong
  (append changes serialized order). This is the established pattern for
  append-only reinsertion: `src/core/ControlCommandsRackZones.cpp:235-243`
  (`rack.zone_remove` -> `control.undo`), `src/core/ControlCommandsPluginParts.cpp`
  (`plugin.midi_part_remove` -> `control.undo`), and
  `src/core/ControlCommandsRack.cpp:238` (`rack.remove_chain` last-chain case).
  Re-issuing `control.undo` unwinds the journal step `recordGroovePoolRestore`
  recorded, which writes the captured pool XML back at the original index.
  `applies` stays `"journal"` (`groovePoolInverse`), so `undoByCommand`
  (`src/core/ControlCommandsControl.cpp:387`) does not dispatch it as a
  command; the journal path restores it. Still one honest undo step.
- `include/ControlGrooveSupport.h:82-92`: documented the one exception to
  "a reader can re-issue it by hand" for `groove.remove`.
- `src/core/ControlReversibilityTableAction.cpp` (`groove.remove` row):
  mechanism text now says the advertised inverse is `control.undo`, not a
  `groove.set` replay which would append.

Siblings checked, all exact and unchanged: `groove.set` creating -> inverse
`groove.remove` (exact); `groove.set` replacing -> inverse `groove.set` with
the previous groove (replace in place, position kept);
`groove.extract` same two cases (`src/core/ControlCommandsGroove.cpp:228`);
`groove.rename` -> swapped `groove.rename` (position kept by
`GroovePool::rename`). `groove.remove` was the only append-on-replay inverse.
No new control command was added, so `ControlCommandsSnapshot` is unmoved
(verified below). No audio-thread code touched; pool edits are command-thread
only. Old projects load exactly as before (no format change).

An optional `index`/`position` argument on `groove.set` was considered and
rejected: it would enlarge the public `groove.set` schema (moves the snapshot
canary / MCP surface) for a case the checkpoint already restores exactly,
whereas the `control.undo` inverse is this codebase's accepted answer to
"no command re-inserts at its own index".

## Regression test

`tests/src/core/ControlGrooveCommandsTest.cpp:383`
`removeInverseRestoresPoolOrderWhenReissued` (deterministic, no timing):
creates three grooves `ordfirst`/`ordmiddle`/`ordlast` in order, removes the
middle one, copies the recorded transaction, re-issues
`tx.inverse.op`/`args` by hand exactly as a client reading the record would,
and asserts `namesInPool()` equals the pre-remove order and the middle
groove's steps are back. Repeats for the first groove (an appended replay
would move it to the end). Fails without the fix at the order comparison;
passes with it.

## Commands and EXIT codes (logs in .../logs)

- RED build: `cmake --build build --target ControlGrooveCommandsTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- RED run: `ctest -R ControlGrooveCommandsTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=8
  `FAIL! ... removeInverseRestoresPoolOrderWhenReissued() Compared lists differ at index 2. Actual (namesInPool()): "ordlast" Expected (before): "ordmiddle"`
- GREEN build: `cmake --build build --target ControlGrooveCommandsTest zene -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- GREEN run: `ctest -R ControlGrooveCommandsTest --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- Family: `ctest -R "GrooveTemplateTest|GrooveMenuTest|ControlGrooveCommands" --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?` -> EXIT=0 (4/4 passed; binaries built in `.../logs/build-3.log` EXIT=0)
- 4b proof on the FINAL patch (`fix.patch` regenerated after reverting a
  description-only edit so the snapshot stays byte-identical):
  - `git diff -- <product files> > .../logs/fix.patch && git apply -R .../logs/fix.patch` -> APPLY_R_EXIT=0
  - rebuild EXIT=0 (`.../logs/build-red2.log`); run `.../logs/test-red2.log` EXIT=8 with the same FAIL above.
  - `git apply .../logs/fix.patch` -> APPLY_EXIT=0; rebuild EXIT=0 (`.../logs/build-green2.log`);
    run `.../logs/test-green2.log`: `ctest -R "GrooveTemplateTest|GrooveMenuTest|ControlGrooveCommands|ControlCommandsSnapshot" --output-on-failure` -> EXIT=0, 5/5 passed.
- Snapshot canary: `ControlCommandsSnapshot` passed in the GREEN run above (EXIT=0 family).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-final.log 2>&1; echo EXIT=$?` -> EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS).

## Self-check

- REAL with evidence: `GroovePool::set` appends new names (`src/core/GroovePool.cpp:74`); reproduced by the RED run above (EXIT=8).
- Deterministic regression test, fails without / passes with: `removeInverseRestoresPoolOrderWhenReissued`, RED EXIT=8 / GREEN EXIT=0 (4b commands above). No sleeps, wall-clock or races.
- Fix at the cause, siblings checked: only `groove.remove` changed; `groove.set`/`groove.extract`/`groove.rename` inverses verified exact (replace-in-place / remove / swapped rename). No new command; `ControlCommandsSnapshot` still passes.
- No collateral damage: no file-format or schema change; description text reverted so `commands_snapshot.json` is untouched; old projects load as before. Family tests (GrooveTemplateTest, GrooveMenuTest, ControlGrooveCommands socket test) pass.
- Realtime/undo: no audio-thread change; still ONE recorded action checkpoint step; `control.undo` restores the captured pool exactly.
- Registration: all four changed files already registered (`ControlCommandsGroovePool.cpp`, `ControlGrooveSupport.h`, `ControlReversibilityTableAction.cpp` in fork-sources/all-sources; test file in upstream-modifications) - feature_check fork-sources PASS confirms. Header declaration comment and definition kept together; every includer rebuilt (`zene` + tests, EXIT=0).
- TSan: not run locally (unsupported on this box, per brief); the change is a JSON payload value on the command thread - no new shared state, no race introduced.
- Determinism seam: the test is fully synchronous through `ControlRegistry::invoke` on the test thread - no sleeps, wall-clock, timers or races; pool order is read back immediately after each invoke.
- Sibling commands named by submit_check (`audio.device_list`, `audio.device_set`, `audio.io_list`, `audio.io_setup`, `audio.test_tone`, `audio.test_tone_stop`, `clock.get_state`, `clock.master_set`, `clock.slave_set`, `export.get_settings`, `export.preset_add`, `export.preset_apply`, `export.preset_list`, `export.preset_remove`, `export.set_dither`): none share the changed file's path. This unit changed only `src/core/ControlCommandsGroovePool.cpp` (`groove.*` pool verbs), a doc comment in `include/ControlGrooveSupport.h`, and the `groove.remove` row text in `src/core/ControlReversibilityTableAction.cpp`. The audio/clock/export verbs listed live in other command files, were not edited, and are unaffected; the groove siblings in the changed file (`groove.set`, `groove.rename`) were checked above and stay consistent. `ControlCommandsSnapshot` passes, so no listed sibling's registration or schema moved.

## Other findings

- `docs/GROOVE-POOL.md` section 5 still says pool descriptors name "a real
  command a reader can re-issue - groove.set ... or groove.remove". For
  `groove.remove` the honest inverse is now the checkpoint (`control.undo`).
  Left untouched here to keep the fix minimal; worth a docs touch-up by the
  lane owner. Not fixed in this unit.
