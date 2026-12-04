FIXED

# cluster gui-1204-session-a-mastering-run-t03 - Auto-Master exposes implementation and defect-tracking text

Verdict: **FIXED**. The product code is `src/core/ControlCommandsMasteringRun.cpp` (the run's registered
description, its acknowledgement and its busy refusal) and `src/gui/CommandMetadata.cpp` (the person's
reading of a reply). The regression is
`MasteringChoicesGuiTest::theAcknowledgementReadsAsProseNotAsMachinery` plus the strengthened
`MasteringChoicesGuiTest::autoMasterFormReadsAsProseNotAsApi`, with the wire half in
`tests/control-mastering-run-bound.py`.

## The defect, reproduced on this branch before any change

`(cd <worktree> && QT_QPA_PLATFORM=offscreen timeout 280 python3 <logs>/repro_ack_text.py build/zene)`
EXIT=0, `repro-1.log`. The script opens the shipped fixture in the real binary over the control socket,
issues `mastering.run`, and prints what the form and its acknowledgement are built from. It printed:

- the registered description (`CommandForm`'s about paragraph is `commandDescriptionInWords` of it,
  `src/gui/CommandForm.cpp:103`): `... ASYNCHRONOUS: the command starts the render ... REVERSIBLE: undo
  takes ...` - offending tokens `['ASYNCHRONOUS', 'REVERSIBLE']`;
- the ACK's `note`: `ACCEPTED, not finished: the render runs in a child process ... (a blocking reply was
  DEFECT-D3, measured 2026-09-24). Poll `mastering.get_state` ... no inverse has been recorded, so
  `control.undo` ...` - offending tokens `['child process', 'DEFECT', 'control surface',
  'mastering.get_state', 'inverse']`;
- the answer line the reply's `poll` field becomes: `Poll: mastering.get_state`.

So the finding is REAL, not already fixed and not a false positive: the pre-fix strings are the ones the
form shows, and the sweep's four items are all there.

## What changed

| file:line | before | after |
| --- | --- | --- |
| `src/core/ControlCommandsMasteringRun.cpp:299-301` | the busy refusal told the caller to "poll mastering.get_state until its `state` leaves \"running\"" | "a mastering run is already going: wait for the render that is running now to finish, then run it again" - the refusal a person reads in the form's error line, still the way forward (T13) |
| `src/core/ControlCommandsMasteringRun.cpp:392-397` | the ACK's note named the child process, the control surface, DEFECT-D3 and the date it was measured, two verb ids, `last_run`/`state`/`error`, and the recorded inverse | one sentence in a person's words that fits the notice whole: "ACCEPTED, not finished: nothing is written yet, so undo must wait for the run to finish. Project Tools > Mastering Report... shows the measurements when it finishes. Run id %1." |
| `src/core/ControlCommandsMasteringRun.cpp:419-429` | two specification headings, `ASYNCHRONOUS:` and `REVERSIBLE:`, over wire phrasing ("answers with `state: \"running\"` in milliseconds", "never waits for it") | the same two facts as sentences: the render starts at once and the answer comes back before it has finished; undo takes the files out and writes the revisions back, bounded, recorded at completion |
| `src/gui/CommandMetadata.cpp:555-559, 584` | `resultSummary` printed every reply key, so the ACK's `poll` route became a `Poll: mastering.get_state` line in the notice and the answer panel | `isReplyBookkeeping` keeps the route out of the person's answer; the note says where the result appears |

The wire is unchanged where it is a contract: `state`, `out_dir`, `genre`, `delivery_target`, `poll` and
`since_submit_seconds` are still the ACK's fields (`:381-388`, `resultSchema` at `:443-450`), the
`ACCEPTED` token the ACK's own suite asserts (`tests/control-mastering-run-bound.py:126-128`) is kept, and
`mastering.run` is still asynchronous - that shape is by design (AGENTS.md "Verified facts": `mastering.run`'s
async ack). Only what a person reads changed.

Why the note is short: the notice a change floats (`src/gui/CommandRun.cpp:120`) caps the whole text at
400 characters and each value at 200 (`src/gui/CommandRun.cpp:118`, `src/gui/CommandMetadata.cpp:532`), so
the sentence is written to fit the value cap whole - the first version of the fix was cut at "shows the
measurements w..." and the test below is what caught it.

## Cause, not symptom; siblings and callers checked

- **The two paths into the form's text.** The about paragraph reads `commandDescriptionInWords`
  (`src/gui/CommandForm.cpp:103`), the answer reads `resultSummary` (`src/gui/CommandForm.cpp:339` for the
  panel, `src/gui/CommandRun.cpp:120` for the notice). Both were checked; the notice is the path a
  successful Auto-Master run takes (the command mutates, so `keepsOpen()` is false and `accept()` floats
  the result), and the panel is what a run that keeps the form open shows. One formatter, both fixed.
