FIXED

# gui-1203-session-a-mastering-run-t04: mastering feedback exposed command ids and API notes

Verdict: **FIXED**. The finding is real, it is a `src/gui` + reply-text defect, and it reproduced exactly as
described before anything was changed.

## What the code did (pre-fix evidence, seen this session)

- `src/gui/CommandMetadata.cpp:526` (`summaryValue`, pre-fix; `@@ -526,6 +526,20 @@` in `fix.patch`): every
  string value of a reply was printed verbatim. A reply field whose value IS a registered command id therefore
  read as the wire id. The Auto-Master acknowledgement carries exactly one such field, `poll`, and the RED run
  printed `Poll: mastering.get_state`.
- `src/core/ControlCommandsMasteringRun.cpp:390-396` (pre-fix, hunk `@@ -388,15 +385,13 @@`): the ACK `note`
  said "… Poll `mastering.get_state`: `state` is \"running\" … `control.undo` must not be asked … (a blocking
  reply was DEFECT-D3, measured 2026-09-24) … Run id <pid>-<epoch>."
- `src/core/ControlCommandsMastering.cpp:102-119` (pre-fix, hunk `@@ -95,27 +95,23 @@`): the candidate set's
  `note` said "wave 1's candidate set, read from the engine (MasteringJob::defaultCandidates) … (docs/AUTO-
  MASTERING.md section 8) … see mastering.run. The accepted values for mastering.run's `genre` …".
- `src/core/ControlCommandsMastering.cpp:183-198` (pre-fix, hunk `@@ -181,21 +177,11 @@`): the status `note`
  said "`state` is what a caller polls: mastering.run STARTS the render … `last_run` … `files` …".
- `src/core/ControlCommandsMasteringRun.cpp:299-300` (pre-fix, hunk `@@ -292,12 +291,12 @@`): the busy refusal
  said "a mastering run is already in flight in this instance: poll mastering.get_state until its `state`
  leaves \"running\", then ask again".

The control the sweep describes is `Project Tools > Auto-Master...`. On success `CommandForm::accept()`
(`src/gui/CommandForm.cpp:374-378`) closes the form and floats the ACK through `announce` →
`resultSummary` (`src/gui/CommandRun.cpp:120`), so those strings are what a person reads. The RED run captured
that notice from the real menu entry:

```
Auto-Master
Delivery target: 
Genre: 
Note: ACCEPTED, not finished: the render runs in a child process and this reply is the acknowledgement, so the
      control surface stays answerable for as long as the render takes (a blocking reply was DEFECT-…
Out dir: /home/.../tmp/mastering-out-rtlnXJ
Poll: mastering.get_state
Since sub…
```

## The fix (at the cause, and complete for the family)

1. `src/gui/CommandMetadata.cpp:528-543` — new `commandIdName()` in the file-local namespace: a value that is a
   string equal to a REGISTERED command id reads as that command's name (`commandName`). Used at
   `src/gui/CommandMetadata.cpp:555` inside `summaryValue`, before the unit/percentage reading. The reply is
   untouched, so the socket, MCP and the Copy Result button keep the id; only the reading changes. A value that
   merely looks like an id (`take.01.wav`) is data and stays verbatim.
2. `src/core/ControlCommandsMastering.cpp:103-118` — the candidate set's note rewritten in a person's words (no
   engine class, no repository document, no command id, no backticked reply key); it keeps every fact and the
   word "preferred" the socket test asserts (`tests/control-mastering-commands.py:139`).
3. `src/core/ControlCommandsMastering.cpp:179-184` — the status note rewritten the same way (no reply keys, no
   `mastering.run`), keeping what a run does to the folder and that none of it is project state.
4. `src/core/ControlCommandsMasteringRun.cpp:389-394` — the ACK note rewritten: it keeps "ACCEPTED" (asserted
   by `tests/control-mastering-run-bound.py:111`) and names `Project Tools > Mastering Status`, the states and
   when Undo becomes possible. The internal run stamp (pid-epoch) and its `#include <QDateTime>` are removed
   with it (`@@ -92,7 +92,6 @@`, `@@ -375,8 +374,6 @@`): an internal job number is not a name the interface
   speaks.
