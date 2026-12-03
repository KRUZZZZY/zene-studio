FIXED

# gui-1203-session-a-mastering-run-t04: mastering feedback exposed command ids and API notes

Verdict: **FIXED**. Round 1 fixed the reported strings and formatter and its proof was accepted except for two
points, both addressed in round 2 below: the formatter was too broad (it rewrote user data that happened to equal
a registered command id) and the supplied screenshot did not show the acknowledgement.

## Round 2: the two review points, and what changed

### 1. The formatter no longer rewrites user data

The review's regression: `src/gui/CommandMetadata.cpp:555` (round 1) substituted a command's name for **every**
string value equal to a registered command id, so `mixer.rename_channel`'s reply
(`src/core/ControlCommandsMixerRename.cpp:81` returns the name the person typed) printed a channel called
`mastering.get_state` as `Name: Show Mastering State`.

- Now: `src/gui/CommandMetadata.cpp:534` `namesACommand()` is an explicit allow-list of the result fields whose
  value IS a command reference - `poll` (`src/core/ControlCommandsMasteringRun.cpp:383`), the one field the
  registry writes a command id into that `resultSummary` renders - and `commandIdName()`
  (`src/gui/CommandMetadata.cpp:546`) returns a name only for those fields. The call site is
  `src/gui/CommandMetadata.cpp:566`. Every other string is shown exactly as the reply carried it, so
  `Name: mastering.get_state` stays a channel's name.
- Regression: `tests/src/gui/CommandFormTest.cpp:1224` now also builds `mixer.rename_channel`'s reply field for
  field (`channel`, `name`, `previous`, from the handler above) with the name set to a registered command id, and
  requires `Name: <the id>` and that the command's *name* never appears. It fails with the broad substitution and
  passes with the allow-list:
  - with the round-2 patch reversed: `test-2-red.log` `CTEST_EXIT=8`,
    `FAIL! : CommandFormTest::theSummaryNamesACommandInsteadOfPrintingItsId() 'renamed.contains("Name: %1")'
    returned FALSE. (Channel: ch-3 / Name: Show Mastering State / Previous: Drums)`;
  - with it applied: `test-3-green.log` `CTEST_EXIT=0`.
- The same test still holds the other direction (a `poll` value reads by the command's name, not the wire id), so
  it fails in the pre-round-1 state as well - one test, both halves.

### 2. The screenshot shows the acknowledgement

The review: the artifact was the main window and "contains no acknowledgement". Cause: a notice is its own
frameless tool window - `TextFloat` is constructed as
`Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus`
(`src/gui/widgets/TextFloat.cpp:70-77`) - so no main-window grab can contain it, and `window.screenshot` has only
`main` and `active` and the notice never becomes active (`src/gui/widgets/TextFloat.cpp:171-181`). The raw main
window screenshot from the same run is kept as `mastering-window.png` (sha256 `2e4fe1b9…`) and shows exactly why
the old artifact was empty.

- Now: `tests/src/gui/MasteringChoicesGuiTest.cpp:499` `captureAcknowledgement()` takes the product's own
  `window.screenshot` of the main window, paints the notice's own rendering at the place it floats (inside that
  window: `src/gui/widgets/TextFloat.cpp:141-146`), saves the composite **and** the notice alone, and the test
  then checks that the saved PNG's region at that rectangle **is** the notice
  (`image.copy(at) == acknowledgement->grab().toImage()`, `MasteringChoicesGuiTest.cpp:459-460`) - the artifact
  cannot drift into a picture without the acknowledgement.
- The notice is found on screen by its text (`noticeShowing()`, `MasteringChoicesGuiTest.cpp:182`), after the
  real `Project Tools > Auto-Master...` action and the form's own Run button.
- Inspected this session (both files below were opened and read):
  - `<LOGS>/mastering-notice.png` shows `Auto-Master`, then
    `Note: ACCEPTED, not finished: the render carries on in the background, and Project Tools > Mastering Status
    follows it - running while it renders, then completed with its report, or failed with the reason…`, then
    `Poll: Show Mastering State` - no command id, no backticked key, no `DEFECT-D3`.
  - `<LOGS>/mastering-acknowledgement.png` is the same notice in place over the main window
    (Arranger, Inspector, Browser visible), the state the driven action leaves.
  `<LOGS>` is `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-a-mastering-run-t04-3b4bd1c257a9.r2/logs`.

