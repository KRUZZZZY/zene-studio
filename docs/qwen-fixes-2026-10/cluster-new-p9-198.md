FIXED

# new-p9-198 — Inspector compares an old name edit against the new track

## Verdict: REAL (verified in current code, then fixed)

## Evidence (current code, before fix)

- `src/gui/shell/InspectorPanel.cpp:351-356` (pre-fix) — the track-name handler closed over
  panel `this` and read the mutable members:

  ```cpp
  connect(m_name, &QLineEdit::editingFinished, this, [this, id = control::trackIdOf(track)] {
      if (m_name == nullptr || m_track.isNull() || m_name->text() == m_track->name()) { return; }
      if (!invoke(m_name, QStringLiteral("track.rename"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), m_name->text()}}).ok)
      {
          m_name->setText(m_track->name());  // refused
      }
  });
  ```

  Only the dispatch used the captured original `id`; the unchanged-name comparison and the
  refusal reset read whatever `m_track`/`m_name` pointed at when the signal fired.
- `include/InspectorPanel.h` — `m_track` and `m_name` are panel-lifetime members overwritten
  on every rebuild.
- `src/gui/shell/InspectorSections.cpp:159` — `rebuild()` assigns
  `m_track = ShellSelection::instance()->track();` **before** retiring the old section
  (`placeTrackAndClip`/`retireSection`), and `retireSection` hides the old section
  (`widget->hide(); widget->deleteLater();`, :106-107) — the focus loss that emits
  `editingFinished` on the old field — and only afterwards nulls `m_name` (:111-113).
- `src/gui/shell/InspectorPanel.cpp:348` — making the new section reassigns the shared member
  `m_name = new QLineEdit(track->name(), section);`, so a late emission reads the new field
  (whose text equals the new track's name by construction).
- Sibling already correct: `channelNameField` (`src/gui/shell/InspectorPanel.cpp:262-270`)
  captures its own `name` field and `id`, resolves by id
  (`control::resolveMixerChannel(id, &error)`), compares `name->text()` against the resolved
  channel, and resets that same field on refusal. `trackControls` mute/solo (:377-382) capture
  the local widget + `id`; clip fields capture `QPointer<Clip> guarded` + `id`
  (`src/gui/shell/InspectorClipFields.cpp:282-296`). Only this handler read the mutable members.

## Fix (`src/gui/shell/InspectorPanel.cpp`, `trackSection()`)

Mirror `channelNameField`, without its `trimmed()` comparison (that would change acceptance
semantics beyond this bug; `track.rename` itself refuses bad names):

- Connect with the field itself as receiver and capture `QPointer<QLineEdit>(m_name)` plus the
  captured track id, so the handler no longer reads `m_track`/`m_name`.
- Null-check the guarded field (the section is `deleteLater()`d; `invoke()` dereferences
  `from->window()`), resolve the original track by id
  (`control::resolveTrack(id, &error)`, `include/ControlEdit.h:104`), and drop silently if it
  no longer resolves (track deleted while editing).
- Compare against the resolved original track's name; dispatch the registered `track.rename`
  with the captured id (so undo stays one journalled step — no direct `setName()`); on refusal
  reset the captured field to the resolved track's kept name.
- `syncToggles()`'s guarded `m_name`/`m_track` reads left untouched (current-selection sync,
  guarded by `!m_name->hasFocus()`).

No realtime/audio-thread code touched (GUI thread only); no new control commands; no schema or
saved-project change. New lambda CCN well under 10 (feature_check PASS).

## Regression test

`tests/src/gui/DevicePanelTest.cpp` — new slot `theInspectorRenameSurvivesSelectionChange`
(next to `theInspectorEditsThroughTheCommands`), deterministic, no timers/sleeps/races:

oldTrack "Lead", newTrack "Bass"; select oldTrack, show inspector, `rebuild()`,
`processEvents()`; take the "Track name" `QLineEdit`, `setText("Bass")` (equals the NEW track's
name) without emitting; keep a `QPointer` to it; `setTrack(newTrack); inspector.rebuild();`
(rebuild assigns `m_track`=new at InspectorSections.cpp:159 before hiding/making sections);
`emit oldField->editingFinished()` before any `processEvents()` can run the section's
`deleteLater`. Assert `oldTrack->name() == "Bass"`, `newTrack` unchanged, and one
`control.undo` restores "Lead" (single journalled step).

Pre-fix failure seen: `FAIL! DevicePanelTest::theInspectorRenameSurvivesSelectionChange()
Actual (oldTrack->name()): "Lead" Expected: "Bass"` (test-red-1.log). The pre-fix run also
showed a collateral `theTrackColourSwatchFollowsARecolour` failure caused solely by the new
test's early QCOMPARE abort leaking tracks into the next slot; with the fix (and in the
reapply run) the whole family passes.

## Commands and EXIT codes (all output in the run log folder)

