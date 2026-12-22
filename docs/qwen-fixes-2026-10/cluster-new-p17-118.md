FIXED

# new-p17-118 — Clearing the clip leaves the shell selection pointing at the old clip

Verdict: **FIXED** (REAL, verified in code and by a failing-then-passing regression test).

## Evidence (code read this session)

- `src/gui/noteeditor/NoteEditor.cpp:206-222` (pre-fix): `NoteEditor::setClip` updated the
  singleton shell only inside `if (clip != nullptr)` (`ShellSelection::instance()->setClip(clip)`
  with the comment "The clip being edited is the clip the Inspector and the Device panel follow");
  the null path fell through to `refresh()`/`clipChanged()` without touching `ShellSelection`.
- `src/gui/shell/ShellSelection.cpp:139-147`: `setClip(nullptr)` is already defined to mean
  "no clip, keep track, clear channel, emit changed()" (`m_clip = clip; m_channel.clear();`
  track only set `if (clip != nullptr)`; early-out at :141 when already null). The fix reuses it.
- `src/gui/shell/InspectorSections.cpp:159-160,200-206,234-252`: the Inspector rebuilds from
  `ShellSelection::instance()->clip()` and places a clip section only when that clip is non-null —
  so a stale shell clip is exactly what kept the Inspector following the cleared clip.
- Siblings checked (all keep their current behaviour under the fix):
  - `NoteEditor.cpp:106` constructor calls `setClip(nullptr)` with no previous clip — the
    ownership guard makes this a no-op for the shell (regression below).
  - `src/gui/shell/ShellSelection.cpp:176` (arranger clip press) and
    `src/gui/ControlCommandsSelection.cpp:75` (`window.select`) can move the shell to another
    clip B while the editor holds A — clearing the editor must not clear B (regression below).
  - Non-null production callers push unchanged: `src/gui/clips/MidiClipView.cpp:158`,
    `src/gui/ControlCommandsNoteEditor.cpp:64`, `src/gui/noteeditor/NoteCanvasInput.cpp:172`.
  - `NoteEditor::onClipDestroyed` (`NoteEditor.cpp:244-251`) is not the bug path: deletion is
    already handled by ShellSelection's destroyed watcher (`ShellSelection.cpp:108-112`).
  - `src/gui/SampleSelectionView.cpp` `setClip(SampleClip*)` never touches ShellSelection: not a
    sibling, untouched. No control command was added or changed.

## Fix

`src/gui/noteeditor/NoteEditor.cpp:208,223-231`: capture `previousClip = m_state.clip.data()`
before it is overwritten, and on the null path call `ShellSelection::instance()->setClip(nullptr)`
only when `previousClip != nullptr && ShellSelection::instance()->clip() == previousClip`
(the ownership guard). GUI-thread interface state only (`include/ShellSelection.h:41-43`
"Interface state, not project state"); nothing on the audio thread, no undo step, no saved-data
change.

## Regression tests