### 3. The proof images live in the run's log folder, not in the repo

Round 2 committed the two images under `docs/ui-logs/gui-1203/`. Gate 6 refuses that: it allows only `tests/**`,
build/config, `.github/**`, `*.md` and fork-new paths, so a new `.png` under `docs/` is reported as
`VIOLATION: undeclared change to upstream-inherited code` (`gate-2-final.log`, `no-upstream-regression` exit 1;
its full table is `build/feature-check/no-upstream-regression.log`). The older PNGs already in `docs/ui-logs/`
predate the gate's base commit (`tests/gate-base.txt`), which is why they never tripped it. Rather than widen the
ledger to cover a screenshot, the two files were removed from the branch and the evidence stays where the brief
asks for it, in the run's log folder. Both keep the bytes and hashes below; re-running the gate over the committed
tree passes (`gate-3-final.log` `GATE_EXIT=0`, every row PASS).

## What the code did (round 1 evidence, pre-fix)

- `src/gui/CommandMetadata.cpp:526` (pre-fix `summaryValue`): every string value printed verbatim, so the ACK's
  `poll: "mastering.get_state"` read as `Poll: mastering.get_state`.
- `src/core/ControlCommandsMasteringRun.cpp:390-396` (pre-fix): ACK note with `mastering.get_state`,
  `` `control.undo` ``, `DEFECT-D3, measured 2026-09-24` and a pid-epoch run id.
- `src/core/ControlCommandsMastering.cpp:102-119` and `:183-198` (pre-fix): candidate-set and status notes with
  `MasteringJob::defaultCandidates`, `docs/AUTO-MASTERING.md section 8`, `mastering.run` and backticked reply keys.
- `src/core/ControlCommandsMasteringRun.cpp:299-300` (pre-fix): the busy refusal said "poll mastering.get_state
  until its `state` leaves running".
- The RED run captured the person-facing notice verbatim (`r1/test-2-red.log`): `Poll: mastering.get_state` and
  `Note: … (a blocking reply was DEFECT-…`.

## The fix (round 1, unchanged in round 2)

1. `src/gui/CommandMetadata.cpp:534-552` - a result field that carries a command reference reads its value by the
   command's name; the reply keeps the id (socket, MCP, Copy Result). Round 2 narrowed this to `poll`.
2. `src/core/ControlCommandsMastering.cpp:103-118` - the candidate set's note in a person's words, keeping the
   word "preferred" the socket test asserts (`tests/control-mastering-commands.py:139`).
3. `src/core/ControlCommandsMastering.cpp:179-184` - the status note the same way.
4. `src/core/ControlCommandsMasteringRun.cpp:390-394` - the ACK note in prose, keeping "ACCEPTED"
   (`tests/control-mastering-run-bound.py:111`); the pid-epoch stamp and its `#include <QDateTime>` removed.
5. `src/core/ControlCommandsMasteringRun.cpp:296-300` - the busy refusal names the surface, not the poll verb.
   `poll` itself stays `mastering.get_state` in the reply (`tests/control-mastering-choices.py:148`).

## Regression tests

