FALSE-POSITIVE

# Cluster new-p14-2 — "Disarming records no transaction"

Finding (`src/core/ControlCommandsArrangementState.cpp:165`, historical): disarming an armed route
"returns no `__transaction` describing that the operation is irreversible", and the batch verb
`track.set_arm_many` has "the same omission".

Both halves are false on this branch. A disarm through `track.set_arm {armed: false}` **and** one
through `track.set_arm_many {armed: false}` each leave a recorded transaction whose class is
`irreversible` and whose `reversible` is `false`, and `control.undo` immediately after either one
fails typed `irreversible`, naming the command and its documented way back. I read that record out of
a real headless `zene` this session, and the project's own socket regression already asserts it.

The only thing the handlers do not return is the **private `__transaction` handler payload**, which
`control::finishResult` deletes from every reply before it reaches a client
(`src/core/ControlSchema.cpp:247`: `result->result.remove(QStringLiteral("__transaction"))`). So the
payload is not a public result field: no command's wire reply carries it, and its absence cannot be
the missing record. The record the finding asks for is made centrally, from the contract table.

## Code evidence

| Where | What it shows |
| --- | --- |
| `src/core/ControlCommandsArrangementState.cpp:237-247` | `disarmTrackArm` stops the capture, retires the journal and answers `armed_before`/`sample_rate`. Its own comment states the contract: "this records no inverse and says so". |
| `src/core/ControlCommandsArrangementState.cpp:451` | `armEach` drops a per-track `__transaction` because "neither arm verb records an inverse" — the arm and the disarm are deliberately symmetric. |
| `src/core/ControlSchema.cpp:247` | Every `__transaction` payload is stripped from the wire result, so "the command result has no `__transaction`" is true of every command, including ones whose record is known good. |
| `src/core/ControlRegistry.cpp:322-333` | `changedNothing`: an `irreversible` row with no journal step still counts as a change (`:332` returns false), so the call is recorded. |
| `src/core/ControlRegistry.cpp:623-636` | With no handler payload the registry builds the honest record: class from the contract table (`:629`), `reversible = journalled` = **false** (`:632-633`), mechanism "this command recorded no inverse or snapshot; " (`:634-635`), appended (`:636`). |
| `src/core/ControlReversibilityTableRecording.cpp:95-110`, `:113-121` | The rows are `R("track.set_arm", RC::Irreversible, false, ...)` and `R("track.set_arm_many", RC::Irreversible, false, ...)`; both reasons state that a take file outlives its capture and that disarming records no inverse either. |
| `src/core/ControlTransactions.cpp:132-152` | `transactions()` reports `command`, `class`, `before`, `inverse`, `reversible`, `mechanism` for **every** record — nothing is filtered out. |
| `src/core/ControlCommandsControl.cpp:422-428` | `control.undo`'s `answerIrreversibleTop` refuses any record with `reversible == false`, typed `irreversible`, with the row's reason and fallback. |
| `tests/control-record-inputs.py:549-552` | The existing regression: "the disarm half records no inverse and says why" — it takes the **last** `track.set_arm` record (the disarm) and requires its mechanism to contain "no inverse or snapshot". |

## Observed this session

`logs/probe-disarm-transaction.py` starts the built `build/zene` headless on a control socket, adds a
sample track, arms it to an explicit absolute take, disarms it with `track.set_arm {armed:false}`,
reads `control.transactions`, calls `control.undo`; then re-arms and disarms the same route through
`track.set_arm_many`, reads again and calls `control.undo` again. `logs/evidence-2.log`, verbatim:

```
TAKE EXISTS AFTER ARM: True
RECORD track.set_arm: {"before": {}, "class": "irreversible", "command": "track.set_arm", "inverse": {},
 "mechanism": "this command recorded no inverse or snapshot; ", "reversible": false, "step": 0}
<- control.undo {"error": {"kind": "irreversible", "message": "cannot undo 'track.set_arm' (class
 'irreversible'): arming a song track starts a capture on the record route ... instead: stop the capture
 with track.set_arm armed: false (or with record.disarm_track); the take: keep or delete ..."}, "ok": false}
RECORD track.set_arm_many: {"before": {}, "class": "irreversible", "command": "track.set_arm_many",
 "inverse": {}, "mechanism": "this command recorded no inverse or snapshot; ", "reversible": false, "step": 0}
<- control.undo {"error": {"kind": "irreversible", "message": "cannot undo 'track.set_arm_many' (class
 'irreversible'): arming the named routes creates WAV take files ... instead: stop each route with
 record.disarm_track ..."}, "ok": false}
PROBLEMS: []
```

