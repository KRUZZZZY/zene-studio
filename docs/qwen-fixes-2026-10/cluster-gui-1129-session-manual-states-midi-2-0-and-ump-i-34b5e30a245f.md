FIXED

# cluster gui-1129-session-manual-states-midi-2-0-and-ump-i-34b5e30a245f — the MIDI input support document was plain text in the manual

## Verdict: REAL, fixed at the cause

Before the fix, `data/manual/index.html:998` read:

    <p><b>MIDI 2.0 and UMP input.</b> MIDI 2.0 / Universal MIDI Packet (UMP) input is not yet supported, and no date is set for it. Today's input is MIDI 1; see docs/MIDI-INPUT-SUPPORT.md for the platform boundary.</p>

The document path is bare text: no `<a>` element, so the manual renders no link and there is nothing to open. The
finding's observation ("shown as plain text docs/MIDI-INPUT-SUPPORT.md rather than a visible link") matches this line
exactly.

The intended pattern is the manual's own: the other repository document it points at is an anchor whose text names the
document and whose `href` is the file on the repository's `main` branch —
`data/manual/index.html:1114`:

    <a href="https://github.com/KRUZZZZY/zene-studio/blob/main/docs/ACCESSIBILITY-TEST-MATRIX.md">tested workflow matrix</a>

That link works because the help centre loads the manual into a `QTextBrowser` that opens external links:
`src/gui/HelpCenter.cpp:124` (`m_manual->setOpenExternalLinks(true)`) and `:126` (`m_manual->setSource(...)`).

## Fix

One line, `data/manual/index.html:998`: the path is now the same kind of anchor as the sibling above, with the same
repository and branch:

    ... Today's input is MIDI 1; see <a href="https://github.com/KRUZZZZY/zene-studio/blob/main/docs/MIDI-INPUT-SUPPORT.md">docs/MIDI-INPUT-SUPPORT.md</a> for the platform boundary.</p>

The anchor text still contains the literal `docs/MIDI-INPUT-SUPPORT.md`, so the manual check that requires that path
(`tests/midi-input-support-doc-check.py`, check (k), `MANUAL_PHRASES`) keeps passing; `MidiInputSupportDoc` did pass
(`test-4-family.log`).

No source code, no control command, no undo step and no audio-thread path is touched: the change is in a data file.

## Caller and sibling check

| What | Where | Why it stays consistent |
| --- | --- | --- |
| The only renderer of the manual | `src/gui/HelpCenter.cpp:124-126` | `setOpenExternalLinks(true)` + `setSource(local file)`: an absolute `https` anchor is opened like the existing ones; a relative `docs/...` path would have resolved under `data/manual/`, which is why the absolute repository URL is used, as at `:1114` and `:1115` |
| The sibling document link | `data/manual/index.html:1114` | same repository, branch and `blob` form; the new link copies it exactly |
| Other references to the document | `tests/midi-input-support-doc-check.py:81` (literal phrase), `docs/MIDI-INPUT-SUPPORT.md` itself | the phrase check is text-based and still satisfied; the document is unchanged |
| Tests that read the manual | `HelpAccessTest`, `RevisionsDocsTest`, `SampleEditorDocsTest`, `ShortcutsPageTest`, `MidiInputSupportDoc` | all pass (`test-4-family.log`, 5/5) |

## Regression test

