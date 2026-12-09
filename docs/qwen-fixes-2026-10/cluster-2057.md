ALREADY-FIXED

# Cluster 2057 — Project relink's transaction inverse is not a valid relink command

## Verdict evidence

The bug was real and is already fixed on this branch by commit
`d4a15443349480b66869ddbcf7a8739537292ad7` ("fix(project): relink advertised an
inverse no client could replay", Luna cluster 2057). That commit is an ancestor
of `HEAD` (`git merge-base --is-ancestor d4a1544334 HEAD`, EXIT=0, in this session).

- Before the fix, `registerProjectRelink` in
  `src/core/ControlCommandsProjectArchive.cpp` built `__transaction.inverse` as
  `project.relink` carrying only `project` and a `note`, while the command's own
  `argsSchema` requires `project`, `from` and `to`
  (`src/core/ControlCommandsProjectArchive.cpp:341-347`). A client replaying the
  advertised inverse failed argument validation.
- Now (`src/core/ControlCommandsProjectArchive.cpp:428-436`) the payload is
  `transactionPayload(before, "control.undo", {}, true, kRelinkMechanism)` — the
  recorded action checkpoint itself, advertised as the one command that replays
  it. `kRelinkMechanism` (`:75-80`) already named `control.undo`, so the saved
  mechanism text and the advertised inverse now match.
- The action checkpoint is recorded just above (`:422`,
  `recordProjectFileWrite(project, previous, relink.bytes)`), whose undo half
  (`:318-323`, `writeRelinkStep`) writes `previous` back byte for byte. One
  `control.undo` therefore restores the file, which is exactly the finding's
  requested fix ("Report the captured-byte action checkpoint as the inverse").
- `control.undo` takes no required arguments
  (`src/core/ControlCommandsControl.cpp:539`, `objectSchema()`), so the empty
  `{}` inverse args validate. This is the same shape every other action
  checkpoint carries, e.g. `src/core/ControlCommandsAafImport.cpp:292-295`
  (`transactionPayload(..., "control.undo", {}, true, ...)`).

No product change was needed in this session; the tree was left byte-identical
(`git diff --stat` empty after the red/green revert was re-applied).

## Regression test (existing, on this branch)

`ControlProjectArchiveTest::theRelinkInverseIsACommandAClientCanReplay`
(`tests/src/core/ControlProjectArchiveTest.cpp:1130-1164`, added by the same
fixing commit). It relinks a fixture project, reads the recorded transaction
via `stateOf("project.relink")` (`control.transactions`), looks up the
advertised inverse's command, and asserts every arg in that command's
`argsSchema.required` is present in the inverse's own `args`.

| path | case | asserted |
| --- | --- | --- |
| normal (the bug) | `theRelinkInverseIsACommandAClientCanReplay` | advertised inverse names a registered command and carries all its required args |
| undo/redo of the file | `relinkRepointsTheReferenceAndUndoRestoresTheFile` (`:1002`) | relink rewrites, one `control.undo` restores the previous bytes whole |
| failure to restore | `relinkUndoReportsAFailedRestoreWrite`, `relinkRedoReportsAFailedReapplyWrite` | a failed write is surfaced, not answered success |
| reconfiguration | `dryRunWritesNothing` | a preview records nothing (no inverse advertised) |
| exhaustion | — | no pool/ring/quota is introduced by the inverse advertisement; the byte capture predates it |
| audio thread | — | the change is inside a `ControlRegistry` handler (`registerProjectRelink`); nothing added runs per period |
| platforms | — | Qt Core only (`QJsonObject`, `QString`); no Qt-6-only API, no POSIX-only call |

## Red / green proof (this session)

The fixing commit's patch does not apply cleanly to today's file (surrounding
lines moved: `controlInsertPreviousContent` at `:427`), so the one behavioural
hunk was reverted by hand in a scratch edit, saved as
`logs/revert-2057.patch`, proven red, then re-applied (`git apply -R`, EXIT=0)
to restore the tree exactly. Commands (logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/2057.r1/logs/`):

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ControlProjectArchiveTest -j4` (tree as found) | `build-1.log` | 0 |
| 2 | `ctest -R '^ControlProjectArchiveTest$' --output-on-failure` (as found) | `test-1.log` | 0 |
| 3 | `git diff d4a1544334^ d4a1544334 -- src/core/ControlCommandsProjectArchive.cpp > logs/fix-2057.patch` | `fix-2057.patch` | 0 |
| 4 | `git apply -R logs/fix-2057.patch` | — | 1 (patch does not apply; lines moved) |
| 5 | hand-revert the hunk; `git diff -- src/core/ControlCommandsProjectArchive.cpp > logs/revert-2057.patch` | `revert-2057.patch` | 0 |
| 6 | `cmake --build build --target ControlProjectArchiveTest -j4` (reverted) | `build-2-red.log` | 0 |
| 7 | `ctest -R '^ControlProjectArchiveTest$' --output-on-failure` (reverted) | `test-2-red.log` | 8 — `FAIL! ... 'inverseArgs.contains(required.toString())' returned FALSE. (the advertised inverse project.relink is missing the required argument 'from')`, 26 passed, 1 failed |
| 8 | `git apply -R logs/revert-2057.patch`; `git diff --stat` (empty) | — | 0 |
| 9 | `cmake --build build --target ControlProjectArchiveTest -j4` (restored) | `build-3-green.log` | 0 |
| 10 | `ctest -R '^ControlProjectArchiveTest$' --output-on-failure` (restored) | `test-3-green.log` | 0 |
| 11 | `cmake --build build --target zene …` (sibling build; `ControlCommandsSnapshot` is a ctest, not a target) | `build-4-siblings.log` | 2 (`No rule to make target 'ControlCommandsSnapshot'`) |
| 12 | `cmake --build build --target ReversibilityContractTest ReversibilityUndoTest -j4` | `build-5-rev.log` | 0 |
| 13 | `ctest -R '^(ReversibilityContractTest\|ReversibilityUndoTest)$' --output-on-failure` | `test-4-siblings.log` | 0 |
| 14 | `ctest -R '^ControlCommandsSnapshot$' --output-on-failure` | `test-5-canary.log` | 0 |
| 15 | `python3 …/feature_check.py <worktree>` (unpiped) | `gates-1.log` | 0, `RESULT: PASS` |

Gates output (row 15): all eight rows PASS (`fork-sources`,
`all-sources-reproduce`, `no-upstream-regression`, `check-namespace`,
`no-tautology`, `doc-figures`, `complexity`, `file-length`).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with
   it.** Yes, proven this session: reverted `EXIT=8` (`test-2-red.log`, the exact
   `'from'` message above), restored `EXIT=0` (`test-3-green.log`). The product
   change reverted is commit `d4a1544334`'s hunk; the test is the one that commit
   added.
2. **The test is deterministic — name the seam or injected values.** The seam is
   `ControlRegistry::invoke` (`revtest::run`,
   `tests/src/core/ReversibilityTestSupport.h:68-71`), the same entry the socket
   calls; the fixture is a `QTemporaryDir` project built in-process. No clock,
   sleep, thread or timer is involved; the assertion is a schema lookup
   (`argsSchema.required` ⊆ inverse `args`).
3. **The fix is at the cause and complete: every caller and sibling checked.**
   The only producer of this inverse is `registerProjectRelink`
   (`src/core/ControlCommandsProjectArchive.cpp:325`, registered at `:448`); there
   is no second call site. Its siblings in the same file are the two read-only
   verbs `project.missing_assets` (`mutating=false`, `:217`) and
   `project.hash_assets` (`:273`), which record no transaction and advertise no
   inverse — nothing to keep consistent. The reversibility contract agrees:
   `project.relink` is `TrueInverse`, reversible, with an empty (automatic)
   fallback (`src/core/ControlReversibilityTableArchive.cpp:100-113`), whose
   mechanism text already names `control.undo`. The sibling writer
   `project.collect_media` is a different command in a different file
   (`src/core/ControlCommandsCollectMedia.cpp:247-249`); it advertises a
   descriptive (non-command) inverse string, so it does not present the same
   "replayable but invalid" shape — noted under Other findings.
4. **No collateral damage.** No product file changed in this session, so old
   projects and saved data load exactly as before. The earlier fix changed only
   the advertised inverse op/args in the transaction record; it added no limit
   or check, and `project.relink`'s own argument validation is unchanged
   (`:341-347` still requires `project`/`from`/`to` — verified by the
   pre-existing `junkArgumentsAreTypedRefusals` case passing in both runs).
5. **ALREADY-FIXED evidence.** Commit `d4a1544334` (ancestor of `HEAD`), product
   code at `src/core/ControlCommandsProjectArchive.cpp:428-436`, mechanism at
   `:75-80`, action checkpoint at `:422`, and the regression test at
   `tests/src/core/ControlProjectArchiveTest.cpp:1130-1164`. Red/green above.
6. **Sibling commands in the changed command files.** The submit check lists the
   `project.*` group (`project.missing_assets`, `project.hash_assets`,
   `project.relink`, `project.collect_media`, `project.media_usage`,
   `project.media_cleanup`, …). Of these, only `project.relink` and
   `project.collect_media` are mutating file writers with a recorded inverse;
   the two inspectors record nothing, and `project.media_cleanup`
   (`src/core/ControlCommandsProjectMedia.cpp:210-215`) advertises
   `reversible: false` with no inverse object, which is honest. `control.undo`
   itself is the generic group and is excluded by the checker's own rule.
7. **Realtime.** Nothing changed; nothing new runs on any thread.
8. **Undo stays one honest step.** `recordProjectFileWrite` records exactly one
   paired step (`:321-322`), and the advertised inverse is that step's own
   command. `relinkRepointsTheReferenceAndUndoRestoresTheFile` proves one
   `control.undo` restores the previous bytes whole.
9. **Old projects and saved data.** Unchanged: the fix touched only the
   in-memory transaction record's `inverse` field, not the project file format.
10. **Qt 5 / MSVC portability.** No product code changed this session; the
    earlier fix used only `QStringLiteral`, `QJsonObject` and a string literal,
    all Qt 5.15-safe. The test uses `QTemporaryDir`/`QJsonObject` only.
11. **Pre-submit check numbers.** The checker's `changed` set is `merge-base..HEAD`;
    with only this report committed it contains the report itself. Its
    "tests added or changed" row passes via the claim-only closure
    (`submit_check.py:147-150`: verdict `ALREADY-FIXED` in the first lines and no
    `src/`/`include/`/`plugins/` file changed), and the final run is
    `logs/submit-2.log` (see commit message).

## Other findings (not fixed here)

1. **`project.collect_media` advertises a descriptive inverse string, not a
   command.** `src/core/ControlCommandsCollectMedia.cpp:247-249` and `:301-306`
   pass `transactionPayload` an `inverseOp` of
   `"recorded action step: the project file's previous bytes"` (and the longer
   session variant) — not a registered command id. Unlike cluster 2057's bug it
   is not shaped like a command a client would replay (no `group.verb` dotted
   id), and its mechanism text correctly describes the action checkpoint, so it
   is a lesser instance of the same family. If the convention is "the inverse op
   is always either a replayable command or `control.undo`", this one should be
   brought into line in its own unit.
