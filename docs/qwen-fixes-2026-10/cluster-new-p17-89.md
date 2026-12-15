FIXED

# new-p17-89 — recovery project names are inserted into rich text without escaping

## Verdict: REAL

The "Project recovery" box is built as HTML and its project name was interpolated
raw, so a file name holding `<`, `>` or `&` was interpreted as markup by the
rich-text engine instead of being shown.

Evidence on the unfixed code (`34b5e30a24`, the commit this branch started from):

- `src/core/main.cpp:1737-1742` built `recoveredProject` as
  `tr("Project it belongs to: %1").arg(recoveryDecision.projectLabel)` — no escaping.
- `src/core/main.cpp:1767-1768` then appended it with
  `+ QStringLiteral("<p style=\"margin-left:6\">%1</p>").arg(recoveredProject)` to a
  string that starts with `"<html>"` (`src/core/main.cpp:1745`).
- The label is a file name: `ProjectRecovery.cpp:328` sets
  `decision.projectLabel = QFileInfo(recovery.sourceProject).fileName()`, and a POSIX
  file name may contain `<`, `>` and `&`.
- Qt's contract: `QMessageBox::text` is interpreted as plain or rich text according to
  `textFormat` (default `Qt::AutoText`) — https://doc.qt.io/qt-6/qmessagebox.html#text-prop
  — and this text is unambiguously rich text because it opens with `<html>`.
  `QString::toHtmlEscaped()` is the documented way to make a plain string safe in it —
  https://doc.qt.io/qt-6/qstring.html#toHtmlEscaped

