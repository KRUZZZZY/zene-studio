FIXED

# new-p15-72: Groove menu can stay disabled after a clip becomes available

## Verdict
FIXED. `populate()` in `src/gui/GrooveMenu.cpp` disabled the whole `QMenu` (and its
`menuAction`) whenever no clip was open. The only refresh path was `aboutToShow`, which a
disabled menu can never emit, so a menu constructed while no clip was selected stayed
disabled and empty forever — including after a clip was selected or created. The menu now
always stays enabled/openable; with no clip its entries are present but disabled, and every
action re-checks the clip at trigger time.

## Evidence (code read this session)
- Original defect, `src/gui/GrooveMenu.cpp:79-84` (pre-fix): `populate()` did
  `menu->setEnabled(target != nullptr); if (target == nullptr) { return; }`, and
  `makeGrooveMenu()` (`:123-127`) connected repopulation only to `aboutToShow` and called
  `populate()` immediately — construction with no clip permanently disabled the menu.
- Sole production caller: `src/gui/editors/PianoRoll.cpp:5558-5559` adds
  `makeGrooveMenu(...)->menuAction()` to the note-tools button, so a disabled menu made the
  whole "Groove" submenu entry unopenable and the clip lambda was never re-polled.
- Sibling pattern mirrored: `src/gui/NoteTransformActions.cpp:78-79`, `:157-158`, `:204-205`
  never disable their actions; they re-check `clip()` at trigger time and return silently.
- The null case is a real hazard, not theoretical: `control::clipIdOf(nullptr)` returns an
  empty string (`src/core/ControlVocabulary.cpp:153-156`), and the reverted-fix run shows
  the refusal that produces: `'' is not a clip id of the form clip-<n>` (test-8-reverted.log).
- Existing tests (`tests/src/gui/GrooveMenuTest.cpp`, pre-fix lines 236-244, 295) always
  constructed with a non-null clip and used `emit menu->aboutToShow()`, bypassing the
  enabled check; no null-clip construction was covered.
- Inner `apply->setEnabled(!pool.isEmpty())` (`GrooveMenu.cpp`, retained) is unaffected:
  the parent menu stays openable so `aboutToShow` repopulates the pool after an extract.
  Action texts/data (`groove.extract`, `groove.apply`, `groove.quantize`) are preserved.

## Fix
- `src/gui/GrooveMenu.cpp` `populate()`: removed `menu->setEnabled(target != nullptr)`.
  When `clip()` is null the menu now contains the three usual entries, each disabled;
  otherwise it populates exactly as before.
- Trigger-time guards: the Extract, per-groove Apply, and Quantize lambdas each return
  silently when `clip()` is null at trigger time, and `run()` itself early-returns on a null
  clip (defence in depth), mirroring `NoteTransformActions.cpp`.

## Regression tests
Two new slots in `tests/src/gui/GrooveMenuTest.cpp`:
- `staysUsableAfterAClipBecomesAvailable`: constructs with `current = nullptr`; asserts the
  menu and its `menuAction` are enabled, non-empty, and every action disabled; popups the
  real menu on the main window and captures the disabled-entry state to `$ZENE_EVIDENCE_PNG`
  when set; then points `current` at a real clip, emits `aboutToShow`, and asserts Extract
  and Quantize exist, are enabled, and carry `groove.extract` / `groove.quantize` data.
- `triggerWithNoClipDoesNothing`: builds with a real clip, then sets `current = nullptr` and
  triggers Extract; asserts no TextFloat refusal appears and the groove pool is unchanged.
  (One `processEvents` flush before clearing floats: queued start-up work can float an
  unrelated notice on the first event pass — verified by the pre/post-trigger float counts
  in test-3-debug.log / test-4-debug.log.)

