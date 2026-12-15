FIXED

# Cluster new-p16-13 — the groove clip verbs recorded the operation's fields as the arguments of their `control.undo` inverse

## The finding

> `groove.apply` / `groove.quantize` pass the `target` object (`clip`, `name`, `grid`, …) as the
> inverse command's arguments. It is not an empty argument object for `control.undo`, so replaying
> the transaction may be rejected by argument validation.

## Verdict: FIXED (the finding is REAL)

Every fact below was read on this branch before the change; the failure itself was reproduced by the
new regression test (its RED output is quoted under "Reproduction").

| Fact | Where |
|---|---|
| `grooveClipInverse` handed `target` — `{clip, name, random_ticks, random_velocity, seed}` from `grooveApply` and `{clip, grid}` from `grooveQuantize` — to `transactionPayload` as the inverse's arguments | `src/core/ControlCommandsGrooveEdit.cpp:96-99` (before this fix; the objects were built at `:257-262` and `:363-365` in `HEAD`) |
| The recorded op is `control.undo`, which is registered with an EMPTY argument schema | `src/core/ControlCommandsControl.cpp:532` — `cmd.argsSchema = objectSchema();` |
| Every `objectSchema()` is CLOSED: `additionalProperties: false`, so any property at all is a violation — this is not an "ignored extra key" | `src/core/ControlVocabulary.cpp:66` |
| The arguments are validated BEFORE the handler runs, so the recorded fields never reach the undo | `src/core/ControlRegistry.cpp:255` — `validateArgs(cmd->argsSchema, args)` |
| The record is on the wire: `control.transactions` publishes each record's `inverse` (op + args) | `src/core/ControlTransactions.cpp:141`, report built at `:159-172` |
| The code itself promised a re-issuable record ("a command the surface really implements and a reader can re-issue") | `src/core/ControlCommandsGrooveEdit.cpp:88-92` (before this fix) |
| The line's own precedent for this exact shape: `note.slide_clear` records `control.undo` with `{}` | `src/core/ControlCommandsNoteSlide.cpp:216-218` |
| The sibling lane's accepted fix of the same defect (cluster new-p8-34, commit `b962913e1`) is described in `docs/qwen-fixes-2026-10/cluster-new-p11-43-port.md` | that report, "Evidence that the newest line already fixes it" |

**One honest qualification, measured not assumed.** The engine's own undo does not read the inverse's
arguments: `transactionPayload` writes no `applies` key (`src/core/ControlEditSupport.cpp:519-531`)
and `undoByCommand` defaults it to `"journal"` (`src/core/ControlCommandsControl.cpp:387`), so
`control.undo` unwinds the MidiClip checkpoint and the wrong arguments never break the undo path.
The defect is in the RECORD — the documented, published inverse descriptor — and its effect is that
a client following it gets `args: unexpected property 'clip'`, i.e. a typed *InvalidArgs* that reads
as "your arguments are bad" instead of doing what the record says. That is the same class, and the
same one-line cause, as the accepted sibling fixes above; it is not a "the undo is broken" claim.

## The fix

`grooveClipInverse` now records `{}` as the inverse's arguments, and both handlers no longer build
the dead `target` object (`src/core/ControlCommandsGrooveEdit.cpp:101-105`, call sites `:269` and
`:371`). The before-state still names the clip (`clip`, `track`, `note_count`,
`grooveClipBefore`), and the command that ran is the record's own `command`, so nothing a client
needs was dropped. The helper's contract comment was rewritten to say why the object is empty, so the
fields are not put back by the next reader.

No header changed (`grooveClipInverse` is file-local in an anonymous namespace), no command was
added, no schema changed, and the journal checkpoint call — the one undo step — is untouched.

## Reproduction (RED), before the fix

`test-2-red.log`, `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure`, **EXIT=8**:

```
FAIL!  : ControlGrooveCommandsTest::clipEditInversesAreReplayableUndo()
 'replayRecordedInverse(QStringLiteral("groove.apply"), &why)' returned FALSE.
 (the recorded inverse 'control.undo' could not be replayed with the record's own arguments
  {"clip":"clip-81","name":"pin","random_ticks":0,"random_velocity":0,"seed":0}:
  args: unexpected property 'clip')
0% tests passed, 1 tests failed out of 1
```

