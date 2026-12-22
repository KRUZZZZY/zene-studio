FIXED

# cluster gui-1129-session-c-auto-master-genre-delivery-t03-34b5e30a245f - Auto-Master form exposes API and implementation prose

## Verdict: REAL. The words were the defect, and they are fixed where they live.

`mastering.run` is the command behind Project Tools > Auto-Master...
(`src/gui/shell/ShellCommandMenus.cpp:528`), and a command form's about paragraph **is** the
command's registered description, verbatim:

- `src/gui/CommandForm.cpp:100-101` - `new QLabel(commandDescription(m_call.id), this)`, object
  name `commandFormAbout` at `:103`.
- `src/gui/CommandMetadata.cpp:276-281` - `commandDescription` returns `command->description`.
- `tests/src/gui/DevicePanelTest.cpp:669-675` - a test pins that identity as the intended design:
  "The form shows the registered description ... the same text control.commands_list / MCP hand an
  agent".

So the paragraph a musician read in the dialog was the wire/implementation documentation. Pre-fix
`src/core/ControlCommandsMasteringRun.cpp` (line numbers from the diff hunk
`@@ -408,34 +408,35 @@`; the finding's `:413` is exact):

| pre-fix line | text a person saw | what it named |
| --- | --- | --- |
| `:413` | "branch every candidate of MasteringJob::defaultCandidates() off that one render" | a C++ class and call |
| `:420` | "the control surface (control.ping included) stays answerable" | a command id (the run's own liveness probe) |
| `:422` | "appears in `mastering.get_state`'s `last_run`" | another command id |
| `:412` | "counted by the render machinery, returned as render_count" | internal machinery + a schema key |
| `:417`, `:426`, `:429` | "a serialised copy", "a recorded action checkpoint", "`control.undo`" | process/API vocabulary |

The sibling `mastering.list_candidates` description carried the same class name
(`src/core/ControlCommandsMastering.cpp:212` pre-fix), and the help window shows descriptions too,
so that phrase was fixed the same way (`src/core/ControlCommandsMastering.cpp:211-213`).

Precedent for fixing the description rather than the form: `tests/src/gui/SampleEditorDocsTest.cpp:217-249`
corrects agent-facing description strings that read wrong to a person and asserts the new content.

Decision: **not** a GUI override. The form showing the registered description is tested design, so a
second text in the GUI would contradict `DevicePanelTest`; and the description is text a person
reads in three places (form, help window, agent surface), so the words are the cause.

## The fix (2 product files, text only, no behaviour change)

- `src/core/ControlCommandsMasteringRun.cpp:411-439` - the `mastering.run` description rewritten to
  the person who runs it: "the engine's own candidate set", "the command starts the render ... so
  the whole session stays answerable", "the status answer's `last_run`", "undo takes the files this
  run created back out". Every operational fact is kept: one render and the render count, one wav
  per candidate in the chosen folder, the BS.1770-4 measurement set and the verdicts, required
  absolute `out_dir`, the session is not modified, the async ack and where the run's document
  appears, a second run refused `busy`, the 64 MiB undo bound and undo only after completion, no
  best candidate, and `genre`/`delivery_target` as labels only. No command id, no C++ name, no
  process vocabulary. The reply's own `poll` field still names the verb a caller polls
  (`src/core/ControlCommandsMasteringRun.cpp:386`), and the schema keys stay in the text so a
  caller can map it to `args_schema`/`result_schema`.
- `src/core/ControlCommandsMastering.cpp:211-213` - the same class name removed from the
  `mastering.list_candidates` description ("The set is the engine's own - it varies target
  loudness, ceiling and dynamics ...").

The command surface is unchanged: no id added or removed (`ControlCommandsSnapshot` passes,
EXIT=0), and nothing here runs on the audio thread - both edits are string literals in
registration code that runs once at startup on the GUI thread (no allocation, lock, log or wait
added to any render path).

## Test matrix (before editing)

| path | what is exercised |
| --- | --- |
| normal | Project Tools > Auto-Master... is triggered on the real menu; the form that opens is read from `commandFormAbout`; it must equal the registered description and carry no implementation/API prose, and must still say candidate, folder, undo |
| failure / refusal | the form text is also asserted to be the registry's own text (`QCOMPARE(text, description)`), so a paragraph that drifts from the command fails rather than passing |
| family / sibling | every description in the mastering family (run, list_candidates, get_state, sequence_list) names no engine class - the help window shows them |
| exhaustion | not applicable: static text, no resource, no count or bound |
| reconfiguration | not applicable: the text is registration-time data; no runtime switch changes it |
| audio thread | not applicable to the text itself; both files are registration code, verified by diff (string literals only) |
| platforms | `QStringLiteral` only, no Qt-6-only API, no platform path; Qt 5.15 / MSVC unaffected |

## Regression test

`tests/src/gui/MasteringChoicesGuiTest.cpp`:
`MasteringChoicesGuiTest::autoMasterFormReadsAsProseNotAsApi` (`:275`), with the helpers
`implementationMarkers` (`:119`, the T03/T04 markers: a C++ scope, an empty call, the C++ null
words, a raw `group.verb` id) and `masteringDescriptions` (`:132`).

## Commands and exit codes (all logs in the run's log folder)

| step | command | EXIT | log |
| --- | --- | ---: | --- |
| build the test alone (RED state, product unfixed) | `cmake --build build --target MasteringChoicesGuiTest -j4` | 0 | `build-1-test-target.log` |
| RED, before the fix | `./MasteringChoicesGuiTest autoMasterFormReadsAsProseNotAsApi` (from `build/tests`) | 1 | `red-1-test.log` |
| build with the fix | `cmake --build build --target zene MasteringChoicesGuiTest -j4` | 0 | `build-2-green.log` |
| GREEN, the new case | `./MasteringChoicesGuiTest autoMasterFormReadsAsProseNotAsApi` | 0 | `green-1-test.log` |
| GREEN, whole binary | `./MasteringChoicesGuiTest` | 0 | `green-2-binary.log` |
| build the family | `cmake --build build --target CommandFormTest DevicePanelTest MasteringReleaseGuiTest MasteringTest MasteringSequenceTest -j4` | 0 | `build-3-family.log` |
| family | `ctest -R '^(MasteringChoicesGuiTest\|MasteringReleaseGuiTest\|CommandFormTest\|DevicePanelTest\|MasteringSequenceTest\|MasteringTest)$' --output-on-failure` | 8 | `test-1-family.log` |
| id surface | `ctest -R '^ControlCommandsSnapshot$' --output-on-failure` | 0 | `test-2-snapshot.log` |

The RED run failed on the markers it names:

```
FAIL!  : MasteringChoicesGuiTest::autoMasterFormReadsAsProseNotAsApi() 'markers.isEmpty()' returned FALSE.
   (the Auto-Master form shows implementation or control API prose: ::, (), MasteringJob, defaultCandidates, control.ping)
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 4944ms
EXIT=1
```

`ctest` EXIT=8: 5 of 6 passed; `MasteringSequenceTest` failed on this host because `~/.cache` is
mounted read-only in this session - `touch ~/.cache/probe-file` prints
`Read-only file system`, `TOUCH_EXIT=1` (`env-1-cache-readonly.log`), and the test's own message is
"the mastering template could not be written to /home/kruzzzzy/.cache/MasteringSequenceTest/document-templates/mastering.mpt".
It fails identically with the product change reverted (`diag-2-sequence-reverted.log`, EXIT=6,
same six cases), so it is an environment limit, not this change. The other five passed:
DevicePanelTest (the description/identity test), CommandFormTest, MasteringReleaseGuiTest,
MasteringChoicesGuiTest, MasteringTest.

## Proof the test catches the bug (step 4b)

| step | command | EXIT | log |
| --- | --- | ---: | --- |
| patch out the product change | `git diff -- src/core/ControlCommandsMasteringRun.cpp src/core/ControlCommandsMastering.cpp > LOG/fix.patch` | 0 (`GIT_DIFF_EXIT=0`) | `proof-3-revert-final.log` |
| revert | `git apply -R LOG/fix.patch` | 0 (`GIT_APPLY_REVERSE_EXIT=0`) | `proof-3-revert-final.log` |
| rebuild | `cmake --build build --target zene MasteringChoicesGuiTest -j4` | 0 | `build-7-reverted-final.log` |
| RED again, control | `./MasteringChoicesGuiTest autoMasterFormReadsAsProseNotAsApi` | 1 | `red-3-reverted-final.log` |
| reapply | `git apply LOG/fix.patch` | 0 (`GIT_APPLY_EXIT=0`) | `proof-4-sibling-only.log` |
| rebuild | `cmake --build build --target zene MasteringChoicesGuiTest -j4` | 0 | `build-9-final-restored.log` |
| GREEN again | `./MasteringChoicesGuiTest autoMasterFormReadsAsProseNotAsApi` | 0 | `green-5-final-restored.log` |
| GREEN, whole binary | `./MasteringChoicesGuiTest` | 0 (6 passed) | `green-6-final-binary.log` |

Each product edit is proven separately:

- revert **both** files -> RED on the form paragraph
  (`red-3-reverted-final.log`: `::, (), MasteringJob, defaultCandidates, control.ping`, EXIT=1).
- revert **only** `src/core/ControlCommandsMastering.cpp` (the sibling), keeping the `mastering.run`
  fix: `git diff -- src/core/ControlCommandsMastering.cpp > LOG/sibling.patch` (EXIT 0) and
  `git apply -R LOG/sibling.patch` (EXIT 0, `proof-4-sibling-only.log`), rebuild
  (`build-8-sibling-reverted.log`, EXIT=0), run -> RED on the family assertion
  (`red-4-sibling-reverted.log`: "a mastering description names the engine's class: The mastering
  candidate set wave 1 generates ...", EXIT=1); `git apply LOG/sibling.patch` (EXIT 0,
  `proof-5-sibling-reapply.log`), rebuild (`build-9-final-restored.log`, EXIT=0), run -> EXIT=0.

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-2-feature-check-final.log 2>&1; echo EXIT=$?
```

```
feature-check kads-gui-1129-... (base 34b5e30a2, 3 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

Both changed product files are already registered in `tests/fork-sources.txt`
(`src/core/ControlCommandsMasteringRun.cpp`, `src/core/ControlCommandsMastering.cpp`) and the test
file too (`tests/src/gui/MasteringChoicesGuiTest.cpp`); no list file needed a new entry and none was
edited.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `git apply -R LOG/fix.patch` EXIT 0, rebuild EXIT 0, run EXIT 1 (`red-3-reverted-final.log`);
  the sibling alone reverted: run EXIT 1 (`red-4-sibling-reverted.log`). Restored: `git apply
  LOG/fix.patch` EXIT 0, rebuild EXIT 0, run EXIT 0 (`green-5-final-restored.log`), whole binary
  EXIT 0 with 6 passed (`green-6-final-binary.log`).
- **The test is deterministic.** No sleeps, no wall clock, no thread. It reads static strings: the
  text of the label the real form built (which must equal the registry's registered description)
  and the four descriptions of the mastering family. The only
  wait is `QTRY_VERIFY_WITH_TIMEOUT(... 3000)` for the dialog the menu action shows - a bounded wait
  on a widget that is shown synchronously in the same event loop, the same seam the two existing
  cases in this file use. No timestamps are injected because nothing time-dependent is asserted.
- **The fix is at the cause and complete.** Cause: the registered description (the text the form,
  the help window and the agent surface all read) was written for a code reader. Callers checked:
  `CommandForm::addHeader` (`src/gui/CommandForm.cpp:100-101`) reads it through
  `commandDescription`; `ContextHelp`/`HelpTasks` format the same string; the MCP bridge reads it
  from `control.commands_list`/the committed snapshot (ids only - `ControlCommandsSnapshot` passes,
  EXIT=0; the train regenerates the snapshot text, as its `chore(train-N): snapshot regenerated
  live` commits do). Siblings of the family: `mastering.run` (fixed),
  `mastering.list_candidates` (same class name, fixed), `mastering.get_state` and
  `mastering.sequence_list` (no class name; they cross-reference `mastering.run`, which is the
  documented style in this group and unchanged). The reply `note` fields still name verbs
  (`src/core/ControlCommandsMastering.cpp:183-198`, `src/core/ControlCommandsMasteringRun.cpp:391-399`);
  those are replies, not form prose - listed under Other findings rather than changed here.
- **Sibling commands (the eight ids in the command files this change touches), one by one.**

  | sibling | consistent? | evidence |
  | --- | --- | --- |
  | `mastering.run` | fixed | the about paragraph itself (`src/core/ControlCommandsMasteringRun.cpp:411-439`); asserted by the new test |
  | `mastering.list_candidates` | fixed | same engine class name removed (`src/core/ControlCommandsMastering.cpp:211-213`); asserted by the family loop in the new test (RED proven in `red-4-sibling-reverted.log`) |
  | `mastering.get_state` | not affected | description names its own reply keys and the verbs it reports on, no C++ name and no implementation prose; it is read by the same form and still reads as prose (`src/core/ControlCommandsMastering.cpp:238-247`) |
  | `mastering.sequence_list` | not affected | description is about the release and its songs (`src/core/ControlCommandsMasteringSequence.cpp:342-347`); no C++ name (the class name at `:30` is a source comment, `:73` is code) |
  | `mastering.song_add`, `mastering.song_set`, `mastering.song_move`, `mastering.song_remove` | not affected | their descriptions are already written for a person ("Add an audio file to the end of the mastering release ... One undo step."), `src/core/ControlCommandsMasteringSequence.cpp:348-360`; no class name, no new id |
- **No collateral damage.** No schema, handler or reply payload changed - string literals only, so
  old projects, saved data and every reply field load/parse exactly as before. No limit or check was
  added. `DevicePanelTest` (which pins "the form shows the registered description" for
  `sample.generate`) and `CommandFormTest` still pass in the family run.
- **Verdict evidence** (REAL, not already-fixed, not a false positive): the pre-fix text at
  `src/core/ControlCommandsMasteringRun.cpp:413`, `:420`, `:422` (diff hunk `@@ -408,34 +408,35 @@`)
  is what the form rendered through `src/gui/CommandForm.cpp:101`, and `DevicePanelTest.cpp:673`
  proves the form and the description are one text on this branch.
- **Realtime, undo, commands.** No audio-path function touched (both edits are `QStringLiteral`
  text in `register*Commands`); no undo step added or changed; no control command added or removed
  (`ControlCommandsSnapshot` EXIT=0), so the A16 record and the snapshot canary are unmoved.
- **Registration and gates.** All eight gate rows PASS, unpiped gate exit code 0
  (`gate-2-feature-check-final.log`); no gate, ratchet or baseline was edited.
- **This is not a `src/gui` change**, so no GUI-harness screenshot is claimed: the changed product
  files are `src/core/*`. The GUI path is still driven for real by the test -
  `lmms::test::menuAction(&menu, {"Auto-Master..."})` then `entry->trigger()`, which builds the
  real `CommandForm` from `runCommand` (`src/gui/CommandRun.cpp:130-133`).

## Other findings

- The `mastering.run` acknowledgement `note` (`src/core/ControlCommandsMasteringRun.cpp:391-399`)
  is shown verbatim in the form's Result pane after a run and still contains "Poll
  `mastering.get_state`" and the internal reference "(a blocking reply was DEFECT-D3, measured
  2026-09-24)". That is reply payload, not the about paragraph this finding names; changing it
  would change what the control surface returns, so it is reported, not fixed, here.
- `candidateSetNote()` (`src/core/ControlCommandsMastering.cpp:103-119`, served as
  `mastering.list_candidates`'s `note`) still says "(MasteringJob::defaultCandidates)". Same reason:
  reply payload, not a form paragraph.
- `MasteringSequenceTest` cannot run in this session: `~/.cache` is read-only
  (`env-1-cache-readonly.log`: `touch: cannot touch '/home/kruzzzzy/.cache/probe-file': Read-only
  file system`, EXIT=1), so `project.new_document` cannot write its template
  (`src/core/ControlCommandsDocuments.cpp:158-169`). It fails the same way with and without this
  change; see the family table above.
- `ControlCommandsSnapshot` compares command ids only (`tests/control-commands-snapshot.py`), so the
  committed `commands_snapshot.json` still carries the old `mastering.run` description text until
  the train recaptures it; nothing gates that text.

## Train 57 test repair

`tests/src/gui/MasteringChoicesGuiTest.cpp` is fork-registered in `tests/fork-sources.txt`.
The shared command-description formatter now turns registry code spans into GUI prose, so
comparing the label to the raw registry description was stale. The test compares it to the
shared display description and also requires no visible backticks; its existing prose and
choice assertions remain.

- `cmake -S . -B build`: passed (repair configure guard).
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny cmake --build build --target zene MasteringChoicesGuiTest -j12`: passed before and after the edit.
- From `build/tests`, `ctest -R '^MasteringChoicesGuiTest$' --output-on-failure`: before edit failed at the raw-description comparison (5 passed, 1 failed); after edit passed (1/1 CTest tests).
- `bash tests/no-upstream-regression-gate.sh`: passed.
- `bash tests/evidence-gate.sh`: passed; 14,480 files scanned, none refused.
