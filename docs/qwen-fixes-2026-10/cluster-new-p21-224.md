FIXED

# cluster new-p21-224

Finding: `LivecodePanel::undo only reloads hook/budget when restored source differs`
(`src/gui/LivecodePanel.cpp:318`, historical line). After `control.undo`, the panel re-reads the
definition with `livecode.get_source`, but it applied the re-read hook and budget only inside
`if (text != source())`. An undo that restores the same source TEXT under a different hook or
budget therefore left the panel's Hook combo and Budget spin box showing the replaced definition
while the clock held the restored one.

Verdict: **REAL**. Fixed at `src/gui/LivecodePanel.cpp:318` and `:322-323`, with a regression test
that fails on the old code and passes on the new one.

## Evidence in the code (before the change, base `e7d694fc0`)

`git show HEAD:src/gui/LivecodePanel.cpp` lines 312-325:

```
314: 		const ControlResult read = run("livecode.get_source", {{QStringLiteral("id"), loaded}});
315: 		if (read.ok)
316: 		{
317: 			const QString text = read.result.value(QStringLiteral("source")).toString();
318: 			if (text != source())
319: 			{
320: 				m_source->setPlainText(text);
321: 				setHook(read.result.value(QStringLiteral("hook")).toString());
322: 				m_budget->setValue(read.result.value(QStringLiteral("budget")).toInt());
323: 			}
324: 		}
```

The hook and the budget are part of the definition the panel is supposed to follow, not part of
the editor text:

- `include/LivecodePanel.h:92-93` - "One control.undo; when the loaded id still has a schedule, its
  definition is reloaded".
- `src/core/ControlCommandsLivecode.cpp:56-64` (`scheduleInverse`) - the recorded inverse of a
  replacement carries `source`, `hook` **and** `budget`.
- `src/core/ControlReversibilityTableLivecode.cpp:62-70` - the `livecode.schedule` row: "the
  recorded inverse is livecode.schedule with the previous definition ... writes the previous
  source, hook and budget back".