- RED build: `cmake --build build --target DevicePanelTest -j4` → EXIT=0 (build-red-1.log)
- RED run: `ctest -R '^DevicePanelTest$' --output-on-failure` from `build/tests` → EXIT=8
  (test-red-1.log): new test FAIL as designed. (An earlier attempt with `--test-dir build/tests`
  EXIT=97 was the bunny-guard refusing to run ctest outside `build/tests`; rerun correctly.)
- GREEN build: `cmake --build build --target DevicePanelTest zene -j4` → EXIT=0 (build-green-1.log)
- GREEN run: `ctest -R '^DevicePanelTest$' --output-on-failure` → EXIT=0 (test-green-1.log),
  100% passed.
- 4b reverse proof: `git diff -- src/gui/shell/InspectorPanel.cpp > …/logs/fix.patch` (EXIT=0),
  `git apply -R …/logs/fix.patch` (EXIT=0); rebuild `DevicePanelTest` EXIT=0 (build-revert-1.log);
  run EXIT=8 (test-revert-1.log) — must FAIL without fix. Then `git apply …/fix.patch` (EXIT=0);
  rebuild EXIT=0 (build-green-2.log); run EXIT=0 (test-green-2.log) — PASS with fix.
- GUI capture harness: temporary slot appended to the already-registered
  `InspectorAddInsertCaptureTest` (drives the REAL main window: `window.select` old track,
  type "Bass" into the Inspector's "Track name" field, `window.select` new track, `rebuild()`,
  emit the old field's `editingFinished`, re-select old track, `window.screenshot`):
  build EXIT=0 (build-capture-3.log); `QWEN_CAPTURE_DIR=…/logs/shots ctest -R
  '^InspectorAddInsertCaptureTest$'` EXIT=0 (test-capture-1.log). The temporary slot was then
  reverted (`git checkout`, EXIT=0); it is not part of the commit.
  - A first attempt as a new target `InspectorRenameCaptureTest` was blocked by the build
    guard ("configuring is the parent's job"), so the existing registered harness was reused.
- Final rebuild: `cmake --build build --target DevicePanelTest InspectorAddInsertCaptureTest zene -j4`
  → EXIT=0 (build-final-1.log); final run `ctest -R '^(DevicePanelTest|InspectorAddInsertCaptureTest)$'`
  → EXIT=0 (test-final-1.log).
- Gates: `python3 …/qwen/feature_check.py <worktree>` → EXIT=0, RESULT: PASS (feature-check-2.log;
  all 8 gates PASS, complexity/file-length "no new item in your files").
  `submit_check.py` result recorded below.

## Screenshot (GUI harness, `window.screenshot`)

`logs/shots/inspector-rename-after.png`
sha256 `0b0dd4487ea9de751cb6a4f1c8e5bf6910057cda84d74b0b9a718b93f4f20c11`

Opened and checked this session: the Inspector (left) shows TRACK / "Bass" for the re-selected
old track, and both arranger rows read "Bass" — the rename typed before the selection change
survived (the driver triggered the field itself via `setText` + `editingFinished`, not the
`track.rename` command).

## Self-check

`submit_check.py` (submit-check-2.log, EXIT=0): 5 PASS, RESULT: PASS - submit. Its "?" items:

1. *Regression test FAILS reverted / PASSES with fix (exit codes)?* Yes — 4b cycle:
   `git apply -R logs/fix.patch` (EXIT=0), rebuild EXIT=0, `ctest -R '^DevicePanelTest$'`
   EXIT=8 (test-revert-1.log, new slot FAIL); `git apply logs/fix.patch` (EXIT=0), rebuild
   EXIT=0, run EXIT=0 (test-green-2.log). RED-first run likewise EXIT=8 (test-red-1.log).
2. *Deterministic (no timing/sleeps/races; name seam/injected values)?* Yes — seam is the
   explicit `emit oldField->editingFinished()` after a synchronous `inspector.rebuild()` and
   before any `processEvents()` can run `deleteLater` (mirrors the existing test at
   DevicePanelTest.cpp:496 `emit name->editingFinished()`); no timers, sleeps or clocks.
3. *Fix at cause and complete; every caller/sibling checked?* Yes —
   `channelNameField` (InspectorPanel.cpp:262) already captures field+id (mirrored);
   `trackControls` mute/solo (:377-382) capture widget+id (safe, untouched);
   `InspectorClipFields.cpp:282-296` captures `QPointer<Clip>`+id (safe, untouched);
   `syncToggles`' member reads left (current-selection sync, `!hasFocus()`-guarded).
4. *No collateral damage (old projects/saved data, added checks)?* Yes — no schema, saved-data
   or command-surface change; the only new check is the null-resolution guard, which drops an
   edit for a deleted track (previously a stale/dangling read), and `track.rename` still
   refuses bad names itself. No limit added.
5. *ALREADY-FIXED/FALSE-POSITIVE evidence?* N/A — verdict is REAL/FIXED, evidenced by
   InspectorPanel.cpp:351-356 (pre-fix mutable-member handler), InspectorSections.cpp:159
   (`m_track` reassigned before retire), InspectorPanel.cpp:348 (`m_name` reassigned).

## Other findings

- None.