- **The `poll` rule is this reply's alone.** `grep "insert(QStringLiteral(\"poll\")"` over `src/` finds
  exactly one producer, `src/core/ControlCommandsMasteringRun.cpp:387`, so `isReplyBookkeeping` changes no
  other command's answer. `resultSummary`'s other callers (`CommandForm::showAnswer`,
  `CommandRun::announce`, `CommandListDialog`) are unchanged in behaviour for every reply without a
  `poll`, and `CommandFormTest`, `OscServerMenuTest` and `MasteringReleaseGuiTest` pass
  (`test-16-green-final.log`, 4/4).
- **Siblings in the same description family.** `mastering.list_candidates`, `mastering.get_state`,
  `mastering.sequence_list` and the four `mastering.song_*` ids still publish their own descriptions;
  none of them uses the two specification headings this finding names, and the existing family loop still
  asserts they name no engine class. `mastering.get_state`'s own description still says ASYNCHRONOUS once,
  mid-sentence: it is the read verb's text shown in the help centre, not on the Auto-Master form, and it
  is reported under Other findings rather than changed here (scope).
- **No collateral damage.** No schema, handler, reply field, save format, limit or check changed - string
  literals and one presentation predicate. Old projects and saved data load exactly as before; the
  capture bound (64 MiB) and every refusal are untouched. `ControlMasteringChoices` (the genre/target
  choice path) and `ControlCommandsSnapshot` (the command-id canary) pass: `test-18-siblings.log`,
  EXIT=0.
- **Realtime, undo, commands.** No audio-path function touched: both edits are `QStringLiteral` text and a
  GUI predicate, on the registration and form paths, never on a process/render path - nothing new
  allocates, locks, waits or logs on the audio thread. No undo step added or changed (the ACK's A16
  record is untouched, `:391`). No control command added, removed or re-typed, so
  `ControlCommandsSnapshot` passes (above).

## Tests: RED, GREEN, and the proof the tests catch it (step 4b)

The regression is in the existing test file for the area (`tests/src/gui/MasteringChoicesGuiTest.cpp`) and
in the ACK's own suite (`tests/control-mastering-run-bound.py`). Both drive the product, not a copy:

- `autoMasterFormReadsAsProseNotAsApi` already opened Project Tools > Auto-Master... from the real menu;
  its `implementationMarkers` now also reject `ASYNCHRONOUS`, `REVERSIBLE`, `DEFECT`, `child process` and
  `control surface`;
- `theAcknowledgementReadsAsProseNotAsMachinery` builds a song, opens the same menu entry, sets `out_dir`,
  clicks **Run**, and reads the notice the run floats: the ACK is the handler's own, so the note and the
  `poll` field are the product's. The run's child is this test binary, which exits at once on the
  `master` argv (measured: `child-probe-1.log`, 0.11 s), and the test waits for the terminal state before
  the engine is destroyed - no sleep, no wall-clock assertion, `QTRY` only;
- `check_ack_words` (and the busy line) in `tests/control-mastering-run-bound.py` read the same words off
  the wire, so the note's prose is proved by the binary that ships.

