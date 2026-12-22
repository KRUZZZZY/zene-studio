IMPLEMENTED

# Q050-443 - Touch gestures for the patcher (L14)

The chain canvas accepts one finger itself: a touch drag from a port to another node's input
connects (`patcher.set_wiring`, one undo step); a long press on a node arms it and the
following drag moves it (`plugin.move`); a `TouchCancel` aborts with nothing written; and in
the touch workspace the ports' hit targets and the window's buttons meet the 44 px touch
minimum, following the workspace in force. The mouse path is unchanged and dispatches the
same registered commands. Feature record: `docs/050-features/Q050-443.md`.

## Acceptance

| # | Criterion | Test | Exit |
|---|---|---|---|
| 1 | Touch drag connects compatible ports | `PatcherTouchTest::aTouchDragFromAnOutputPortToAnInputPortConnects` - real `QTouchEvent` drag starting 18 px from the output port centre and releasing 18 px from the input port centre adds `input -> effect:1`; `patcher.get_state` reads the same graph; one undo removes it | 0 (`test-13-split.log`) |
| 2 | Long press moves a node | `PatcherTouchTest::aLongPressThenDragMovesANode` - quick slide only selects; hold past the long-press time, drag to the first slot, the device moves; one undo restores | 0 |
| 3 | Invalid connections refused, wires intact | `PatcherTouchTest::anInvalidTouchConnectionIsRefusedAndExistingWiresStay` - cycle, self-connection and release over nothing each write nothing; edge list byte-identical, agent reads the same | 0 |
| 4 | Hit targets meet the touch workspace size | `PatcherTouchTest::touchHitTargetsMeetTheTouchWorkspaceSize`, `::theTouchTargetsFollowTheWorkspaceInForce` - every port target ≥44×44, nodes ≥44×44, buttons laid out ≥44 px high in the touch workspace; standard shrinks them back via `window.appearance` | 0 |
| 5 | Qt touch-event tests for connection, movement, cancellation | `PatcherTouchTest::aTouchCancelAbortsTheGestureAndLeavesEverythingIntact` plus 1–2: `QTest` sequences with mouse synthesis off; `TouchCancel` mid-cable-drag and mid-node-drag writes nothing | 0 |

Reversal proof: product files reverted to the pre-change revision (plus a 20 px
`portTouchTarget` stub so the test compiles against the old header) - build exit 0
(`build-16-reversal.log`), `ctest -R "PatcherTouchTest|PatcherCanvasTest"` exit 8
(`test-8-reversal.log`): connect, long-press move and both target-size cases fail; refusal
and cancellation pass vacuously. Restored: build exit 0 (`build-20-split.log`), tests exit 0
(`test-13-split.log`). Without the stub the pre-change header does not compile the test
(exit 2, `build-15-reversal.log`). Neighbours
(`TouchLayoutTest|TouchWorkspaceTest|PatcherCommandsTest|TouchInstrumentSurfaceTest`) exit 0
(`test-12-neighbours.log`). The existing `PatcherCanvasTest` mouse suite passes throughout.

### Round 2 (review fixes)

- Qt 5 compile: the Qt 5 branch rounds `screenPos()` through `QPointF::toPoint()` before
  `QWidget::mapFromGlobal`, which takes a `QPoint` in Qt 5.15. Verified by syntax-only
  compiles of all three touched files against Qt 5.15.19 (exit 0; `qt5-syntax-summary.log`).