| step | command | EXIT |
|---|---|---|
| RED build (tests only) | `cmake --build build --target GrooveMenuTest -j4 > …/logs/build-1-red.log 2>&1` | 0 |
| RED run | `QT_QPA_PLATFORM=offscreen ./GrooveMenuTest staysUsableAfterAClipBecomesAvailable triggerWithNoClipDoesNothing > …/logs/test-1-red.log 2>&1` (from `build/tests`) | 2 (both slots fail: menu disabled; trigger shows refusal) |
| GREEN build | `cmake --build build --target zene GrooveMenuTest -j4 > …/logs/build-2-green.log 2>&1` (+ build-3-green.log after removing an unused test helper) | 0 |
| GREEN run | `ZENE_EVIDENCE_PNG=…/logs/groove-menu-disabled.png QT_QPA_PLATFORM=offscreen ./GrooveMenuTest staysUsableAfterAClipBecomesAvailable triggerWithNoClipDoesNothing > …/logs/test-6-green.log 2>&1` | 0 |
| family | `ctest -R GrooveMenuTest --output-on-failure > …/logs/test-7-family.log 2>&1` | 0 |
| 4b revert | `git diff -- src/gui/GrooveMenu.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch` | 0 |
| 4b rebuild (reverted) | `cmake --build build --target GrooveMenuTest -j4 > …/logs/build-8-reverted.log 2>&1` | 0 |
| 4b test (reverted) | `QT_QPA_PLATFORM=offscreen ./GrooveMenuTest staysUsableAfterAClipBecomesAvailable triggerWithNoClipDoesNothing > …/logs/test-8-reverted.log 2>&1` | 2 (menu disabled; refusal `'' is not a clip id of the form clip-<n>`) |
| 4b restore | `git apply …/logs/fix.patch` | 0 |
| 4b rebuild + run (restored) | `cmake --build build --target zene GrooveMenuTest -j4 > …/logs/build-9-restored.log 2>&1` (0), then both slots with `ZENE_EVIDENCE_PNG=…/logs/groove-menu-disabled.png > …/logs/test-9-restored.log 2>&1` | 0 |
| family (restored) | `ctest -R GrooveMenuTest --output-on-failure > …/logs/test-10-family-restored.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > …/logs/feature-check-1.log 2>&1` | 0 (all PASS) |

Screenshot: `…/logs/groove-menu-disabled.png` — the Groove menu open on the main window with
"Extract groove from this clip...", "Apply groove" and "Quantize with strength..." all
present but greyed out while no clip is open. I opened the PNG and confirmed the three
disabled entries are visible (this is the state the fix changes from permanently-disabled).

## Self-check
- FAILS without the fix / PASSES with it: RED exit 2 (test-1-red.log) and 4b-reverted exit 2
  (test-8-reverted.log) vs restored exit 0 (test-9-restored.log); commands and codes above.
- Deterministic: no clocks, sleeps, or races. The tests drive the real `QMenu` widget
  (popup on the main window, real `QAction::trigger`) with fixed clips; the only event
  handling is explicit `processEvents()` flushes, and the assertion targets the
  deterministic enabled/disabled state, not timing.
- Cause complete / siblings: `populate()` was the only place disabling the menu;
  `makeGrooveMenu()` wiring (`aboutToShow` + initial populate) is unchanged and now works
  because the menu can be opened. Trigger-time null checks added to all three action
  lambdas (Extract, Apply per-groove, Quantize) plus `run()` itself, matching the
  `NoteTransformActions.cpp` pattern. The sole production caller (`PianoRoll.cpp:5558`)
  needs no change. `groove.*` command registration untouched; no new commands.
- No collateral damage: no project/saved-data format change; the with-clip populate path is
  byte-identical in behaviour (same texts, data, prompts, pool listing). Full
  `GrooveMenuTest` family passes (extract/apply/quantize end-to-end plus all the
  float-placement tests in the same binary).
- Realtime/undo: GUI-thread menu code only; nothing on the audio thread; undo semantics
  unchanged (still one `groove.*` command invocation per action, verified by the existing
  extract/apply/quantize slot).
- Registration/gates: no new product files (feature_check fork-sources/all-sources PASS);
  `src/gui/GrooveMenu.cpp` and the test file are pre-existing; feature_check all PASS.
- GUI harness evidence: the regression test itself drives the changed widget (popup of the
  real menu on the main window, then `aboutToShow` repopulation), and the PNG above is the
  captured resulting state; `test-6-green.log` / `test-9-restored.log` record the run.
- ALREADY-FIXED/FALSE-POSITIVE proof: not applicable — verdict is FIXED; the defect is
  shown in the pre-fix code at `src/gui/GrooveMenu.cpp:79-84` (see Evidence).

## Other findings
- None.