The `control.transactions` reply before the first `control.undo` reported `count: 3`
(`track.add`, the arm, the disarm); the record printed above is the disarm's. What the record does
**not** carry is a `before` object: the honest fallback has no before-state, because neither arm verb
describes one. That is a descriptive nicety, not the defect the finding names ("no transaction record
saying that it cannot be undone") — and supplying a payload would break the existing assertion at
`tests/control-record-inputs.py:551`, which requires the disarm's mechanism to read "no inverse or
snapshot". I did not weaken that test.

## Commands and EXIT codes

`LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-2.r1/logs`, `WT=<worktree>`.

| Command | EXIT | Evidence |
| --- | ---: | --- |
| `cd $WT && git status --porcelain > $LOGS/status-before.log` | 0 | empty: no local edits when the work started |
| `cd $WT/build/tests && ctest -R '^ControlRecordInputs$' --output-on-failure > $LOGS/test-1.log 2>&1; echo EXIT=$?` | 0 | `1/1 Test #990: ControlRecordInputs ... Passed 6.51 sec` |
| `cd $WT/build/tests && ctest -V -R '^ControlRecordInputs$' > $LOGS/test-2.log 2>&1; echo EXIT=$?` | 0 | verbose run; the line `the disarm half records no inverse and says why   ok` is in it |
| `cd $LOGS && python3 -c '<extract the track.set_arm records from test-2.log>' > $LOGS/evidence-1.log 2>&1; echo EXIT=$?` | 0 | two `track.set_arm` records, both `"class": "irreversible"`, `"reversible": false` |
| `cd $LOGS && QT_QPA_PLATFORM=offscreen python3 probe-disarm-transaction.py > $LOGS/evidence-2.log 2>&1; echo EXIT=$?` | 0 | the block quoted above; `PROBLEMS: []` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $LOGS/gate-1.log 2>&1; echo EXIT=$?` | 0 | all eight gates PASS (`RESULT: PASS`), "0 changed files" |
| `cd $WT && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $WT new-p14-2 > $LOGS/submit-1.log 2>&1; echo EXIT=$?` | 1 | run **before** the report existed: "report ... missing", "nothing committed since the base" |
| `python3 -c 'import json;json.load(open("$LOGS/proof.json"))' > $LOGS/proof-validate.log 2>&1; echo JSON_EXIT=$?` | 0 | the proof manifest parses (`JSON_EXIT=0`) |
| `cd $WT && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $WT new-p14-2 > $LOGS/submit-2.log 2>&1; echo EXIT=$?` | 0 | `RESULT: PASS - submit`, "tests added or changed - claim-only closure" |

No product files were changed, so there is no `fix.patch`, no RED/GREEN pair and no rebuild to
prove: the finding is closed at step 2 of the procedure. The negative claim is proven by the code
above plus the live probe and the existing socket regression, not by a passing new test of mine.

## Self-check

1. **ASK "the regression test FAILS with your product change reverted and PASSES with it"** — not
   applicable: the verdict is FALSE-POSITIVE, so there is no product change to revert and no
   regression test of mine to run RED. The behaviour the finding claims is missing was measured on
   the **unmodified** tree (`git status --porcelain` was empty, `feature_check.py` reported "0 changed
   files"), by `evidence-2.log` (EXIT=0) and by `ControlRecordInputs` (EXIT=0 twice). The check's
   claim-only closure is what applies here: no `src/`, `include/` or `plugins/` file is in the diff.
2. **ASK "the test is deterministic"** — the runs are deterministic in the sense available here: no
   sleeps, waits or wall-clock assertions were added. The probe drives the socket in request order and
   asserts only on recorded state (`class`, `reversible`, and `control.undo`'s typed refusal), never
   on timing; `ControlRecordInputs` uses the shared harness's bounded waits. No sample-rate or
   frame-count assumptions: the probe asks for an explicit absolute take path.
3. **ASK "the fix is at the cause and complete; every caller and sibling checked"** — no fix was made,
   and the family was walked to confirm the absence is uniform, not an omission: `disarmTrackArm` has
   one caller, `setArm` (`ControlCommandsArrangementState.cpp:348`), which the batch reaches through
   `armEach` (`:444`); the sibling verbs `record.disarm_track` / `record.disarm_all` are the same shape
   (`src/core/ControlCommandsRecordingRoutes.cpp:260-277` and `:282` return no `__transaction` either)
   and their existing contract test asserts the same "no inverse or snapshot" record;
   `record.arm_track` (`:250-253`) is the one verb that supplies a payload, and the row is
   `irreversible` all the same —
   which is the proof that the payload is not what makes a record honest.
4. **ASK "no collateral damage"** — nothing was edited: no saved format, reply shape, limit or undo
   path changed. Old projects load as before (same code); the only files added anywhere are under the
   log folder (`probe-disarm-transaction.py`, `probe-workspace/`), not in the worktree. Gates: all
   PASS, exit 0.
5. **ASK "if ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract"** — the
   record is created by contract, not by the handler: `ControlRegistry.cpp:623-636` plus the rows at
   `ControlReversibilityTableRecording.cpp:95` and `:113`; the payload is stripped at
   `ControlSchema.cpp:247`; the record is published at `ControlTransactions.cpp:132-152`; and
   `control.undo` refuses it typed at `ControlCommandsControl.cpp:422-428`. Runtime: `evidence-2.log`.

## Other findings

- `track.set_arm {armed:false}` answers `"sample_rate": 0`
  (`src/core/ControlCommandsArrangementState.cpp:245`), while the sibling disarm
  `record.disarm_track` answers the engine's rate on a stopped route
  (`src/core/ControlCommandsRecordingRoutes.cpp:125-130`). Harmless but inconsistent; outside this
  finding, not changed here.
- The disarm's transaction record has an empty `before` object: a client reading
  `control.transactions` learns that the disarm is irreversible but not what route/take it stopped.
  Describing the before-state would be an improvement, and it is not the defect reported here; it
  would also contradict the existing assertion at `tests/control-record-inputs.py:551` ("no inverse
  or snapshot"), so it is a decision for the owner, not a silent edit.