- Square is the real target: the finger hit test is `portTouchTarget.contains` (the advertised
  square), proven by `aTouchDragFromTheCornerOfAPortTargetConnects` (press/release at the
  square's corners) - red without the fix (circular check), green with it.
- Mouse unchanged: `outputPortAt`/`inputPortAt` restored to the circular 10 px radius in every
  workspace; proven by `aMousePressNearAnOutputPortStillDragsTheNode` (press 18 px inside the
  node from its output port reorders it; no cable starts) - red with the widened radius, green
  with the fix.
- Non-vacuous cancel/invalid cases: each cancelled/refused gesture is first completed
  successfully (then undone), so "nothing changed" proves the cancel/refusal, not a dead path.
- Reversal (round 2): build exit 0 (`build-4-reversal.log`), `ctest` exit 8 (`test-4-reversal.log`)
  with exactly the two new cases failing; restored build exit 0 (`build-5-restore.log`), tests
  exit 0 (`test-5-restore.log`). Neighbours exit 0 (`test-6-neighbours.log`).
- The pre-existing untracked `Testing/` directory noted by the reviewer is not present in this
  worktree root (`git status` clean; only `build/Testing` build output exists).

Screenshots (proof run, `test-10-screenshots.log` / `test-13-split.log`, exit 0):
`patcher-touch-middrag.png` shows the dashed cable leaving the Input port toward the held
finger mid-drag with the touch-sized buttons; `patcher-touch-connected.png` shows the
authored wiring after the lift. Both captured by the test through `window.screenshot`
(falling back to `grab()`), sha256 in the proof manifest.

## Self-check

- DoD 1 (criterion proven by a test I ran): Yes - `PatcherTouchTest` (6 cases) as tabled
  above; green exit 0 (`test-13-split.log`), red exit 8 with the product reverted
  (`test-8-reversal.log`, build `build-16-reversal.log` exit 0). No skips in the test
  (`AA_SynthesizeMouseForUnhandledTouchEvents` off in `main()`, so Qt's fallback click
  synthesis cannot fake a pass).
- DoD 2 (GUI and agent same command, GUI driven by the test): Yes - the touch handlers
  dispatch the existing `patcher.set_wiring` / `plugin.move` through `ControlRegistry`
  (`PatcherCanvas::dispatch`), the same commands the mouse path and agents use; the tests
  drive the real canvas widget with touch events and verify against `patcher.get_state`.
  No new command, so no snapshot regeneration was needed (`doc-figures-gate.py` exit 0,
  941 ids / 78 groups, `docgate-1.log`).
- DoD 3 (one undo step, honest reversibility): Yes - unchanged commands keep their classes;
  each touch edit is one command invocation (verified: one `control.undo` reverses the
  touch-made cable and the touch-made move).
- DoD 4 (metadata/snapshot): No command metadata changed; snapshot unchanged, gate exit 0.
  No A16 histogram change (`ReversibilityContractTest` untouched and passing via
  `PatcherCommandsTest` neighbours run).
- DoD 5 (docs): Yes - `data/manual/index.html` Devices section gained the touch paragraph;
  `docs/050-features/Q050-443.md` has one row per criterion with test, proof and exit code,
  plus commands (unchanged), format (none) and known limits.
- DoD 6 (realtime): Nothing new runs on the audio thread - all code is QWidget event handling
  on the GUI thread; edits go through the existing control-thread commands. No allocation,
  lock or signal added to any audio path. TSan does not run on this box (noted as instructed);
  the design is single-threaded GUI event handling with a workspace listener removed in the
  canvas destructor.
- DoD 7 (projects): No serialization added or changed; authored wiring remains session state
  as before. `PatcherCanvasTest` and `PatcherCommandsTest` pass, covering the existing
  save/load behaviour of the canvas commands.
- DoD 8 (portability): Touch-point access is behind a Qt 5.15/Qt 6 spelling helper
  (`points()`/`globalPosition()` vs `touchPoints()`/`screenPos().toPoint()`), guarded by
  `QT_VERSION_CHECK`; no Qt-6-only API outside the guard; no `small`/`near`/`far`/
  `interface`/`min`/`max` identifiers; no `std::filesystem`; POSIX calls none. All three
  touched files pass a syntax-only compile against Qt 5.15.19 headers with the build's own
  defines (exit 0, round 2; `qt5-syntax-summary.log`) - the test with a Qt 5-generated moc.
- DoD 9 (no weakened checks): Yes - no existing test, gate or ratchet weakened or deleted.
  The file-length ratchet was honoured by splitting the touch code into
  `PatcherCanvasTouch.cpp` (the PianoViewTouch.cpp pattern), not by editing the ratchet.
- Gates: `feature_check.py` exit 0, all 8 gates PASS (`feature-check-2.log`); the first run
  failed only file-length (PatcherCanvas.cpp 594), fixed by the split.
- Registration: new files in `tests/fork-sources.txt` and (derived from `git ls-files`)
  `tests/all-sources.txt`; new test target in `tests/CMakeLists.txt` beside its neighbours.
- A16/state-sequence note: no file under `src/core/Song*`, `*Record*`, `*Undo*`,
  `*Transport*`, `Take*` or `AudioEngine*` was changed, so no state-sequence artifact
  applies. Commits are small and each builds; the branch tip holds all product code (proof
  manifest commit below). `git status` clean at report time - see the manifest.