- `tests/src/gui/LivecodePanelTest.cpp:24-31` (the file's own contract) - "one Undo after a
  replacement restores the previous script's text, hook and budget".

The scenario is reachable: `livecodeSchedule` snapshots the previous definition and records a
reversible transaction whenever an id is replaced, even if the new source text is identical
(`src/core/ControlCommandsLivecode.cpp:167-208`; `replacing` is decided by
`ScriptClock::instance().scheduleState(id)` being non-empty, not by a text comparison).

Why it is not one of the "by design" items: the hook/budget write is already there and intended,
just nested under the wrong condition, so the controls contradict the clock. The panel's own
sibling `loadSource()` (`src/gui/LivecodePanel.cpp:285-300`) applies source, hook and budget
unconditionally; `refresh()` and `schedule()` do not write hook/budget; `undo()` is the only
path that re-reads a definition after a command.

## The fix

`src/gui/LivecodePanel.cpp:317-324` (current numbering): only the editor text stays inside the
`text != source()` guard (a needless `setPlainText` would reset the cursor and the editor's own
undo buffer), while the re-read hook and budget are applied on every successful read:

```cpp
const QString text = read.result.value(QStringLiteral("source")).toString();
if (text != source()) { m_source->setPlainText(text); }
setHook(read.result.value(QStringLiteral("hook")).toString());
m_budget->setValue(read.result.value(QStringLiteral("budget")).toInt());
```

One `control.undo` per click is unchanged; no control command was added and no reversibility row
was touched.

## Regression test

`tests/src/gui/LivecodePanelTest.cpp:360-412`,
`LivecodePanelTest::anUndoOfTheSameSourceStillRestoresHookAndBudget` (registered already in
`tests/CMakeLists.txt:1612`, ctest #588):

1. Schedule `lc-panel-same-source` with source `zene.log():info('same text')\n`, hook `beat`,
   budget 9000 - through the panel's Schedule button.
2. Replace it in place through the same button with the SAME text, hook `bar`, budget 0. Asserts
   the clock holds the replacement (`source` unchanged, `hook` bar, `budget` 0).
3. Click the panel's own Undo button (`LivecodePanel::undo`, found by its `controlCommand`
   property, `QTest::mouseClick`).
4. Asserts the clock is restored to `beat`/9000 AND the panel's `livecode_hook` combo and
   `livecode_budget` spin box show `beat`/9000, with the editor text unchanged.

Determinism: no sleeps, timers or wall-clock reads. The test schedules twice and undoes once in
the same process, so the top of the undo stack is its own second schedule; the values are
literals and the undo is the recorded inverse command (Snapshot class), not a journal replay.
The screenshot is written only when a proof run names `ZENE_LIVECODE_SHOT_DIR`; the assertions do
not depend on it.

RED output (`logs/test-2-red.log`, EXIT=8):
`'hookShown == QStringLiteral("beat")' returned FALSE. (the panel shows hook 'bar', the clock holds 'beat')`.

## Commands and EXIT codes (copied from the logs in `new-p21-224.r1/logs`)

| Step | Command | Log | EXIT |
|---|---|---|---|
| baseline build | `cmake --build build --target LivecodePanelTest -j4` | `build-1.log` | 0 |
| baseline test | `cd build/tests && ctest -R '^LivecodePanelTest$' --output-on-failure` | `test-1.log` | 0 (1/1) |
| build RED test | `cmake --build build --target LivecodePanelTest -j4` | `build-2.log` | 0 |
| RED, test only | `cd build/tests && ctest -R '^LivecodePanelTest$' --output-on-failure` | `test-2-red.log` | **8** (10 passed, 1 failed) |
| build with fix | `cmake --build build --target zene LivecodePanelTest -j4` | `build-3.log` | 0 |
| GREEN, ctest | `cd build/tests && ZENE_LIVECODE_SHOT_DIR=<logs>/shots ctest -R '^LivecodePanelTest$' --output-on-failure` | `test-3-green.log` | 0 (1/1) |
| GREEN, panel binary (screenshots) | `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_LIVECODE_SHOT_DIR=<logs>/shots ./LivecodePanelTest` | `test-4-panel-direct.log` | 0 (11 passed) |
| rebuild after before/after capture | `cmake --build build --target LivecodePanelTest -j4` | `build-4.log` | 0 |
| GREEN, panel binary again | `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_LIVECODE_SHOT_DIR=<logs>/shots ./LivecodePanelTest` | `test-5-green-direct.log` | 0 (11 passed, both `window.screenshot` QINFO lines) |
| 4b write patch | `git diff -- src/gui/LivecodePanel.cpp > <logs>/fix.patch` | - | 0 (`DIFF_EXIT=0`) |
| 4b reverse | `git apply -R <logs>/fix.patch` | - | 0 (`REVERSE_EXIT=0`) |
| 4b rebuild reversed | `cmake --build build --target LivecodePanelTest -j4` | `build-5-red-reversed.log` | 0 (`BUILD_EXIT=0`) |
| 4b RED run | `cd build/tests && ctest -R '^LivecodePanelTest$' --output-on-failure` | `test-6-red-reversed.log` | **8** (`TEST_EXIT=8`, 10 passed 1 failed) |
| 4b re-apply | `git apply <logs>/fix.patch` | - | 0 (`APPLY_EXIT=0`) |
| 4b rebuild fixed | `cmake --build build --target LivecodePanelTest -j4` | `build-6-green-reapplied.log` | 0 (`BUILD_EXIT=0`) |
| 4b GREEN run | `cd build/tests && ctest -R '^LivecodePanelTest$' --output-on-failure` | `test-7-green-reapplied.log` | 0 (`TEST_EXIT=0`, 1/1) |
| family build | `cmake --build build --target zene LivecodePanelTest -j4` | `build-7-family.log` | 0 (`BUILD_EXIT=0`) |
| family tests | `cd build/tests && ctest -R Livecode --output-on-failure` | `test-8-family.log` | 0 (`TEST_EXIT=0`, 2/2: `LivecodePanelTest`, `ControlLivecodeCommands`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 |

The gate table is `RESULT: PASS` with every row PASS (`fork-sources`, `all-sources-reproduce`,
`no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`,
`file-length`; the last two report "no new item in your files").

## GUI harness (this change is under src/gui)

Changed entry point: the panel's Undo button, `LivecodePanel::undo`
(`src/gui/LivecodePanel.cpp:303`), wired at `src/gui/LivecodePanel.cpp:163`
(`connect(undoButton, &QPushButton::clicked, this, [this] { undo(); })`).

Driver: `LivecodePanelTest`, run directly from `build/tests` with
`ZENE_LIVECODE_SHOT_DIR=<logs>/shots` (EXIT=0, `test-5-green-direct.log`) and through ctest
(EXIT=0, `test-3-green.log` / `test-7-green-reapplied.log`). It clicks the real
`QPushButton` found by its `controlCommand` property; it does not call `undo()` or
`control.undo` itself. The capture is the product's own control command
`window.screenshot {path, window: "active"}`; the test only accepts it when the returned
width/height equal the panel's size (760x620), and the QINFO line names that command, not the
`grab()` fallback:

`QINFO : ... window.screenshot of the live-code panel: ".../shots/livecode-before-undo.png"`
`QINFO : ... window.screenshot of the live-code panel: ".../shots/livecode-undo-same-source.png"`

| Image | sha256 | What it shows |
|---|---|---|
| `<logs>/shots/livecode-before-undo.png` | `25d8a9a277c0f6b35ca2504b4d127f3ad7165ee27ab2187eb81dfad5bd64c80b` | after the same-text replacement, before the Undo click: Hook "Every bar", Budget "inherit the engine's" (0), clock row `lc-panel-...` hook bar / budget 0 |
| `<logs>/shots/livecode-undo-same-source.png` | `1a9669b2a6a56d52035efc12b79cec232d7ea62a07fb4b7c0b7ffccbc014b56e` | after the Undo click: Hook "Every beat", Budget 9000, clock row hook beat / budget 9000 - the controls moved with the restored definition |

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
With `git apply -R fix.patch` applied to `src/gui/LivecodePanel.cpp` only, rebuilt and run:
`test-6-red-reversed.log`, EXIT=8 (`Totals: 10 passed, 1 failed`; the failing case is
`anUndoOfTheSameSourceStillRestoresHookAndBudget`). Re-applied with `git apply fix.patch`,
rebuilt and run: `test-7-green-reapplied.log`, EXIT=0. The earlier RED run before the fix
(`test-2-red.log`) also exited 8 with the same assertion; the baseline before the test existed
(`test-1.log`) exited 0.

**ASK: The test is deterministic: no wall-clock timing, sleeps or races.**
No sleeps, no `QTest::qWait`, no timers and no transport position are involved. The test injects
literal definitions through the panel's Schedule button and undoes once; the undo stack top is
its own second `livecode.schedule` transaction, and `livecode.get_source` is a direct read of the
clock's stored definition on the GUI thread. The 500 ms poll timer only calls `refresh()` and is
not needed by any assertion.

**ASK: The fix is at the cause and complete; every caller and sibling checked.**
`undo()` is called only by the panel's Undo button (`src/gui/LivecodePanel.cpp:163`).
Siblings that write the same three controls: `loadSource()` (`:286-298`) already applies source,
hook and budget unconditionally, so it stays consistent; `schedule()` (`:243`) only reads them;
`refresh()` (`:363`) never writes them. The header `include/LivecodePanel.h` is unchanged, so only
`LivecodePanelTest` (ctest #588) and the `zene` binary needed rebuilding; both were rebuilt
(`build-3.log`, `build-7-family.log`, EXIT=0) and both are green.

**ASK: No collateral damage.**
Nothing in this change touches project files, save/load, the Song, transport or recording state;
it only assigns the panel's Hook combo and Budget spin box from the definition it just re-read.
No limit or check was added, so no other caller can be rejected. The behaviour outside the
reported case is unchanged: the editor text is still only set when it differs, the status line,
the one-step undo and the command surface are untouched (no `ControlCommands*` change, so the
`ControlCommandsSnapshot` canary is unmoved).

**ASK: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it.**
Not applicable: the verdict is FIXED, and the pre-fix code is quoted above
(`git show HEAD:src/gui/LivecodePanel.cpp` lines 318-323).

**Realtime, undo and commands.** The touched file is a `QDialog` on the GUI thread; no
process/render code, no audio-path allocation, lock, wait, signal or I/O was added. One click is
still exactly one `control.undo`; no control command or reversibility row was added or changed.

## Other findings

- `include/LivecodePanel.h:105` declares `void fillSlots();` with no definition and no caller
  anywhere in the tree (one grep hit, the declaration). Unrelated to this finding; not changed.
- The panel's Undo button is not drivable over the control socket (there is no widget-click verb
  in the command surface), which is why this GUI entry point is proven by the Qt test that clicks
  the real button and captures with `window.screenshot`, rather than by a socket-only driver.