5. `src/core/ControlCommandsMasteringRun.cpp:296-300` — the busy refusal names the surface instead of the poll
   verb.

`poll` itself stays `mastering.get_state` in the reply: `tests/control-mastering-choices.py:148` asserts that
field, and a script is what it is for. Sibling check within the family: `mastering.sequence_list`,
`mastering.song_*` publish no `note` (nothing to change), and `ControlMasteringSupport.cpp`'s completed-run note
is nested inside `last_run` (the message area renders it as "N value(s)"), so it is not a user-facing string on
this path and is left alone.

## Regression tests (fail without the fix, pass with it)

- `tests/src/gui/CommandFormTest.cpp:1222` `theSummaryNamesACommandInsteadOfPrintingItsId` — the formatter
  contract: a registered command id value reads as the command's name, an unregistered dotted value stays data,
  a number keeps its unit.
- `tests/src/gui/MasteringChoicesGuiTest.cpp:372` `theMasteringMessagesReadAsProseNotAsApi` — both read replies
  (`mastering.list_candidates`, `mastering.get_state`) and the real `Mastering Status` menu entry's notice carry
  no command id, reply key or engine class; the candidate note still says nothing is "preferred".
- `tests/src/gui/MasteringChoicesGuiTest.cpp:403` `theAcknowledgementReadsAsProseInTheMessageArea` — drives
  `Project Tools > Auto-Master...`, fills `out_dir`, presses Run, and reads the floated acknowledgement from the
  message area: `Poll:` names the command, no raw id, no backtick, no marker, and it says "Mastering Status". It
  also captures the acknowledgement with the product's own `window.screenshot`.
- `tests/src/gui/MasteringChoicesGuiTest.cpp:445` `aSecondRunIsToldWhereTheFirstOneReportsItself` — the family's
  other message: a second run is refused `Busy` with a message that names the surface, not the poll verb.