The matrix this covers: normal (form paragraph, and the acknowledgement a successful run leaves),
failure (the busy refusal when a second run is asked for while one is in flight - the form's error line),
exhaustion (none: no limit added or touched; the 64 MiB capture bound is unchanged), reconfiguration
(genre/delivery_target still reach the run - `ControlMasteringChoices` passes), audio-thread (nothing on
it), platforms (no new API; `QLatin1String` compares only, so the Qt5/MSVC hosted builds are unaffected).

Step 4b, run with the FINAL code (the patch was regenerated after the formatter was refactored for the
complexity gate, and the re-applied product bytes were verified identical):

| command | EXIT | log |
| --- | --- | --- |
| `git diff -- src/core/ControlCommandsMasteringRun.cpp src/gui/CommandMetadata.cpp > <logs>/fix.patch && git apply -R <logs>/fix.patch` | 0 | `revert-apply-2.log` |
| `cmake --build build --target zene MasteringChoicesGuiTest -j4` | 0 | `build-12-red-final.log` |
| `(cd build/tests && ctest -R '^MasteringChoicesGuiTest$' --output-on-failure)` | **8** | `test-14-red-final.log` |
| `(cd build/tests && ctest -R '^ControlMasteringRunBound$' -V)` | **8** | `test-15-python-red-final.log` |
| `git apply <logs>/fix.patch` | 0 | `reapply-apply-2.log` |
| `diff -u <logs>/fix.patch <(git diff -- src/core/ControlCommandsMasteringRun.cpp src/gui/CommandMetadata.cpp)` | 0 | `product-diff-compare.log` |
| `cmake --build build --target zene MasteringChoicesGuiTest -j4` | 0 | `build-13-green-final.log` |
| `(cd build/tests && ctest -R 'MasteringChoicesGuiTest\|MasteringReleaseGuiTest\|CommandFormTest\|OscServerMenuTest' --output-on-failure)` | 0 | `test-16-green-final.log` (4/4 passed) |
| `(cd build/tests && ctest -R '^ControlMasteringRunBound$' -V)` | 0 | `test-17-python-green-final.log` (17 checks) |

Without the product change the two failures are exactly the finding:

```
FAIL!  : MasteringChoicesGuiTest::autoMasterFormReadsAsProseNotAsApi() 'markers.isEmpty()' returned FALSE.
         (the Auto-Master form shows implementation or control API prose: ASYNCHRONOUS, REVERSIBLE)
FAIL!  : MasteringChoicesGuiTest::theAcknowledgementReadsAsProseNotAsMachinery()
         'answer.contains(QStringLiteral("Mastering Report"))' returned FALSE.
```

and the wire suite reports three failed checks: "the ACK's note reads as prose, without a defect or
implementation reference", "the ACK's note says where the run's result appears", "the busy refusal tells
the person to wait, without naming a verb". With the change: the same three checks `ok`, `PASS: 17
checks`, and the GUI family 4/4.

An earlier RED run (`test-2-red.log`, EXIT=8) is kept too: it is the same two failures against the
unmodified product before the note's length was fitted to the notice's cap.

## GUI evidence (this change touches `src/gui`)

- **GUI harness.** `(cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene
  <logs>/gui)` EXIT=0, `gui-harness-1.log`: "PASS: shell control-surface driver (every check held)", with
  the three `window.screenshot` views in `<logs>/gui/`.
- **The changed entry point, driven and rendered.** The socket's `window.screenshot` grabs
  `mainWindow()` or `QApplication::activeWindow()` (`src/gui/ControlCommandsShell.cpp`), and neither a
  `CommandForm` nor a `TextFloat` notice is either, so the test that drives the real menu entry renders
  them itself (`QWidget::grab()`), the seam `gui-1129-session-a-effect-hosting-mode-t04` and
  `cluster-2252` use. Both images are from the GREEN run `test-16-green-final.log`:

| file | size | sha256 | what it shows |
| --- | --- | --- | --- |
| `<logs>/mastering-ack-form.png` | 94811 B | `dd21be8526c3344d8551577414c29a2fa4f3aa60826a928e6c098ad54565af3a` | Project Tools > Auto-Master... opened by the real menu action, filled, before Run: the about paragraph in prose, no ASYNCHRONOUS/REVERSIBLE heading, `Out dir` field and its help |
| `<logs>/mastering-ack-notice.png` | 29857 B | `df7651888693840c02be8bc5e4e448b400b1ebaa7f7d4e7fd5e953e73004b2f6` | the notice the same form floats after Run: "Note: ACCEPTED, not finished: nothing is written yet, so undo must wait for the run to finish. Project Tools > Mastering Report... shows the measurements when it finishes. Run id ...", the run's out dir and state - no defect reference, no process, no `Poll:` line |

Both values are `sha256sum`'s own output for the files in the log folder (`mastering-ack-form.png`,
`mastering-ack-notice.png`, 2026-12-04 01:35); the manifest carries the same two.

Both were opened and read before being named here: the notice is the state the finding describes (the
form was run), and the paragraph is the text the finding quotes.

## Gates and registration

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - unpiped EXIT=0,
`gate-2-feature-check-final.log`; `gate-1-feature-check.log` is the same gate before the formatter was
refactored and is where the complexity item failed first:

```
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

No gate, ratchet or baseline was edited. Both product files are already fork-registered
(`tests/fork-sources.txt`: `src/core/ControlCommandsMasteringRun.cpp`, `src/gui/CommandMetadata.cpp`), so
no registration line was added; both test files are registered too. No new file was created in the tree.

## Other findings

- `src/core/ControlCommandsMastering.cpp:239` (`mastering.get_state`'s description) still says "mastering.run
  is ASYNCHRONOUS ..." and `src/core/ControlReversibilityTableMastering.cpp:105` still has an
  "ASYNCHRONOUS REPLY" paragraph with `DEFECT-D3`. Those are the read verb's own help text and the undo
  record's mechanism (agent-facing `control.reversibility`), not the Auto-Master form this finding names;
  changing them is a separate wording job.
- The notice's `Delivery target:`/`Genre:` lines print empty for an out_dir-only run, and
  `Since submit (s): 0 s` is a raw zero on a person's screen (T16, not T03). Left alone: neither is
  implementation or defect-tracking text.
- The committed `commands_snapshot.json` still carries the pre-fix description text until the train
  recaptures it; `ControlCommandsSnapshot` compares ids only (it passes), so nothing gates the text.

## Self-check

Answers to `submit_check.py`'s ASK items, each with the artifact that shows it.

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `revert-apply-2.log` EXIT=0 (`git apply -R <logs>/fix.patch`), then `build-12-red-final.log` EXIT=0,
  `test-14-red-final.log` **EXIT=8** (`MasteringChoicesGuiTest`: the paragraph shows ASYNCHRONOUS,
  REVERSIBLE; the acknowledgement has no "Mastering Report"), `test-15-python-red-final.log` **EXIT=8**
  (three failed wire checks). Restored by `reapply-apply-2.log` EXIT=0, product bytes verified equal to
  the patch (`product-diff-compare.log` EXIT=0), `build-13-green-final.log` EXIT=0,
  `test-16-green-final.log` EXIT=0 (4/4), `test-17-python-green-final.log` EXIT=0 (17 checks, the three
  new ones `ok`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses).** No sleep and no clock comparison anywhere in the new GUI test: it waits with
  `QTRY_VERIFY_WITH_TIMEOUT` on widget/reply state, `MASTERING_ACK_PROOF_PNG` is the only environment seam
  (it only writes the two PNGs), and the asynchronous child is the test binary itself, which exits at once
  on the `master` argv (`child-probe-1.log`, 0.11 s), with the test then waiting for the terminal run
  state (`control::masteringRunState()`) instead of sleeping. The wire half is the suite's existing
  bounded polling (`tests/control-mastering-run-bound.py`), unchanged.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and
  stays consistent.** The two person-facing paths (`CommandForm.cpp:339`, `CommandRun.cpp:120`) both read
  `resultSummary`, which is where the `Poll:` line was produced; the description path is
  `commandDescriptionInWords` (`CommandForm.cpp:103`). Both product strings and the busy refusal are
  fixed; the wire fields are untouched (`:381-388`, `resultSchema` `:443-450`) and the `ACCEPTED` token is
  kept for `tests/control-mastering-run-bound.py:126-128`. `poll` has one producer in `src/` (this ACK),
  so the formatter rule reaches no other reply; `ControlMasteringChoices` and `ControlCommandsSnapshot`
  pass (`test-18-siblings.log` EXIT=0); the rest of the mastering description family is unchanged and
  still asserted by the existing family loop. `mastering.get_state`'s own ASYNCHRONOUS sentence is
  reported under Other findings as out of this finding's scope.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers that legitimately exceed it.** No save/load code, schema, handler,
  reply field, limit or check was touched - the diff is string literals plus one presentation predicate
  (see the four hunks in `<logs>/fix.patch`, 91 lines). The 64 MiB capture bound and every refusal are
  byte-for-byte unchanged; `file-length` and `complexity` gates report "no new item in your files", and
  the 4-test GUI family plus the two mastering suites pass unchanged.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** Not applicable: the verdict is FIXED, and `repro-1.log` (EXIT=0) shows the pre-fix text the
  sweep reported coming out of `build/zene` itself.
- **Sibling commands in the command files you changed** - each one, and why it is consistent or is not
  affected:

  | sibling | consistent? | evidence |
  | --- | --- | --- |
  | `mastering.run` | fixed | the form's paragraph (`src/core/ControlCommandsMasteringRun.cpp:419-437`), its ACK note (`:392-397`) and its busy refusal (`:299-301`); asserted by the new GUI test and `check_ack_words` |
  | `mastering.get_state` | unchanged, and not on this finding's screen | `src/core/ControlCommandsMastering.cpp:238-247` is the read verb's own help text (help centre and palette; the Mastering Status entry runs it with no form). It names no defect, no class and no process handle, but it does say "mastering.run is ASYNCHRONOUS" and "the child's own reason" once - the same wording class as this finding, on another screen, so it is reported under Other findings and not changed here (scope) |
  | `mastering.list_candidates` | not affected | `src/core/ControlCommandsMastering.cpp:208-217`: the candidate set, its targets and the published `genre`/`delivery_target` lists; no defect reference, no process, no engine class |
  | `mastering.sequence_list` | not affected | `src/core/ControlCommandsMasteringSequence.cpp:342-347`: release order, the fields a song carries and the document type, ending "Read-only." |
  | `mastering.song_add`, `mastering.song_set`, `mastering.song_move`, `mastering.song_remove` | not affected | `src/core/ControlCommandsMasteringSequence.cpp:348-360`: one sentence each of what changes, what is kept, and "One undo step."; no machinery and no defect text |