## The regression test

`tests/src/core/ControlGrooveCommandsTest.cpp` — `clipEditInversesAreReplayableUndo()`, with the
file-local helper `replayRecordedInverse()`:

* reads the record the registry kept for the last command (`ControlRegistry::lastTransaction()`),
  asserts it is `command` → `control.undo`, **replays it through the registry with the record's own
  op and args**, and asserts the reply names the same `undone_command` (five branches, and the
  complexity gate lists no new item in this file);
* asserts the replay's effect on the notes, read back through `roll.get_state` — not taken from the
  reply: the apply's take is `{8@25}` and must return to `{12@100}`, the quantise's note moves
  13 → 12 and must return to tick 13;
* drives BOTH paths into the changed helper (`groove.apply` and `groove.quantize`), because they are
  two callers of one function and a fix to one only would leave the other red;
* also asserts the recorded argument object is empty, so a future "helpful" refill of the fields
  fails with the fields printed rather than silently returning.

Deterministic: no wall clock, no sleeps, no threads. It drives the registry synchronously on the UI
thread and compares values the model reports; the jitter is not used (no `seed`/`random_*` argument),
so no draw is involved.

## Test matrix (step 3)

| Path | How it is covered |
|---|---|
| normal | `clipEditInversesAreReplayableUndo` — apply and quantise each produce a `control.undo`/`{}` record that replays and restores the take |
| failure | the same test's RED form: a record whose args do not fit the inverse's schema is refused by the registry before any handler (`args: unexpected property 'clip'`, quoted above); the group's typed refusals stay covered by `refusalsAreTypedAndChangeNothing` |
| exhaustion / bounds | the record now carries FEWER fields, so it is strictly smaller against `control::MaxTransactionBytes` (`docs/A16-REVERSIBILITY.md` §3); no limit was added, and `ReversibilityContractTest` + `ControlVerbInverseTest` pass |
| reconfiguration | `control.set_undo_coalescing` / one-step granularity untouched: the fix records metadata only and does not touch `clip->addJournalCheckPoint()` or any coalescing code |
| audio thread | nothing added on the audio thread: the handlers run through `ControlRegistry::runOnUiThread`, and the diff is one `QJsonObject` literal on the UI thread, with no allocation, lock, wait, I/O or signal on any render path |
| platforms | only `QJsonDocument` / `QJsonObject` / existing test helpers; no Qt-6-only API, no POSIX paths, no `windows.h` names |

Prerequisites confirmed before editing: the target `ControlGrooveCommandsTest` exists and is
registered as ctest #123 (`ctest -N -R '^ControlGrooveCommandsTest$'` → "Total Tests: 1"), and the
helpers it uses (`GrooveTestSupport.h`: `run`, `makeClip`, `addNote`, `takeOf`, `describe`) are in
the tree.

## Commands and EXIT codes (all logged in the run's log folder)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-13.r1/logs`.

