FALSE-POSITIVE

# Cluster new-p23-193 — the note editor's scale label is not what `describe()` reports

Finding (Luna patrol, BUG 2): `src/gui/noteeditor/NoteEditorToolbar.cpp:251` was said to update
`scaleButton`'s text but not `m_scaleLabel`, "kept for describe()", so setting a scale would leave the
label empty or stale and `describe()`/the socket would report no scale. The lines have moved: the label is
created at `:315-316` and the button's update lambda is `:317-323`.

## Verdict: FALSE-POSITIVE

| What the finding claims | What the code does | Where |
|---|---|---|
| `m_scaleLabel` is "kept for describe()" | `m_scaleLabel` occurs exactly three times in the tree: created, hidden, declared. No code reads it, none sets its text, and `describe()` never touches it | `src/gui/noteeditor/NoteEditorToolbar.cpp:315-316`, `include/NoteEditor.h:271` |
| `describe()` reports no scale (or stale text) | `describe()` reports the editor state, not a widget: `{QStringLiteral("scale"), m_state.scaleName}` | `src/gui/noteeditor/NoteEditor.cpp:496` |
| the socket reports it through the label | `window.get_state`'s `note_editor` object is `noteEditorState()`, which returns `editor->describe()` | `src/gui/ControlCommandsNoteEditor.cpp:172-176` |
| the reported name goes stale when a scale is set | `readScale()` copies `scale.get_state` into `m_state.scaleName`; it runs from every scale menu action, at editor open, and when the scale context changes | `src/gui/noteeditor/NoteEditorToolbar.cpp:446-447`, called at `:407`, `src/gui/noteeditor/NoteEditor.cpp:222` and `:145-149` (`followScale`) |
| the user-visible scale text goes stale | the visible control is the button, and the lambda the finding points at updates it (the label is hidden and in no layout) | `src/gui/noteeditor/NoteEditorToolbar.cpp:317-323`, `:315-316` |

So the finding names a real leftover — a hidden `QLabel` nothing reads — but the behaviour it predicts
(`describe()`/the socket reporting no scale, or a stale visible scale) does not exist: the state that is
reported and the control that is shown are both driven by `m_state.scaleName`, which `readScale()` fills.

## Runtime check

A temporary probe in `tests/src/gui/NoteEditorTest.cpp` (added, built, run, then removed with
`git checkout -- tests/src/gui/NoteEditorTest.cpp`) set the scale through the registered command the toolbar
menu runs (`scale.root_set` C, `scale.set` Major), re-read it as the editor does on open (`setClip`), and
printed what `describe()` reports next to the scale control's text. Log `test-2-probe.log`:

```
QDEBUG : NoteEditorTest::probeScaleReport() PROBE describe.scale: "C Major" | control text: "C Major" | control visible: true
PASS   : NoteEditorTest::probeScaleReport()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 1665ms
```

The socket object the finding says is empty carries `"scale": "C Major"`, and the control the user sees shows
the same name. The probe was scratch evidence, not a deliverable test, and no product file changed.

## Why there is no regression test

No product change was made, so there is nothing for a test to fail against. The fix the finding proposes
(`m_scaleLabel->setText(text)` in that lambda) would only write into a hidden widget that no code reads: it
changes no state, no visible control and no socket reply, so any test of it would pass before and after the
edit — the "a test that passes without the fix is a wrong test" case the procedure rejects.

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-193.r1/logs`)

| Command | Log | EXIT |
|---|---|---|
| `cmake --build build --target NoteEditorTest -j4` | `build-1.log` | 0 |
| `ctest -R "^NoteEditorTest$" --output-on-failure` (run in `build/tests`) | `test-1.log` (1/1 Passed, 2.35 s) | 0 |
| `cmake --build build --target NoteEditorTest -j4` (with the temporary probe) | `build-2.log` | 0 |
| `cd build/tests && QT_QPA_PLATFORM=offscreen ./NoteEditorTest probeScaleReport` | `test-2-probe.log` | 0 |
| `git checkout -- tests/src/gui/NoteEditorTest.cpp && git status --porcelain` (probe removed; no output) | — | 0 |
| `cmake --build build --target NoteEditorTest -j4` (with the probe removed: the tree this report is committed with) | `build-3.log` | 0 |
| `ctest -R "^NoteEditorTest$" --output-on-failure` (run in `build/tests`, same tree) | `test-3.log` (1/1 Passed, 1.26 s) | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` (`RESULT: PASS`) | 0 |

The gate table, unpiped:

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

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Not
   applicable: the verdict is FALSE-POSITIVE and no product file changed, so there is no fix to revert. The
   evidence is the code references above and the probe run (`test-2-probe.log`, EXIT=0) showing that the
   behaviour the finding predicts does not happen. The probe was removed; the tree carries only this report.
2. **The test is deterministic.** The probe used no waits, timers or wall clock: it called the registered
   commands synchronously, then read `describe()` and the control's text. It is not kept, because a test that
   passes without a product change proves nothing.
3. **The fix is at the cause and complete: every caller and sibling checked.** There is no fix. The callers of
   the state the finding worries about were checked and are consistent: `m_state.scaleName` is written only in
   `readScale()` (`NoteEditorToolbar.cpp:446-447`) and read only by `describe()` (`NoteEditor.cpp:496`) and by
   the button lambda (`NoteEditorToolbar.cpp:317-323`); the socket path `noteEditorState()` forwards to
   `describe()` (`ControlCommandsNoteEditor.cpp:172-176`). `m_scaleLabel` has no caller at all.
4. **No collateral damage.** No file outside this report changed, so old projects, saved data, limits and
   behaviour outside the finding are bit-for-bit as before. `git status` is clean after the commit.
5. **Verdict evidence (file:line).** `src/gui/noteeditor/NoteEditor.cpp:496`, `src/gui/ControlCommandsNoteEditor.cpp:172-176`,
   `src/gui/noteeditor/NoteEditorToolbar.cpp:315-323` and `:446-447`, `include/NoteEditor.h:271`, plus the probe
   output in `test-2-probe.log`. Realtime, undo and control commands are untouched: the diff is one Markdown
   file, with no command ids added (the ControlCommandsSnapshot canary does not move).

## Other findings

- `m_scaleLabel` is dead code with a misleading comment ("kept for describe(); the button shows the same
  text"): `include/NoteEditor.h:271`, `src/gui/noteeditor/NoteEditorToolbar.cpp:315-316`. It is hidden, is in
  no layout and is read by nothing. Left untouched here: removing it is a `src/gui` + header refactor with no
  behaviour change, and this job changes only the reported behaviour. It belongs in a cleanup job that also
  rebuilds the targets including `include/NoteEditor.h`.