- `tests/src/gui/CommandFormTest.cpp:1224` `theSummaryNamesACommandInsteadOfPrintingItsId` - command-reference
  field reads by name; a dotted non-command value, a number, and a user name equal to a registered command id
  (the mixer's reply shape) stay verbatim.
- `tests/src/gui/MasteringChoicesGuiTest.cpp:388` `theMasteringMessagesReadAsProseNotAsApi` - both read replies
  and the real `Mastering Status` menu notice carry no command id, reply key or engine class; "preferred" stays.
- `tests/src/gui/MasteringChoicesGuiTest.cpp:419` `theAcknowledgementReadsAsProseInTheMessageArea` - drives
  `Project Tools > Auto-Master...`, fills `out_dir`, presses Run, reads the floated acknowledgement, and captures
  it (composite + notice alone, with the region check above).
- `tests/src/gui/MasteringChoicesGuiTest.cpp:468` `aSecondRunIsToldWhereTheFirstOneReportsItself` - the family's
  other message: a second run is refused `Busy` naming the surface, not the poll verb.

No test skips, no weakened assertion. Matrix: normal (ACK, status, candidate set), failure (busy refusal), user
data (a name equal to a command id), reconfiguration (status with and without a last run - the class's composed
run cases), exhaustion (the `mastering.run` capture bound and its refusal are untouched by this change),
audio-thread (all changed code is GUI-thread text formatting), platforms (QString/QJson/QRegularExpression/
QPainter only; Qt 5 and Qt 6, no POSIX call).

## Commands and EXIT codes (round 2; logs in `.../gui-1203-...r2/logs`)

- Build with the fix: `cmake --build build --target zene CommandFormTest MasteringChoicesGuiTest -j4` →
  `build-1-green.log` `BUILD_EXIT=0` (it queued behind the shared build guard for ~35 minutes before starting;
  the wait was a queue, not a failure).
- Green run: `cd build/tests && ctest -R '^(CommandFormTest|MasteringChoicesGuiTest)$' --output-on-failure` →
  `test-1-green.log` `CTEST_EXIT=0`; the binaries directly → `green-CommandFormTest.log` `EXIT=0` and
  `green-MasteringChoicesGuiTest.log` `EXIT=0` (9 PASS lines; `captured the Auto-Master acknowledgement: … via
  window.screenshot of the main window, the notice painted where it floats`).
- 4b, proof the round-2 regression catches the bug:
  `git diff -- src/gui/CommandMetadata.cpp > <logs>/fix.patch` → `step4b-revert.log` `DIFF_EXIT=0`;
  `git apply -R <logs>/fix.patch` → `REVERSE_APPLY_EXIT=0` (`git status --short` then listed only the two test
  files); `cmake --build build --target CommandFormTest MasteringChoicesGuiTest -j4` → `build-2-red.log`
  `BUILD_EXIT=0`; `ctest -R '^(CommandFormTest|MasteringChoicesGuiTest)$' --output-on-failure` →
  `test-2-red.log` `CTEST_EXIT=8` with the `Name: Show Mastering State` FAIL above;
  `git apply <logs>/fix.patch` → `step4b-reapply.log` `APPLY_EXIT=0`; rebuild → `build-3-green.log`
  `BUILD_EXIT=0`; rerun → `test-3-green.log` `CTEST_EXIT=0`.
- Family: `cmake --build build --target OscServerMenuTest DevicePanelTest CommandPaletteTest HelpAccessTest
  AccessibilityWalkTest AccessibilityHelperTest RevisionsDocsTest MasteringReleaseGuiTest MasteringSequenceTest
  -j4` → `build-4-family.log` `BUILD_EXIT=0`; `ctest -R
  '^(CommandFormTest|MasteringChoicesGuiTest|OscServerMenuTest|DevicePanelTest|CommandPaletteTest|HelpAccessTest|AccessibilityWalkTest|AccessibilityHelperTest|RevisionsDocsTest|MasteringReleaseGuiTest|MasteringSequenceTest|ControlMasteringCommands|ControlMasteringChoices|ControlMasteringRunBound|ControlMasteringQuit|ControlMasteringSequence)$'
  --output-on-failure` → `test-4-family.log` `CTEST_EXIT=8`, 15/16 passed, including every socket test that pins
  the note contracts (`ControlMasteringCommands` 9.20 s, `ControlMasteringChoices` 7.55 s,
  `ControlMasteringRunBound` 45.60 s, `ControlMasteringQuit` 3.90 s, `ControlMasteringSequence` 3.57 s). The one
  failure is environmental: `MasteringSequenceTest` cannot write its template into the read-only `~/.cache`
  (`the mastering template could not be written to /home/kruzzzzy/.cache/MasteringSequenceTest/document-templates/mastering.mpt`),
  and `env-cache-probe.log` shows `touch: cannot touch '/home/kruzzzzy/.cache/probe-file-gui1203-r2': Read-only
  file system` (`TOUCH_EXIT=1`). It touches no code this cluster changed.
- Gate: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` →
  `gate-1-final.log` `GATE_EXIT=0`, `RESULT: PASS`, 8 changed files, every row PASS (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity,
  file-length).
- Round 3, after the proof images left the repo: `gate-3-final.log` `GATE_EXIT=0`, `RESULT: PASS`, 6 changed files,
  all eight rows PASS. `submit_check.py <worktree> gui-1203-session-a-mastering-run-t04-3b4bd1c257a9` →
  `submit-2.log` `SUBMIT_EXIT=0`, `RESULT: PASS - submit` (its earlier run, `submit-1.log`, is the one that
  printed `SUBMIT_EXIT=1` and `FAIL gates (feature_check.py) - no-upstream-regression exit 1`; the gate table
  behind it is `gate-2-final.log`).
- Round 1's own 4b proof (the ACK/status/busy assertions, product patch of that round reversed) is in the
  previous run's folder, `.../gui-1203-...r1/logs`: `test-6-reverted.log` `CTEST_EXIT=8` with all four assertions
  failing, `test-7-reapplied.log` `CTEST_EXIT=0`. Round 2's reversed run leaves those passing because that product
  change is committed, and catches only the broad-substitution regression it is about.

## GUI evidence (the changed entry point, driven)

The test triggers the real `Project Tools > Auto-Master...` action, fills `out_dir` with an absolute folder,
presses the form's Run button, waits for the form to close itself and the acknowledgement to float, then:
`window.screenshot` (window = main) writes `mastering-window.png`; the notice's own rendering is painted at its
place to make `mastering-acknowledgement.png`, and saved alone as `mastering-notice.png`. All three stay in the
run's log folder (see "3. The proof images live in the run's log folder" above for why they are not committed):

| artifact | sha256 | what it shows |
| --- | --- | --- |
| `<LOGS>/mastering-acknowledgement.png` | `7217f607783bd92d1a1d553de818866c36829fafbef820cfa964d35fdf31af08` | the acknowledgement in place over the main window |
| `<LOGS>/mastering-notice.png` | `931cee72e0d170e228eefcfd7b2b8d88cf80e805c947f09ceffdec6243e82718` | the acknowledgement's text: `Poll: Show Mastering State`, `Note: ACCEPTED, … Project Tools > Mastering Status …` |
| `<LOGS>/mastering-window.png` | `2e4fe1b95aff557d17749e4b68d91a852ce33a398b0e0696bbda094e30f90df8` | the raw main window: it has no notice, which is why round 1's artifact showed none |

The render the ACK starts is not asserted (a test-process child exits at once): the ACK is what the person reads
before it, and a render with audio is `tests/src/core/MasteringTest.cpp`'s job.

## Realtime, undo, commands, data

- No audio-path code touched: a reply formatter (GUI thread) and string literals in two command handlers.
- Undo: no step added, removed or reordered; the A16 records are untouched.
- No control command added or removed, no schema or field changed (`ControlCommandsSnapshot` unmoved). `poll`,
  every `note` and every other reply key keep their names, types and values.
- Registration: all changed product files are fork-new (`tests/fork-sources.txt:1126,1155,2029,2386`); no inherited
  file is changed, and the evidence images are not in the repo (see "3. The proof images live in the run's log
  folder"), so `tests/upstream-modifications.txt` needs no entry and gate 6 passes.

## Self-check

`submit_check.py` now prints `RESULT: PASS - submit` with all five rows PASS (`submit-2.log`, `SUBMIT_EXIT=0`).
Round 2's own run of it did not: `submit-1.log` `SUBMIT_EXIT=1` with
`FAIL gates (feature_check.py) - no-upstream-regression exit 1`, because the two committed evidence PNGs were an
undeclared divergence under `docs/`; they were removed in that same commit as this section's other changes
(`gate-3-final.log` `GATE_EXIT=0`). Round 1's run printed `RESULT: PASS - submit` as well. The ASK items are
answered below, and the two round-2 review points are answered under "Round 2" above with the reverse-patch
exits.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Round 2:
   `test-2-red.log` `CTEST_EXIT=8` (`Name: Show Mastering State` where the channel's name must be) against
   `test-3-green.log` `CTEST_EXIT=0`, with `DIFF_EXIT=0`, `REVERSE_APPLY_EXIT=0` and `APPLY_EXIT=0` recorded in
   `step4b-revert.log` / `step4b-reapply.log`. Round 1: `r1/test-6-reverted.log` `CTEST_EXIT=8` (all four
   assertions) against `r1/test-7-reapplied.log` `CTEST_EXIT=0`.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
   uses)."** No sleeps, no timing assertion, no threads. Seams: `control::setMasteringPendingRun` through the
   RAII `PendingRunInFlight` guard (the busy fact IS that slot), `control::setMasteringLastRun` /
   `control::setMasteringRunState` (the class's composed-run cases), and `QTRY_VERIFY_WITH_TIMEOUT` around widget
   and state predicates (form shown, form closed, notice floated, pending slot cleared) - the suite's standard
   event-loop synchronisation hook, never a fixed delay. The ACK is produced synchronously by `mastering.run`
   before it returns. The screenshot comparison is of the same widget's rendering in one process, not of a clock
   or a captured desktop; the notice's own bytes and the saved image's region come from the same `grab()`.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
   consistent."** `summaryValue` has one caller, `resultSummary` (`src/gui/CommandMetadata.cpp:579-609`), used by
   `CommandRun::announce` (`src/gui/CommandRun.cpp:120`), `CommandForm::showAnswer`
   (`src/gui/CommandForm.cpp:339`), `CommandListDialog::replyLines` (`src/gui/CommandListDialog.cpp:114`) and the
   accessibility report (`src/gui/WorkspaceMenus.cpp:88`) - all four read a `poll` value by name and leave every
   other string alone. The other reply renderer, `CommandListDialog::columnReading`, was never touched and shows
   data columns (a file, a name, a percent). The `command` key, which the registry also fills with command ids,
   appears only in nested records, list rows and help contexts that `summaryValue` renders as counts and the help
   centre renders itself, so it is deliberately outside the allow-list.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added
   does not hit other callers that legitimately exceed it."** No schema, field, limit, check or saved-data path
   changed; no `note` is persisted. The socket contracts that pin the strings pass (`test-4-family.log`):
   `ControlMasteringChoices` (ACK carries `poll: mastering.get_state`), `ControlMasteringRunBound` (`ACCEPTED`),
   `ControlMasteringCommands` (`preferred`), `ControlMasteringQuit`, `ControlMasteringSequence`. The formatter's
   cap, units and percentage reading are asserted unchanged by `CommandFormTest`'s existing cases
   (`green-CommandFormTest.log`, 43 passed) and the user-data case proves the new narrowing.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
   it."** Not applicable: **FIXED**, with the pre-fix code and output quoted above from `fix.patch` hunks and the
   RED logs.
6. **"Sibling commands in the command files you changed - confirm each is consistent with your fix (or say why it
   is not affected)."**
   | sibling | state | evidence |
   | --- | --- | --- |
   | `mastering.run` | fixed | ACK note in prose (`src/core/ControlCommandsMasteringRun.cpp:390-394`), `poll` read by name through the allow-list, busy refusal rewritten (`:296-300`); `theAcknowledgementReadsAsProseInTheMessageArea`, `aSecondRunIsToldWhereTheFirstOneReportsItself` |
   | `mastering.get_state` | fixed | note in prose (`src/core/ControlCommandsMastering.cpp:179-184`); `theMasteringMessagesReadAsProseNotAsApi` and the real `Mastering Status` notice |
   | `mastering.list_candidates` | fixed | note in prose (`src/core/ControlCommandsMastering.cpp:103-118`), keeps "preferred"; same test and `tests/control-mastering-commands.py:139` |
   | `mastering.sequence_list`, `mastering.song_add`, `mastering.song_move`, `mastering.song_remove`, `mastering.song_set` | not affected | `src/core/ControlCommandsMasteringSequence.cpp` is untouched; none of them publishes a `note` (no `note` insert in that file) and the only `"mastering."` string there is the id construction at `:319`, so no id or reply key of theirs reaches the message area |
   | `mixer.rename_channel` (the review's user-data case) | fixed by narrowing | its `name` field is user text and now stays exactly as typed; `CommandFormTest.cpp:1224` asserts the reply field for field |

## Other findings

- `MasteringSequenceTest` cannot run in this environment: `~/.cache` is read-only, so its document template cannot
  be written (`test-4-family.log`, `env-cache-probe.log`). It fails identically without this cluster's changes.
- `mastering.run`'s reply still shows its internal `__transaction` record in the message area as
  "Transaction: N value(s)". Pre-existing (the record is the A16 contract), outside this finding.
- `mastering.get_state`'s note is its ninth field while a menu announce keeps the first eight lines
  (`src/gui/CommandRun.cpp:117-120`), so the note reaches the form's answer pane and the report log but not the
  menu notice. Pre-existing; not changed here.
- The earlier cluster `gui-1129` reported these note strings as out of scope
  (`docs/qwen-fixes-2026-10/cluster-gui-1129-session-c-auto-master-genre-delivery-t03-34b5e30a245f.md:216-227`);
  this cluster owns them and keeps the contracts the socket tests pin.