- `tests/src/gui/NoteEditorTest.cpp` — `clearingTheEditorClearsTheShellClipItSet` (shell clip
  cleared, track kept), `clearingTheEditorKeepsAnotherOwnersShellClip` (shell moved to clip B,
  clearing editor holding A keeps B), `constructingAnEditorKeepsAnotherOwnersShellClip`
  (fresh editor's constructor `setClip(nullptr)` at `NoteEditor.cpp:106` keeps B).
- GUI capture harness `tests/src/gui/NoteEditorShellClearCaptureTest.cpp` (registered in
  `tests/CMakeLists.txt`, `tests/all-sources.txt`, ledger entries in
  `tests/upstream-modifications.txt`): real `GuiApplication` + MainWindow + Inspector; a named
  clip `ShellClearClip` is opened via `window.note_editor_set`, then the editor itself is
  cleared with `setClip(nullptr)`. `window.select` state in its `manifest.json`: before
  `clip=clip-4`, inspector sections `["track","clip"]`; after `clip=""`, sections `["track"]`,
  track unchanged (`trk-3`). Screenshots taken with the product's `window.screenshot`:
  before shows Inspector CLIP section "Name ShellClearClip" and editor header `ShellClearClip`;
  after shows track-only Inspector and editor header "No clip" (inspected this session).
  - `captures-fixed/fixed-window-before.png` sha256 `9197740e0215d2034a833ec7de0449e7c2600d75ac18c825cea6f038f3d67631`
  - `captures-fixed/fixed-window-after.png` sha256 `c42e9f236c6b7cc06a67caf009fa4c5e57f065ee12f22067e871316265d94f2a`
  - `captures-fixed/fixed-editor-before.png` sha256 `6dc63d8a9f9cbcc3b203d60baaf54fc4d1d486f0b90980e3a4a6c2b475bff4a5`
  - `captures-fixed/fixed-editor-after.png` sha256 `bcd8e478c80dd0da969b201ef06dd34533a2fb57521a0ec6fdf242db632da33a`

## Commands and EXIT codes (logs in the run's logs folder)

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `cmake --build build --target NoteEditorTest -j4 > logs/build-1-red.log 2>&1` | 0 |
| RED test | `ctest -R '^NoteEditorTest$' --output-on-failure > logs/test-1-red.log 2>&1` (from `build/tests`) | 8 — `FAIL! clearingTheEditorClearsTheShellClipItSet` (1 failed, guard cases passed) |
| GREEN build | `cmake --build build --target NoteEditorTest -j4 > logs/build-2-green.log 2>&1` | 0 |
| GREEN test | `ctest -R '^NoteEditorTest$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 |
| Family build | `cmake --build build --target DevicePanelTest NoteEditorStepInputTest -j4 > logs/build-3-family.log 2>&1` | 0 |
| Family test | `ctest -R '^(NoteEditorTest\|DevicePanelTest\|NoteEditorStepInputTest)$' --output-on-failure > logs/test-3-family.log 2>&1` | 0 |
| zene build | `cmake --build build --target zene -j4 > logs/build-4-zene.log 2>&1` | 0 |
| 4b reverse | `git diff -- src/gui/noteeditor/NoteEditor.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b rebuild (reverted) | `cmake --build build --target NoteEditorTest -j4 > logs/build-5-reversed.log 2>&1` | 0 |
| 4b test (reverted) | `ctest -R '^NoteEditorTest$' --output-on-failure > logs/test-4b-red.log 2>&1` | 8 — same `FAIL!` on `clearingTheEditorClearsTheShellClipItSet` |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b rebuild (restored) | `cmake --build build --target NoteEditorTest zene -j4 > logs/build-6-restored.log 2>&1` | 0 |
| 4b test (restored) | `ctest -R '^NoteEditorTest$' --output-on-failure > logs/test-4b-green.log 2>&1` | 0 |
| Capture build | `cmake --build build --target NoteEditorShellClearCaptureTest -j4` (`build-7-capture.log` 2 before regen, `build-8-regen-check.log`/`NoteEditorTest` 0 regenerated, `build-9-capture2.log` 2 QVERIFY-in-non-void helper — fixed, `build-10-capture3.log` 0) | 0 (final) |
| Capture run (fixed) | `QT_QPA_PLATFORM=offscreen QWEN_CAPTURE_DIR=logs/captures-fixed QWEN_CAPTURE_VARIANT=fixed ./NoteEditorShellClearCaptureTest > logs/test-5-capture-fixed.log 2>&1` (from `build/tests`) | 0 |
| Capture ctest | `ctest -R '^NoteEditorShellClearCaptureTest$' --output-on-failure > logs/test-6-capture-ctest.log 2>&1` | 0 |
| Family2 | `ctest -R '^(NoteEditorTest\|DevicePanelTest\|NoteEditorStepInputTest\|NoteEditorShellClearCaptureTest\|NoteEditorLaneChooserCaptureTest)$' ... > logs/test-7-family2.log` | 8 — only `NoteEditorLaneChooserCaptureTest` Not Run (binary not built in this lane) |
| LaneChooser build | `cmake --build build --target NoteEditorLaneChooserCaptureTest -j4 > logs/build-11-lanechooser.log 2>&1` | 0 |
| Family3 | same ctest `> logs/test-8-family3.log 2>&1` | 0 (5/5 passed) |
| Gates 1 | `python3 .../feature_check.py <worktree> > logs/gates-1.log 2>&1` | 1 — `fork-sources`/`all-sources-reproduce` FAIL: recipe derives from tracked files, new test file not yet staged (see `build/feature-check/all-sources-reproduce.log`) |
| Stage | `git add src/gui/noteeditor/NoteEditor.cpp tests/src/gui/NoteEditorTest.cpp tests/src/gui/NoteEditorShellClearCaptureTest.cpp tests/CMakeLists.txt tests/all-sources.txt tests/upstream-modifications.txt` | 0 |
| Gates 2 | `python3 .../feature_check.py <worktree> > logs/gates-2.log 2>&1` | 0 — all 8 PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

Note: an early `ctest --test-dir build/tests` attempt (exit 97, bunny-guard) and a direct
`cmake -S . -B build` attempt (exit 97, "configuring is the parent's job") were superseded by
running ctest from `build/tests` and letting `cmake --build` regenerate — no result above
relies on them.

## Self-check

- **Regression test fails without the fix, passes with it:** RED `test-1-red.log` EXIT 8 with
  `FAIL! clearingTheEditorClearsTheShellClipItSet`; GREEN `test-2-green.log` EXIT 0. Procedure
  4b repeated independently: reversed `logs/fix.patch` → rebuilt → `test-4b-red.log` EXIT 8
  (same FAIL); re-applied → `test-4b-green.log` EXIT 0.
- **Deterministic, no timing/sleeps/races:** the regression calls are synchronous widget-API
  calls with pointer-equality assertions (no timers, no `qWait`, no clock). The capture harness
  rebuilds the Inspector synchronously via `InspectorPanel::rebuild()` (the same seam
  `InspectorAddInsertCaptureTest` uses) instead of waiting for its timer.
- **Fix at the cause, complete:** the asymmetry was in `NoteEditor::setClip` itself; the fix is
  there, guarded by ownership. Every caller/sibling listed under Evidence was checked:
  constructor null (no-op), arranger-click and `window.select` owners (kept), non-null openers
  (unchanged push), clip-destroyed path (already covered by ShellSelection's watcher, untouched),
  `SampleSelectionView::setClip` (not a shell sibling, untouched). No `ControlCommands*` file
  changed, so no sibling-command surface moves and no command was added.
- **No collateral damage:** behaviour change is confined to the previously-empty null-clear
  branch, and only when the shell still follows the clip this editor held. No saved/project
  data is read or written differently (interface state only, `ShellSelection.h:41-43`); no
  limit or check was added that could reject a legitimate caller. Family tests
  (`NoteEditorTest`, `DevicePanelTest`, `NoteEditorStepInputTest`, both capture tests) pass
  (`test-8-family3.log` EXIT 0); `zene` builds (`build-6-restored.log` EXIT 0).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — verdict is FIXED; the pre-fix
  code cited above (`NoteEditor.cpp` null branch never calling `setClip`) is the defect, and the
  RED test proves it was live on this branch.

## Other findings

None noticed in the touched paths. (Production reachability of `setClip(nullptr)` today is the
constructor plus the public `NoteEditor` API and tests — the scout's note; the API asymmetry
itself is fixed regardless.)
