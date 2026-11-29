FALSE-POSITIVE

# cluster gui-1129-session-import-a-dawproject-file-deflate-34b5e30a245f — "structurally damaged DAWproject XML can be accepted without a refusal"

## Verdict

FALSE-POSITIVE, on two independent grounds, both measured this session on this worktree:

1. **The sweep's own damaged fixture is refused.** The fixture is not "a well-formed document with a
   damaged structure": `gui.py:172-176` builds `damaged-project-xml.dawproject` by cutting `project.xml`
   to `data[:len(data) // 2]`, which is a *truncated*, not-well-formed XML document. Driven
   end-to-end through the real `build/zene`, `dawproject.import` and `dawproject.read` both answer
   `invalid_args / "the document could not be parsed: Premature end of document."` and the session is
   untouched (6 tracks before, 6 after).
2. **The missing dialog is by design, not a missing check.** The sweep drives an *agent instance*
   (`--control-socket`), where `isAgentInstance()` is set before the GUI exists
   (`src/core/main.cpp:1311-1315`) and `isUnattendedRun()` is therefore true
   (`include/UnattendedRun.h:40-51`): a refusal is `qWarning`-logged instead of raised as a modal
   (`src/gui/TrackRenderMenu.cpp:62-64`, `:224-225`). The sweep recorded exactly that symptom with its
   own heuristic B02 "no feedback after an action", which is the documented behaviour of an agent
   instance, not a parser that accepted the file.

The line the finding names, `src/core/DawProjectRead.cpp:324`, is the *last* line of
`parseDocument()` (`return state.error.isEmpty();`). Its caller checks the XML parser's own error
immediately afterwards, `src/core/DawProjectRead.cpp:350-358`, and refuses. That check has been in
the feature since it landed (`git log -S "reader.hasError()"` → `e3801baf67`, 2026-09-15), i.e. before
the sweep ran (2026-11-29), so there was never a window in which a truncated `project.xml` was
accepted.

## The fixture recipe, exactly as the sweep made it

```python
# /home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/gui.py:172-176
with zipfile.ZipFile(dp) as src, zipfile.ZipFile(dp.with_name("damaged-project-xml.dawproject"), "w",
                                                 zipfile.ZIP_DEFLATED) as out:
    for info in src.infolist():
        data = src.read(info.filename)
        out.writestr(info.filename, data[:len(data) // 2] if info.filename == "project.xml" else data)
```

`dp` is `dawproject.export` of the instance's own session (`gui.py:163-166`), i.e. an XML document
whose last bytes are `</Project>`. Half of it is always inside the open document element, so the
result can never be well-formed XML.

## Evidence 1 — the exact fixture is refused, end to end

Log: `logs/probe-fixture-1.log` (sha256 `4bb889d90a47668d2b56fd84ca82b91c50c8065717b3a3105181833ec670b161`).
Every `logs/` path below is
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-import-a-dawproject-file-deflate-34b5e30a245f.r1/logs/`.
It is produced by `logs/probe-fixture.py`, which starts the real `build/zene` over `--control-socket`,
exports the session as `empty-session.dawproject`, and builds `deflate-session.dawproject` and
`damaged-project-xml.dawproject` with the same three lines of `zipfile` the sweep uses:

```
project.xml: 2825 bytes exported, 1412 bytes in the damaged container
damaged tail: b'e="Pattern 0"><Mute value="false" id="id12" name="Mute"/></C'
-> dawproject.import {"path": ".../deflate-session.dawproject"}
<- {"id": 5, "ok": true, "result": {"deflated_entry_count": 2, "deviation_count": 0, ...}}
-> dawproject.import {"path": ".../damaged-project-xml.dawproject"}
<- {"error": {"kind": "invalid_args", "message": "the document could not be parsed: Premature end of document."}, "id": 6, "ok": false}
-> dawproject.read {"path": ".../damaged-project-xml.dawproject"}
<- {"error": {"kind": "invalid_args", "message": "the document could not be parsed: Premature end of document."}, "id": 7, "ok": false}

VERDICT DATA
  clean import ok            = True
  damaged import ok          = False
  damaged import kind/message= 'invalid_args' / 'the document could not be parsed: Premature end of document.'
  damaged read ok            = False
  damaged read kind/message  = 'invalid_args' / 'the document could not be parsed: Premature end of document.'
  tracks in the session now  = 6 ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track', 'Bass', 'Lead']
  instance alive             = True