| # | Command | EXIT | Log |
|---|---|---:|---|
| 1 | `cmake --build build --target ControlGrooveCommandsTest -j4` | 0 | `build-1-red.log` |
| 2 | `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` (from `build/tests`) — first RED | 8 | `test-1-red.log` |
| 3 | `cmake --build build --target ControlGrooveCommandsTest -j4` (test message reworked) | 0 | `build-2-red.log` |
| 4 | `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` — RED, message quoted above | 8 | `test-2-red.log` |
| 5 | `cmake --build build --target zene ControlGrooveCommandsTest -j4` (with the fix) | 0 | `build-3-green.log` |
| 6 | `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` — GREEN | 0 | `test-3-green.log` |
| 7 | `ZENE_CONTROL_CHECK_RESULTS=1 ./ControlGrooveCommandsTest clipEditInversesAreReplayableUndo` — "PASS : …clipEditInversesAreReplayableUndo()", "Totals: 3 passed, 0 failed" | 0 | `test-4-single-green.log` |
| 8 | `ctest -R 'Groove\|NoteEditingCommandsTest\|NoteToolsTest\|ControlVerbInverseTest\|ReversibilityContractTest' --output-on-failure` — first attempt, 6 of 8 "Not Run" (their binaries were not built yet) | 8 | `test-5-family.log` |
| 9 | `cmake --build build --target ControlVerbInverseTest GrooveTemplateTest ReversibilityContractTest NoteEditingCommandsTest NoteToolsTest GrooveMenuTest -j4` | 0 | `build-4-family.log` |
| 10 | the same `ctest -R` family — "100% tests passed out of 8", incl. the socket-driven `ControlGrooveCommands` and the GUI `GrooveMenuTest` | 0 | `test-6-family.log` |
| 11 | **4b** `git diff -- src/core/ControlCommandsGrooveEdit.cpp > …/logs/fix.patch` (77 lines) | 0 | `fix.patch` |
| 12 | **4b** `git apply -R …/logs/fix.patch` | 0 | — |
| 13 | **4b** `cmake --build build --target zene ControlGrooveCommandsTest -j4` (fix reverted) | 0 | `build-5-red-reverted.log` |
| 14 | **4b** `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` — **must fail**: same `unexpected property 'clip'` assertion | **8** | `test-7-red-reverted.log` |
| 15 | **4b** `git apply …/logs/fix.patch` (restore) | 0 | — |
| 16 | **4b** `cmake --build build --target zene ControlGrooveCommandsTest -j4` | 0 | `build-6-green-restored.log` |
| 17 | **4b** `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` — **must pass** | **0** | `test-8-green-restored.log` |
| 18 | `cmake --build build --target zene ControlGrooveCommandsTest -j4` after the last (comment-only) edit, chained with `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure`; the test ran only if the build exited 0, and its own `EXIT=` is in the test log | build not logged separately / test 0 | `build-7-final.log`, `test-9-final.log` |
| 19 | `cmake --build build --target zene ControlGrooveCommandsTest -j4` (no-op confirmation with its own `EXIT=`) | 0 | `build-8-final-noop.log` |
| 20 | `cmake --build build --target ControlCommandsSnapshot -j4` — probe that FAILED, and not a product failure: that test is a script target with no build rule ("No rule to make target"), so it was run through ctest instead (row 21) | 2 | `build-9-snapshot.log` |
| 21 | `ctest -R '^ControlCommandsSnapshot$' --output-on-failure` — the command-surface canary is unmoved by this fix | 0 | `test-11-snapshot.log` |

Commands 11-17 are step 4b exactly as the procedure prescribes: the product hunk was reversed, the
target rebuilt, and the new test FAILED (EXIT 8); the patch was re-applied, rebuilt, and the same
test PASSED (EXIT 0).

## Gates (step 5)

```
FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
```

`gates-1-feature-check.log`, **EXIT=0** (the table itself, not a summary):

```
feature-check kads-new-p16-13 (base 005dcb217, 2 changed files; logs in …/logs/feature-check)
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

The file-length row matters for this file: `tests/src/core/ControlGrooveCommandsTest.cpp` is a large
test file (its comment blocks keep it under the 500-CODE-line limit, but not by much), and the gate
confirms the added test created no item of its own. `gate-file-length-before.log` (EXIT 0) was taken
before the edit so the comparison is against this branch, not against memory.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R …/fix.patch` EXIT 0 → rebuild EXIT 0 (`build-5-red-reverted.log`) →
  `ctest -R '^ControlGrooveCommandsTest$'` **EXIT 8** (`test-7-red-reverted.log`, assertion quoted
  above). Restored: `git apply …/fix.patch` EXIT 0 → rebuild EXIT 0
  (`build-6-green-restored.log`) → **EXIT 0** (`test-8-green-restored.log`). Commands 11-17 above;
  18-19 rebuild and re-run the committed content.
* **The test is deterministic.** No sleeps, timers, threads or wall-clock values: it calls the
  registry synchronously on the test thread (`ControlRegistry::invoke` → `runOnUiThread` runs inline
  when the caller is the application thread), injects nothing that varies (no `seed`, no `random_*`,
  no humanise), and reads state back through `roll.get_state`. The "seam" is the registry's own
  `lastTransaction()`, the same object `control.transactions` serialises.