Observed, not inferred: the new test on the unescaped code renders
`<p style="margin-left:6">Project it belongs to: Rock & Roll <live>.mmp</p>`
(the raw tag survives into the dialog's rich text) — `test-1-red.log`, EXIT=8 below.

## The fix

One insertion point, and it is now the only one.

- `src/core/main.cpp:1736-1740, 1767-1773` — the dialog's project paragraph comes from
  `ProjectRecovery::recoveryProjectParagraph(...)`; `main.cpp` keeps the static HTML,
  the buttons and every sentence exactly as before.
- `include/ProjectRecovery.h:190-207` — declares `recoveryProjectParagraph(projectLabel,
  belongsToFormat, unsavedText)`: a pure string function, the same markup
  (`<p style="margin-left:6">…</p>`), the two sentences passed in because the GUI
  translates them.
- `src/core/ProjectRecovery.cpp:388-398` — the label is escaped before it is substituted:
  `belongsToFormat.arg(projectLabel.toHtmlEscaped())` (`:396`).

Why at the cause: the escape happens where the plain file name becomes the dialog's
rich text, and nowhere earlier. `RecoveryDecision::projectLabel` keeps its plain-text
contract (the existing tests still assert `d.projectLabel == "Track.mmp"`), and the
decision's `detail` strings (`src/core/ProjectRecovery.cpp:331-380`), which quote the
label for **stderr**, stay unescaped because they are plain text — escaping them would
print `&amp;` to a log.

Callers and siblings checked: `projectLabel` reaches a UI only here
(`ProjectRecovery.cpp:328`, the four `detail` `.arg()` uses, `main.cpp:1768`); the other
five values in the box are translated literals, not data. No command, model, save
format or engine code is touched.

## Test matrix

| path | case | test |
| --- | --- | --- |
| normal | an ordinary name is shown unchanged | `anOrdinaryProjectNameIsShownUnchanged` |
| failure (the bug) | `<` and `&` in a name reach the user as the name | `aProjectNameIsShownAsItsNameAndNotAsMarkup` |
| empty/unknown | a project with no name says so | `anUntitledProjectIsSaidToHaveNoName` |
| data-not-format | a name that looks like a placeholder stays literal | `aProjectNameThatLooksLikeAPlaceholderStaysLiteral` |
| exhaustion | n/a: a pure string function, no resource, buffer or limit | — |
| reconfiguration | n/a: no config/environment read; both sentences are parameters | — |
| audio thread | none: the paragraph is built once at start-up, on the GUI thread, before `app->exec()`; nothing per-period | — |
| platforms | `QString::toHtmlEscaped()` (Qt 5.0+), `QStringLiteral`, `QMessageBox` rich text: Qt 5.15 / Qt 6 / MSVC all fine, no Qt-6-only API | — |
| undo | n/a: no command, no undo step added | — |

Prerequisites confirmed before editing: `tests/src/core/ProjectRecoveryTest.cpp` is a
registered fork test (`tests/all-sources.txt`), built as the `ProjectRecoveryTest`
target from `tests/CMakeLists.txt`, linking `lmmsobjs` (which compiles
`src/core/ProjectRecovery.cpp`); `include/ProjectRecovery.h` and
`src/core/ProjectRecovery.cpp` are in `tests/fork-sources.txt`, and the inherited
`src/core/main.cpp` is in `tests/upstream-modifications.txt` (an entry for this change
is added there).

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-89.r1/logs`.

| step | command | exit | log |
| --- | --- | --- | --- |
| RED (extraction in place, label still unescaped) | `cd <wt> && cmake --build build --target zene ProjectRecoveryTest -j4` | 0 | `build-1-red.log` |
| **RED** | `cd <wt>/build/tests && ctest -R '^ProjectRecoveryTest$' --output-on-failure` | **8** | `test-1-red.log` |
| GREEN | `cd <wt> && cmake --build build --target zene ProjectRecoveryTest -j4` | 0 | `build-2-green.log` |
| **GREEN** | `cd <wt>/build/tests && ctest -R '^ProjectRecoveryTest$' --output-on-failure` | **0** | `test-2-green.log` |
| the four new cases | `cd <wt>/build/tests && ./ProjectRecoveryTest -v1` | 0 | `test-3-verbose-new-cases.log` (40 passed, 0 failed, 0 skipped) |
| family build | `cd <wt> && cmake --build build --target DataFileContainerRecoveryTest RevisionTimelineTest RecordingRecoveryMenuTest AudioAlsaResumeRecoveryTest ControlRecordingRecovery -j4` | 2 | `build-3-family.log` — `No rule to make target 'ControlRecordingRecovery'`: it is a ctest script test, not a target; the four CMake targets named before it were built |
| **family** | `cd <wt>/build/tests && ctest -R '^(DataFileContainerRecoveryTest\|ProjectRecoveryTest\|RevisionTimelineTest\|RecordingRecoveryMenuTest\|AudioAlsaResumeRecoveryTest\|ControlRecordingRecovery)$' --output-on-failure` | **0** | `test-4-family.log`, 6/6 passed |
| 4b patch | `git diff -- src/core/main.cpp include/ProjectRecovery.h src/core/ProjectRecovery.cpp > <log>/fix.patch` | 0 | `fix.patch` (the escaping hunk only) |
| 4b revert | `git apply -R <log>/fix.patch` | 0 | |
| 4b rebuild | `cmake --build build --target ProjectRecoveryTest -j4` | 0 | `build-4-reverted.log` |
| **4b RED** | `ctest -R '^ProjectRecoveryTest$' --output-on-failure` | **8** | `test-5-reverted-red.log` |
| 4b restore | `git apply <log>/fix.patch` | 0 | |
| 4b rebuild | `cmake --build build --target zene ProjectRecoveryTest -j4` | 0 | `build-5-restored.log` |
| **4b GREEN** | `ctest -R '^ProjectRecoveryTest$' --output-on-failure` | **0** | `test-6-restored-green.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | **0** | `feature-check-1.log` |

The failing assertion, from `test-1-red.log` and `test-5-reverted-red.log` (identical):

```
FAIL!  : ProjectRecoveryTest::aProjectNameIsShownAsItsNameAndNotAsMarkup()
 'shown.contains(QStringLiteral("Rock &amp; Roll &lt;live&gt;.mmp"))' returned FALSE.
 (<p style="margin-left:6">Project it belongs to: Rock & Roll <live>.mmp</p>)
```

Gate table (`feature-check-1.log`, unpiped EXIT=0):

```
feature-check kads-new-p17-89 (base 34b5e30a2, 6 changed files; ...)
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

## Note on the shape of the change

The code change is two commits on purpose. The first moves the paragraph out of
`main()` (identical markup, identical sentences, still unescaped) and adds the
regression test; on that commit the test fails exactly as quoted above. The second is
the fix — the escaped label — and it turns that test green. Keeping the extraction
committed is what makes step 4b a real assertion failure (`test-5-reverted-red.log`,
EXIT=8) rather than a compile error: the reverted patch removes the escape, not the
function. The commits after those two only touch this report.

## Self-check

Completion check (`submit_check.py <worktree> new-p17-89`, `submit-check-2.log`, unpiped EXIT=0):

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p17-89.md
  PASS  tests added or changed - tests/src/core/ProjectRecoveryTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Reverted: rebuild EXIT=0 (`build-4-reverted.log`) then
  `ctest -R '^ProjectRecoveryTest$'` **EXIT=8** (`test-5-reverted-red.log`), assertion
  failure quoted above. Restored: rebuild EXIT=0 (`build-5-restored.log`) then the same
  ctest **EXIT=0** (`test-6-restored-green.log`). Before the fix was written at all, the
  same test also failed (EXIT=8, `test-1-red.log`), so the test was red before it was
  green and not the other way round.
- **The test is deterministic.** `recoveryProjectParagraph` is a pure string function:
  no clock, no file, no thread, no sleep, no environment. The labels it is given are
  injected literals (`Rock & Roll <live>.mmp`, `%1.mmp`, `Track.mmp`), and the two
  sentences are injected too, so a translation cannot change the result. Repeated runs
  gave identical output (40 passed, 0 failed, 0 skipped in
  `test-3-verbose-new-cases.log`; the same 40 in `test-2-green.log`).
- **The fix is at the cause and complete.** There is one insertion point and the test
  covers it; `main.cpp` no longer interpolates the label at all
  (`src/core/main.cpp:1767-1773`). The plain-text `detail` strings keep the label
  unescaped on purpose (stderr, `ProjectRecovery.cpp:331-380`), and
  `RecoveryDecision::projectLabel` keeps its plain-text contract — the pre-existing
  assertions `QCOMPARE(d.projectLabel, QString("Track.mmp"))` are untouched and pass.
  The unattended start-up path, which prints the recovery *file path* to stderr, is
  plain text and unchanged.
- **No collateral damage.** The paragraph's markup (`<p style="margin-left:6">`), the
  two sentences, the buttons, the icons and the default/escape buttons are byte-for-byte
  what they were; only the label gains HTML entities. No save format, sidecar, decision
  or limit changed, so old projects and recovery files load exactly as before. The
  whole `ProjectRecoveryTest` file passes (QtTest totals in
  `test-3-verbose-new-cases.log`: 40 passed, 0 failed, 0 skipped, the 4 new cases
  included), and the 6-test recovery family passes 6/6 (`test-4-family.log`). `zene`
  builds and links (`build-2-green.log`, `build-5-restored.log`).
- **Verdict evidence.** REAL, cited above by `file:line` on the unfixed commit and by
  the failing assertion the bug produces, plus Qt's `QMessageBox::text` /
  `QString::toHtmlEscaped` contract.

Limitation, stated rather than hidden: the `QMessageBox` itself is modal inside `main()`
before `app->exec()`, so no widget test drives it; what is tested is the exact string
the dialog is given, and `main.cpp` contains no other use of the label. No test was
skipped, disabled or weakened.

## Other findings

- None in the code I touched. While reading the start-up path I noticed that the
  "Project recovery" box is constructed and executed inline in `main()`, which is why
  its text had no test; that is a structure note, not a defect, and only the paragraph
  string was moved (the box itself is unchanged).