`tests/src/gui/HelpAccessTest.cpp:272` `theMidiInputSupportDocumentIsALink()`. It loads the shipped manual through
`QTextDocument` (the rich-text engine the help centre's `QTextBrowser` uses), finds the block that holds
"MIDI 2.0 and UMP input.", and requires the `docs/MIDI-INPUT-SUPPORT.md` text to carry an anchor whose
`anchorHref()` is `https://github.com/KRUZZZZY/zene-studio/blob/main/docs/MIDI-INPUT-SUPPORT.md`
(`QVERIFY2` at `:294`). It also requires `../../docs/MIDI-INPUT-SUPPORT.md` to exist, so the link cannot be dead.

Test matrix:

- Normal path: paragraph found, path text is an anchor, href is the document URL, the document exists.
- Failure path: anchor missing or pointing elsewhere -> `linkSeen` false, which is the assertion that failed before
  the fix and after the reverse-applied patch.
- Exhaustion / reconfiguration: not applicable. The manual is a static HTML file read once by the test; there is no
  limit, buffer or configuration path in the change.
- Audio thread: nothing added on any realtime path (data file only).
- Platforms: data-only plus a Qt-only test already registered with `QT_QPA_PLATFORM=offscreen`
  (`tests/CMakeLists.txt:4370`); no platform-specific API.

Determinism: no wall-clock timing, sleeps or races. The test reads a fixed file through the existing
`ConfigManager::inst()->dataDir()` seam and a fixed repository path; `QTextDocument::setHtml` parses synchronously.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-manual-states-midi-2-0-and-ump-i-34b5e30a245f.r1/logs`.

| Step | Command (from the worktree unless stated) | Log | EXIT |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target HelpAccessTest -j4` | `build-1.log` | 0 |
| RED run | `cd build/tests && ctest -R HelpAccessTest --output-on-failure` | `test-1-red.log` | 8 (`FAIL! ... theMidiInputSupportDocumentIsALink ... 'linkSeen' returned FALSE`) |
| GREEN build | `cmake --build build --target HelpAccessTest -j4` | `build-2.log` | 0 |
| GREEN run | `cd build/tests && ctest -R HelpAccessTest --output-on-failure` | `test-2-green.log` | 0 (1/1 passed) |
| Family build | `cmake --build build --target SampleEditorDocsTest RevisionsDocsTest ShortcutsPageTest -j4` | `build-3.log` | 0 |
| Family run | `cd build/tests && ctest -R "HelpAccessTest\|MidiInputSupportDoc\|RevisionsDocsTest\|SampleEditorDocsTest\|ShortcutsPageTest" --output-on-failure` | `test-4-family.log` | 0 (5/5 passed) |
| 4b patch | `git diff -- data/manual/index.html > <logs>/fix.patch` | `fix.patch` (13 lines) | 0 |
| 4b revert | `git apply -R <logs>/fix.patch` | — | 0 |
| 4b rebuild | `cmake --build build --target HelpAccessTest -j4` | `build-4.log` | 0 |
| 4b test | `cd build/tests && ctest -R HelpAccessTest --output-on-failure` | `test-5-red-proof.log` | 8 (same assertion fails) |
| 4b reapply | `git apply <logs>/fix.patch` | — | 0 |
| 4b rebuild | `cmake --build build --target HelpAccessTest -j4` | `build-5.log` | 0 |
| 4b test | `cd build/tests && ctest -R HelpAccessTest --output-on-failure` | `test-6-green-proof.log` | 0 (1/1 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 (`RESULT: PASS`, every line PASS) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-manual-states-midi-2-0-and-ump-i-34b5e30a245f` | `submit-check-2.log` | see `## Self-check` |

An intermediate family run (`test-3-family.log`) reported three "Not Run" tests because their executables were not in
this build tree; they were built (`build-3.log`, EXIT=0) and the rerun (`test-4-family.log`) passed 5/5. Those were
missing binaries, not failures.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted with
  `git apply -R fix.patch` (EXIT=0), rebuilt (`build-4.log`, EXIT=0), ran (`test-5-red-proof.log`, EXIT=8,
  `'linkSeen' returned FALSE`); reapplied with `git apply fix.patch` (EXIT=0), rebuilt (`build-5.log`, EXIT=0), ran
  (`test-6-green-proof.log`, EXIT=0). The first RED run before any product change is `test-1-red.log` (EXIT=8).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It parses a static file with
  `QTextDocument::setHtml` through the existing `ConfigManager::dataDir()` seam and checks anchor formats and an
  exact href; there is no timing, no event loop wait, no thread and no injection needed.
- **The fix is at the cause and complete: every caller and sibling checked.** The manual has exactly one other
  repository-document link (`data/manual/index.html:1114`); the new link uses the same repository/branch/blob form.
  The only renderer (`HelpCenter`, `src/gui/HelpCenter.cpp:124-126`) opens external links, which is what the anchor
  now is (`MidiInputSupportDoc`, `HelpAccessTest`, `RevisionsDocsTest`, `SampleEditorDocsTest` and
  `ShortcutsPageTest` all pass, `test-4-family.log`).
- **No collateral damage.** No project, save, session or preset data is read or written by this change: it is a
  string in the shipped manual. No limit or check was added. The manual's text-based check
  (`tests/midi-input-support-doc-check.py` (k)) still finds `docs/MIDI-INPUT-SUPPORT.md` inside the anchor text and
  `MidiInputSupportDoc` passed. The manual's other tests pass unchanged.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is REAL, and the pre-fix line above is the
  code that shows the defect.

## Other findings

- `docs/qwen-fixes-2026-10/cluster-Q050-356.md` and `docs/050-features/Q050-356.md` say the manual paragraph "links"
  `docs/MIDI-INPUT-SUPPORT.md`; it did not until this fix. Those are historical records and were left untouched.
- `tests/src/gui/HelpAccessTest.cpp:46` and `:48` both `#include <QTabWidget>` (pre-existing duplicate, harmless);
  left untouched to keep the diff to the bug.
- This change is not under `src/gui`, so no GUI harness run or screenshot applies; the touched test is a Qt test
  already registered under `QT_QPA_PLATFORM=offscreen`.