* **The fix is at the cause and complete: every caller and sibling checked.**
  `grooveClipInverse` had exactly two callers (`grooveApply` `:269`, `grooveQuantize` `:371`) and
  both are fixed and covered by the one test. Its siblings in the same command family:
  `groove.list` (read-only, no record), `groove.extract` / `groove.set` / `groove.rename` /
  `groove.remove` (in `ControlCommandsGroovePool.cpp`) record the OPERATION they can re-issue —
  `groove.set` with the previous template, `groove.rename` with the old name, a captured
  `<groove-pool>` element — so their args ARE valid for the op they name; they are untouched and
  their tests (`extractCapturesTheClipsFeel`, `poolEditsAreReversibleThroughTheRecordedAction`)
  still pass. `control.undo`'s schema is unchanged. The wider type is `QJsonObject` passed to
  `transactionPayload`'s third parameter (`include/ControlEdit.h:180`), so `{}` is an empty
  `QJsonObject`, exactly as `ControlCommandsNoteSlide.cpp:216-218` and
  `ControlCommandsAudioSlice.cpp:171-172` already pass.
* **No collateral damage.** No serialisation, no project-file shape, no schema, no limit changed:
  old projects load and render exactly as before (the changed code runs only inside two control
  handlers and only writes the private `__transaction` payload). The record is smaller, never
  larger, so nothing that legitimately exceeded the transaction byte cap is newly rejected. The
  8-test family including the socket-driven `ControlGrooveCommands` and `GrooveMenuTest` is green
  (`test-6-family.log`, EXIT 0). Undo is still ONE step: `clip->addJournalCheckPoint()` and the
  command's `true_inverse` class are untouched.
* **If the verdict were ALREADY-FIXED or FALSE-POSITIVE:** it is not — the RED runs above show the
  defect present in the branch's HEAD and the fix in this commit. The "engine never replays the
  record" counter-argument is answered in "Verdict" with the code that makes it true and the
  published record it does not excuse.
* **Every sibling command of the command file I changed**, one line each (the seven `groove.*` ids
  from `commands_snapshot.json`):
  * `groove.apply` — FIXED: records `control.undo` + `{}` and the test replays it.
  * `groove.quantize` — FIXED: the same helper, the same record, the same test (second half).
  * `groove.list` — read-only (`mutating == false`), records no transaction; not affected.
  * `groove.extract` / `groove.set` / `groove.rename` / `groove.remove` — a different inverse family
    in `src/core/ControlCommandsGroovePool.cpp`: a recorded ACTION checkpoint whose op is the
    operation that puts the captured `<groove-pool>` element (or the previous template) back, so
    their arguments are valid for the op they name. Untouched, and
    `extractCapturesTheClipsFeel` / `poolEditsAreReversibleThroughTheRecordedAction` pass in
    `test-6-family.log`.
  * no `control.*` id changed: `control.undo`'s schema was not touched (`:532`), and no command was
    added, so the command-surface canary is unmoved — measured, not assumed:
    `ctest -R '^ControlCommandsSnapshot$'` PASSED, EXIT 0 (`test-11-snapshot.log`).
* **Audio thread.** No code in this diff runs on the audio thread; the handlers are UI-thread
  registry handlers, and the change is one empty `QJsonObject` in the record plus deleted dead code.
  No allocation, free, lock, wait, log or emit was added to any process/render path.

## Files in the commits

* `src/core/ControlCommandsGrooveEdit.cpp` — the fix (`grooveClipInverse` records `{}`; the two dead
  `target` objects removed; the contract comment says why).
* `tests/src/core/ControlGrooveCommandsTest.cpp` — `replayRecordedInverse()` and
  `clipEditInversesAreReplayableUndo()`.
* `docs/qwen-fixes-2026-10/cluster-new-p16-13.md` — this report.

No registration change is needed: no product file was added, and the test file is already a
registered fork source (`bash tests/fork-sources-gate.sh` → PASS inside `feature_check.py`).

## Other findings

* **The same defect one group over:** `src/core/ControlChordSupport.cpp:113-118`
  (`chordClipInverse(const QJsonObject& before, const QJsonObject& target)` records
  `control.undo` with the chord clip's operation fields as its arguments). It is a different command
  family (`chord.*`) and outside this finding's scope, so it is reported here and not fixed; it will
  fail the same way for any client that replays a `chord.*` clip-edit record.
* For the record: a unit test that asserted "the record is replayable" for every mutating command
  would have caught both instances at once. No such generic check exists today (the closest,
  `ReversibilityContractTest`, asserts classes and histograms, not inverse arguments).