```

The clean DEFLATE import reads both entries (`deflated_entry_count: 2`) with no deviation — the first
half of the sweep's expectation ("the project imports and tracks appear") holds. The damaged one is
refused and nothing is written.

## Evidence 2 — where the refusal is (the line the finding read, and the check it missed)

```
  323   // nesting past MaxNesting) fails the read: the walks are void and only leave state.error.
  324   return state.error.isEmpty();          <- the line the finding names
  325  }
...
  350   if (reader.hasError())                 <- the check 26 lines later, in the same function's caller
  351   {
  352       if (error)
  353       {
  354           *error = QStringLiteral("the document could not be parsed: %1")
  355               .arg(reader.errorString());
  356       }
  357       return false;
  358   }
```

- `src/core/DawProjectRead.cpp:324` — `parseDocument()`'s walk result.
- `src/core/DawProjectRead.cpp:350-358` — `dawProjectModelFromXml()` refuses on any XML error, which is
  what a truncated document is. Measured with the same Qt the build uses (PySide6, `logs/probe-xml.log`,
  sha256 `7a7c5e38a370cdfdb7a857ac1cab3ba899b7939aea46d3a54fcb782be54fae35`):

  ```
  full document:
    bytes=1154 starts=19 atEnd=True hasError=False error=Error.NoError msg=''
  truncated at half (the sweep fixture recipe):
    bytes=577 starts=9 atEnd=True hasError=True error=Error.PrematureEndOfDocumentError msg='Premature end of document.'
  ```

- `src/core/ControlCommandsDawProject.cpp:97-105` — `unreadable()` turns that into the typed
  `invalid_args` reply and appends every container deviation, which is the "message listing the
  problems" the control asks for.

## Evidence 3 — why the sweep saw no dialog (by design, and its own B02 record says so)

- `tests/control_socket_harness.py:257-259` — every sweep instance is started as
  `zene --config … --control-socket …`.
- `src/core/main.cpp:1311-1315` — `--control-socket` calls `lmms::setAgentInstance(true)` "before the
  GUI or the engine exists: from here on no modal dialog may be opened".
- `include/UnattendedRun.h:40-51` — `isUnattendedRun()` is "True when nobody can answer a dialog in
  this process: it was started with `--control-socket`" (task #625, SPEC A13).
- `src/gui/TrackRenderMenu.cpp:62-64` — `runBusy()`: `if (isUnattendedRun()) { qWarning("%s refused:
  %s", …); } else { QMessageBox::warning(…); }`.
- `src/gui/TrackRenderMenu.cpp:224-225` — `importDawProject()`'s deviation notice: same branch.
- The sweep's own record of the same click (`chunk-05/triage-pending.jsonl`,
  `flip|b-dawproject-import-deflate-report|B02`) reads: "The file dialog closed, but no visible
  success, refusal, or error report appeared in the arrangement or another window." That is one
  heuristic ("no feedback after an action", severity "ugly"), scored on an instance whose documented
  contract is *no modal dialogs*; a human-run instance takes the `QMessageBox` branch above.

## What is NOT true, and what would be true

The finding's root cause — "the parser … does not validate the rest of the document's structure" —
describes a real property of this reader (it is a tolerant reader, and its header says so:
`src/core/DawProjectRead.cpp:1-45`), but not this file. For a *well-formed* document the reader still
accepts shapes the schema would refuse; the sweep's fixture is not one of them (it does not parse).
The one case I could construct where a well-formed document loses content silently is recorded under
"Other findings" below, unfixed and out of this finding's scope.

## Other findings (not fixed here)

1. **A single corrupt byte in a known element name silently drops a whole subtree.** With `<Structure>`
   misspelt `<Structur>`, `dawproject.read` answers `ok=true, track_count=0, deviation_count=0`
   (`logs/probe-damage-1.log`, sha256
   `ef02d1b8bc1e368ececd46e4b8d2a321f1ea1565f2029304e15b02fc31ac2b79`):
   ```
   == b-renamed-structure
      ok=True track_count=0 note_count=0 deviation_count=0
      deviations=[]
   ```
   The same probe shows the two documents that must stay accepted: `a-minimal` (only `<Project>` +
   `<Application>`, which `tests/src/core/DawProjectInterchangeRoundTripTest.cpp:1046`
   `aDocumentWithoutTheRequiredApplicationIsRefused` asserts reads) and `c-no-arrangement` (a
   `<Structure>` with a track and no `<Arrangement>`) both read `ok=True`. Refusing unknown elements
   would break that documented tolerance, so this wants its own finding and its own design decision,
   not a patch in this lane.
2. **UX, not the parser.** In an agent-driven instance a refusal is only a `qWarning` on the log, so a
   sweep looking at screenshots cannot see it. A status-bar line next to the dialog would be visible in
   both modes. The sweep's B02 covers this; it is a UX change, not this bug.

## Commands and exit codes (all run this session, from the worktree)

| what | command | exit |
|---|---|---|
| fixture behaviour, real binary | `cd logs && QT_QPA_PLATFORM=offscreen python3 probe-fixture.py > probe-fixture-1.log 2>&1; echo EXIT=$?` | 0 |
| Qt XML behaviour on truncation | `cd logs && QT_QPA_PLATFORM=offscreen python3 probe-xml.py > probe-xml.log 2>&1; echo EXIT=$?` | 0 |
| well-formed damaged documents | `cd logs && QT_QPA_PLATFORM=offscreen python3 probe-damage.py > probe-damage-1.log 2>&1; echo EXIT=$?` | 0 |
| build the area's two suites | `cmake --build build --target DawProjectDeflateImportTest DawProjectInterchangeRoundTripTest -j4 > logs/build-tests-1.log 2>&1; echo EXIT=$?` | 0 |
| run them | `cd build/tests && ctest -R '^DawProject' --output-on-failure > logs/test-dawproject-1.log 2>&1; echo EXIT=$?` | 0 (2/2 passed) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` | 0 |
| completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-import-a-dawproject-file-deflate-34b5e30a245f > logs/submit-check-1.log 2>&1; echo EXIT=$?` | 0 |

`submit_check.py` (`logs/submit-check-1.log`):

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-gui-1129-session-import-a-dawproject-file-deflate-34b5e30a245f.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

No FAIL item, and each ASK item is answered below.

`ctest` output (`logs/test-dawproject-1.log`, sha256
`a1fe607129634b9502ae3d68ecb72646b3558794b6f36b79a9a2b986a6811193`):

```
1/2 Test #438: DawProjectInterchangeRoundTripTest ...   Passed    1.54 sec
2/2 Test #439: DawProjectDeflateImportTest ..........   Passed    0.98 sec

100% tests passed out of 2
EXIT=0
```

`feature_check.py` (`logs/gates-1.log`, sha256
`5d915c4e9744d6ab2b36425105bd2364d910a14a34cf26bfe7a86fde7e6eba39`):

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
EXIT=0
```

No product file changed: `git diff --stat` against `34b5e30a245f` shows only this report.

## Self-check

**ASK 1 — "the regression test FAILS with your product change reverted and PASSES with it".**
Not applicable: the verdict is FALSE-POSITIVE and no product code changed, so there is no red/green
cycle to run. What stands in its place is a measurement of the behaviour the finding claims: the
sweep's exact fixture is refused (Evidence 1, EXIT 0) and the two suites that own this code path pass
unmodified (EXIT 0 above). `submit_check.py` accepts a claim-only closure for exactly this case.

**ASK 2 — "the test is deterministic".**
The probes use fixed bytes and a real socket round trip; no sleeps, no wall-clock comparisons. The
ctest suites are the existing deterministic ones (they build containers byte by byte in
`DawProjectDeflateImportTest.cpp`).

**ASK 3 — "the fix is at the cause and complete: every caller and sibling checked".**
No fix was made. The call chain was walked instead, and each link refuses or reports: the reader
(`DawProjectRead.cpp:350-358`), the container reader (`DawProjectRead.cpp:494-542` `readDawProject` →
`local.error = refusal` at `:535`), the command layer (`ControlCommandsDawProject.cpp:97-105` `unreadable()`,
used by both `dawproject.read` and `dawproject.import`), and the GUI (`TrackRenderMenu.cpp:62-64`,
`:218-226`). The sibling command `dawproject.read` was driven too, not only `dawproject.import`
(Evidence 1 shows both replies).

**ASK 4 — "no collateral damage".**
No file under `src/`, `include/` or `plugins/` changed, so old projects load exactly as before; the
area's suites were rebuilt from this tree and pass.

**ASK 5 — "if your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it".**
`src/core/DawProjectRead.cpp:350-358` (the XML error refusal, present since `e3801baf67`, 2026-09-15)
and the agent-instance contract `include/UnattendedRun.h:40-51` with `src/core/main.cpp:1311-1315` and
`src/gui/TrackRenderMenu.cpp:62-64`. Evidence 1 is the same claim measured end to end.

**ASK 6 — "the fix is deterministic / no audio-thread, undo or command changes".**
Nothing runs on the audio thread, nothing new is registered as a command, and undo is untouched: the
diff is one Markdown file.

**Sibling commands.** The command files were not changed, so there is no sibling set to reconcile;
`dawproject.read` and `dawproject.import` were both exercised anyway (Evidence 1).