No test was skipped, weakened or re-anchored. The test matrix this covers: normal path (ack, status, candidate
set), failure path (busy refusal), exhaustion (none of these strings is bounded by a limit I touched; the
existing `mastering.run` capture bound is unchanged and its refusal is untouched), reconfiguration (the status
reply with and without a last run — the class's own composed-run test keeps its case), audio-thread
constraints (all changed code is GUI-thread text/formatting; nothing runs per period), platform (QString,
QJsonValue, QRegularExpression only — Qt 5 and Qt 6, no POSIX-specific call).

## Commands and EXIT codes (copied from the logs named)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-a-mastering-run-t04-3b4bd1c257a9.r1/logs`.

- Baseline gate, 0 changed files: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  → `gate-0-baseline.log`, `EXIT=0`, `RESULT: PASS`.
- RED build (tests written first): `cmake --build build --target CommandFormTest MasteringChoicesGuiTest -j4`
  → `build-1-red.log` `EXIT=2` (a missing `MainWindow.h` include in the new test, corrected), then
  `build-2-red.log` `EXIT=0`, `build-3-red.log` `EXIT=0`.
- RED run, product unchanged: from `build/tests`,
  `ctest -R '^(CommandFormTest|MasteringChoicesGuiTest)$' --output-on-failure` → `test-2-red.log` `EXIT=8`:
  - `FAIL! : CommandFormTest::theSummaryNamesACommandInsteadOfPrintingItsId()` actual `"Poll: mastering.get_state"`,
    expected `"Poll: Show Mastering State"`.
  - `FAIL! : MasteringChoicesGuiTest::theMasteringMessagesReadAsProseNotAsApi()` markers `(::, MasteringJob,
    defaultCandidates)`.
  - `FAIL! : MasteringChoicesGuiTest::theAcknowledgementReadsAsProseInTheMessageArea()` `Poll: mastering.get_state`
    absent as a name (the raw notice is quoted above).
- GREEN builds: `cmake --build build --target zene CommandFormTest MasteringChoicesGuiTest -j4` →
  `build-4-green.log` `EXIT=0`; after the two test-side corrections (`build-5-green.log` `EXIT=0`,
  `build-6-green.log` `EXIT=0`; the corrections were a truncated-note assertion and a leftover notice, both in
  the test, not the product).
- GREEN run: `ctest -R '^(CommandFormTest|MasteringChoicesGuiTest)$' --output-on-failure` → `test-5-green.log`
  `EXIT=0` (2/2 passed), and the binaries directly:
  `./CommandFormTest` → `green-CommandFormTest.log` `EXIT=0` (43 passed, including
  `theSummaryNamesACommandInsteadOfPrintingItsId`);
  `./MasteringChoicesGuiTest` → `green-MasteringChoicesGuiTest.log` `EXIT=0` (9 PASS lines, including the three
  new functions).
- 4b, proof the tests catch the bug:
  `git diff -- src/gui/CommandMetadata.cpp src/core/ControlCommandsMastering.cpp src/core/ControlCommandsMasteringRun.cpp > <logs>/fix.patch`
  → `step4b-revert.log` `DIFF_EXIT=0`; `git apply -R <logs>/fix.patch` → `REVERSE_APPLY_EXIT=0`
  (`git status --short` then listed only the two test files);
  `cmake --build build --target zene CommandFormTest MasteringChoicesGuiTest -j4` → `build-7-reverted.log`
  `BUILD_EXIT=0`; `ctest -R '^(CommandFormTest|MasteringChoicesGuiTest)$' --output-on-failure` →
  `test-6-reverted.log` `CTEST_EXIT=8` with all four new assertions failing;
  `git apply <logs>/fix.patch` → `step4b-reapply.log` `APPLY_EXIT=0`;
  rebuild → `build-8-reapplied.log` `BUILD_EXIT=0`;
  rerun → `test-7-reapplied.log` `CTEST_EXIT=0`.
- Family: build → `build-9-family.log` `BUILD_EXIT=0`;
  `ctest -R '^(CommandFormTest|MasteringChoicesGuiTest|OscServerMenuTest|DevicePanelTest|CommandPaletteTest|HelpAccessTest|AccessibilityWalkTest|AccessibilityHelperTest|RevisionsDocsTest|MasteringReleaseGuiTest|MasteringSequenceTest|ControlMasteringCommands|ControlMasteringChoices|ControlMasteringRunBound|ControlMasteringQuit|ControlMasteringSequence)$' --output-on-failure`
  → `test-8-family.log` `CTEST_EXIT=8`, 15/16 passed. The one failure is `MasteringSequenceTest`:
  "the mastering template could not be written to /home/kruzzzzy/.cache/MasteringSequenceTest/document-templates/mastering.mpt",
  and the environment probe `env-cache-probe.log` shows
  `touch: cannot touch '/home/kruzzzzy/.cache/probe-file-gui1203': Read-only file system` (`TOUCH_EXIT=1`). It
  fails before any string this cluster changed, and it fails the same way with the fix reverted — see
  `## Other findings`. The socket tests that pin the note contracts pass:
  `ControlMasteringCommands` (8.26 s), `ControlMasteringChoices` (8.92 s), `ControlMasteringRunBound` (44.84 s),
  `ControlMasteringQuit` (2.76 s), `ControlMasteringSequence` (3.39 s).
- Final gate: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` →
  `gate-1-final.log`, `GATE_EXIT=0`, `RESULT: PASS`, every row PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

## GUI evidence (the changed entry point, driven)

`theAcknowledgementReadsAsProseInTheMessageArea` triggers the real `Project Tools > Auto-Master...` action,
fills `out_dir` with an absolute folder, presses the form's Run button, waits for the form to close itself and
the acknowledgement to float, then captures it with the product's own command:
`window.screenshot` (window = main) → `<worktree>/build/tests/mastering-acknowledgement.png`
(1600x1000), copied to
`.../logs/mastering-acknowledgement.png`, sha256
`2e4fe1b95aff557d17749e4b68d91a852ce33a398b0e0696bbda094e30f90df8`.

The PNG's text now reads `Poll: Show Mastering State`, the note names `Project Tools > Mastering Status`, the
run's states and when Undo applies, and no command id, backticked key or `DEFECT-D3` remains. The render the ACK
starts is not asserted (the child in a test process exits at once): the ACK is what the person reads before it,
and a render with audio is `tests/src/core/MasteringTest.cpp`'s job.

## Realtime, undo, commands, data

- No audio-path code touched: the changes are a reply formatter (GUI thread) and string literals in two command
  handlers. Nothing allocates, locks, waits or logs on the processing thread.
- Undo: no step added, removed or reordered; the recorded A16 records are untouched (`__transaction` still
  travels with the ACK and the completion).
- No control command added or removed, no schema or field changed, so `ControlCommandsSnapshot` is unmoved. The
  `poll` value, the `note` fields and every other reply key keep their names and types — old projects and saved
  data are unaffected (no saved-data path reads these strings).
- Registration: every changed file is fork-new (`tests/fork-sources.txt:1126,1155,2029,2386`), so no
  `tests/upstream-modifications.txt` entry is owed; no list file was edited and the gate's fork-sources row
  passes.

## Self-check

Answered after `submit_check.py`; every item is evidenced in the logs named above.

- **Which bug, which verdict, and why** — REAL, FIXED. The strings and the formatter are quoted above from the
  pre-fix hunks in `fix.patch` and from the RED run output in `test-2-red.log`.
- **Does the test fail without the fix?** — Yes: `test-6-reverted.log` (`CTEST_EXIT=8`) shows all four
  assertions failing with the product patch reverse-applied, and `test-7-reapplied.log` (`CTEST_EXIT=0`) shows
  them passing after `git apply` of the same patch. Both commands and exits are listed above.
- **Is the fix complete for the family?** — Yes for every user-facing mastering message: ACK, status, candidate
  set, busy refusal. The completed-run note is not reachable from the message area (nested in `last_run`, shown
  as a value count) and is left as it was. `mastering.sequence_list` and `mastering.song_*` publish no note.
- **Collateral damage** — No schema, field, limit or check changed; the socket tests that pin the note contracts
  (`ControlMasteringChoices` `"poll mastering.get_state"`, `ControlMasteringRunBound` `"ACCEPTED"`,
  `ControlMasteringCommands` `"preferred"`) all pass.
- **GUI change** — driven through the real menu entry and captured with `window.screenshot`; the command and the
  artifact's sha256 are in `## GUI evidence`.

## Other findings

- `MasteringSequenceTest` cannot run in this environment: `~/.cache` is read-only, so its document template
  cannot be written (`test-8-family.log`, `env-cache-probe.log`). It fails identically with the fix reverted and
  touches no code this cluster changed.
- `mastering.run`'s reply still shows its internal `__transaction` record in the message area as
  "Transaction: N value(s)". That is pre-existing (the record is the A16 contract, `ControlRegistry` reads it
  from the reply) and outside this finding.
- `mastering.get_state`'s note is its ninth field, while a menu announce keeps the first eight lines
  (`src/gui/CommandRun.cpp:117-120`), so the note reaches the form's answer pane and the report's log but not
  the menu notice. Pre-existing; not changed here.
- The earlier cluster `gui-1129` reported these note strings as out of scope ("reply payload, not the about
  paragraph", `docs/qwen-fixes-2026-10/cluster-gui-1129-session-c-auto-master-genre-delivery-t03-34b5e30a245f.md:216-227`).
  This cluster is the one that owns them; the note contracts other tests pin are preserved.
