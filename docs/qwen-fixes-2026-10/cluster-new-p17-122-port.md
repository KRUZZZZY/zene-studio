FIXED
# Cluster new-p17-122-port: a right-click can no longer reset the peak indicator while the left button is held

`PeakIndicator::mousePressEvent` reset the held peak whenever the left button was merely *down* (`buttons()`), so pressing any other button while the left button was held also reset it. It now resets only when the press itself is a left-button press (`button() == LeftButton`, the sibling widget `SendButtonIndicator` already used that way).

## (1) The bug is real

- `src/gui/widgets/PeakIndicator.cpp:68` (before the fix): `if (e->buttons() & Qt::LeftButton) { resetPeakToMinusInf(); }`.
- Qt semantics (Qt 6.12 docs `qsinglepointevent.html`, `button()`): `button()` "Returns the button that caused the event"; `buttons()` returns the buttons currently down. For a right-button press arriving while the left button is held, the event carries `button() == RightButton` and `buttons() == LeftButton|RightButton`, so the old condition fired on the right press. Symmetrically a middle press with the left held also reset it.
- Red evidence on this branch: `test-1-red.log` shows `FAIL! ... Actual (indicator.text()): "-inf" Expected: "6.0"` at `MixerMeteringTest.cpp:1214` with `EXIT=8`; the 4b repeat is `test-7-4b-red.log` (same failure, `EXIT=8`).

## (2) The fix (smallest change at the cause)

One line, `src/gui/widgets/PeakIndicator.cpp:68`: `e->buttons() & Qt::LeftButton` → `e->button() == Qt::LeftButton`.

- Callers/siblings checked (fff searches this session):
  - The only caller of `resetPeakToMinusInf()` from a mouse press is this handler; the other caller is the test's own `resetPeakToMinusInf()` calls and `PeakIndicator` construction. No other path resets the peak.
  - Sibling label widget `src/gui/SendButtonIndicator.cpp:27` already guards with `e->button() != Qt::LeftButton` — the fix makes `PeakIndicator` consistent with it.
  - No other `mousePressEvent` under `src/gui/widgets/` tests `buttons() & LeftButton` to gate an action (remaining `buttons()` uses are drag-state checks in editors/piano roll, where "left button currently held" is the correct predicate and is out of scope for this finding).
  - `MixerChannelView.cpp:182-183` is the only construction/connection site; unchanged.
- Registration: `tests/upstream-modifications.txt:6051` extended in the same entry (`Cluster new-p17-122-port: ... held by MixerMeteringTest::aRightClickWhileLeftIsHeldDoesNotResetThePeak`). No new product file, no fork-sources change. No control command added; saved data and project loading untouched; the handler runs on the GUI thread (no audio-thread allocation/lock).
- Behaviour outside the bug is unchanged: a plain left-click still resets (asserted in the test), right-only and middle presses never reset (asserted), finite peaks are unaffected.

## (3) Test matrix

`tests/src/gui/MixerMeteringTest.cpp:1205` `aRightClickWhileLeftIsHeldDoesNotResetThePeak` (pre-existing test file, pre-existing target `MixerMeteringTest`; builds on this box, offscreen):

| Path | Case | Expected |
|---|---|---|
| normal | left press (`button=Left, buttons=Left`) | resets to `-inf` |
| failure (the bug) | right press with left held (`button=Right, buttons=Left\|Right`) | peak kept (`6.0`) |
| failure (sibling) | middle press with left held (`button=Middle, buttons=Left\|Middle`) | peak kept (`6.0`) |
| exhaustion/none | right press alone (`button=Right, buttons=Right`) | peak kept |
| audio-thread | GUI-thread label only; no audio code touched; no allocation/lock added | n/a |
| platform | `QMouseEvent`/`QSinglePointEvent::button()` are Qt 5+ APIs; offscreen-verified this session | builds/runs here |

Determinism: the events are constructed with injected `button()`/`buttons()` and delivered synchronously via `QApplication::sendEvent`; no sleeps, wall-clock or races.

## (4) Command table

All build/test output is in the run log folder (`.../new-p17-122-port.r2/logs`), each entry's EXIT recorded from the unpiped command. `build/tests` is the ctest directory.

### RED (test written before the fix)

| Command | EXIT |
|---|---|
| `cmake --build build --target MixerMeteringTest -j4 > logs/build-1-red.log 2>&1; echo EXIT=$?` | 0 |
| `ctest -R MixerMeteringTest -V > logs/test-1-red.log 2>&1; echo EXIT=$?` (in `build/tests`) | 8 — `Actual "-inf" Expected "6.0"` at `MixerMeteringTest.cpp:1214`; `Totals: 43 passed, 1 failed` |

### GREEN (one-line fix)

| Command | EXIT |
|---|---|
| `cmake --build build --target MixerMeteringTest zene -j4 > logs/build-2-green.log 2>&1; echo EXIT=$?` | 0 |
| `ctest -R MixerMeteringTest -V > logs/test-2-green.log 2>&1; echo EXIT=$?` (in `build/tests`) | 0 — `Totals: 44 passed, 0 failed`; the new case `PASS` |

### 4b (proves the test catches the bug, final test version)

| Command | EXIT |
|---|---|
| `git diff -- src/gui/widgets/PeakIndicator.cpp > logs/fix.patch` | 0 |
| `git apply -R logs/fix.patch` | 0 |
| `cmake --build build --target MixerMeteringTest -j4 > logs/build-7-4b-red.log 2>&1; echo EXIT=$?` | 0 |
| `ctest -R MixerMeteringTest -V > logs/test-7-4b-red.log 2>&1; echo EXIT=$?` | 8 — new case `FAIL!`, `Totals: 43 passed, 1 failed` |
| `git apply logs/fix.patch` | 0 |
| `cmake --build build --target MixerMeteringTest zene -j4 > logs/build-8-4b-green.log 2>&1; echo EXIT=$?` | 0 |
| `ctest -R MixerMeteringTest -V > logs/test-8-4b-green.log 2>&1; echo EXIT=$?` | 0 — `Totals: 44 passed, 0 failed` |

The full family also passed after the proof-image rendering change (test-only edit): `test-6-green.log` `EXIT=0`, `Totals: 44 passed, 0 failed`.

### GUI harness + screenshot (change under `src/gui`)

The test itself drives the real `PeakIndicator`. `savePeakClickProof` (in the same test, behind `MIXER_PEAK_PRESS_PROOF_PNG`) captures three states of the real indicator: peak `6.0`, the same peak after a right-press-while-left-held (`6.0`), and after a left-press (`-inf`). I opened the PNG and verified the three readings (`6.0 / 6.0 / -inf`).

| Command | EXIT |
|---|---|
| `MIXER_PEAK_PRESS_PROOF_PNG=build/tests/peak-press-proof.png QT_QPA_PLATFORM=offscreen ./tests/MixerMeteringTest aRightClickWhileLeftIsHeldDoesNotResetThePeak > logs/test-5-proof2.log 2>&1; echo EXIT=$?` (in `build`) | 0 |
| `sha256sum logs/peak-press-proof.png` | 0 — `80e281200ca1079d06fff952e6cb87bd8296137a05af63e96ec4ba67cf7f4ded` |
| `python3 tests/control-shell.py build/zene logs/gui-harness > logs/gui-harness.log 2>&1; echo EXIT=$?` | 0 — every check held, incl. the mix view at working size |

### Gates

| Command | EXIT |
|---|---|
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` | 0 — `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS) |

## Self-check

- **Regression test fails without / passes with (ASK 1):** RED before the fix: `test-1-red.log` EXIT=8, `Actual "-inf" Expected "6.0"` at `MixerMeteringTest.cpp:1214`. GREEN with the fix: `test-2-green.log` EXIT=0, `Totals: 44 passed, 0 failed`. The 4b proof on the final test version, using the exact procedure (`git diff -- src/gui/widgets/PeakIndicator.cpp > logs/fix.patch`, `git apply -R`, rebuild, test → FAIL exit 8 in `test-7-4b-red.log`; `git apply`, rebuild, test → PASS exit 0 in `test-8-4b-green.log`) confirms the test catches the bug whichever way the product line goes. `submit_check.py` first run: `RESULT: PASS - submit` (commits on branch, clean tree, report present, tests changed, gates PASS).
- **Deterministic (ASK 2):** the test injects `QMouseEvent`s with explicit `button()`/`buttons()` values (`RightButton` with `LeftButton|RightButton`, `MiddleButton` with `LeftButton|MiddleButton`, `LeftButton`, `RightButton` alone) and delivers them synchronously via `QApplication::sendEvent`. No timers, sleeps, wall-clock reads or threads are involved.
- **At the cause, complete, siblings consistent (ASK 3):** the one-line change is in the handler the finding names. Checked with fff: the only press caller of `resetPeakToMinusInf()` is this handler; the only construction/connection site is `MixerChannelView.cpp:182-183`; the sibling label widget `src/gui/SendButtonIndicator.cpp:27` uses the same causal `button() == LeftButton` predicate and is now consistent. A search for `buttons()`-gated presses under `src/gui/widgets/` found no other instance; remaining `buttons()` uses are drag-state predicates in editors (correct as-is, unchanged).
- **No collateral damage (ASK 4):** the change is GUI-event handling only — no saved format, project loading, undo or control-command surface is touched, and no limit/check was added, so no caller can be rejected by it. The plain left-click reset is asserted unchanged in the test; finite peaks read as before (existing cases in the same file, 44/44 pass). Nothing new allocates, locks, waits or logs on the audio thread (the handler is on the GUI thread and the diff adds no audio code).
- **ALREADY-FIXED / FALSE-POSITIVE (ASK 5):** does not apply. Verdict is FIXED: the red runs above show the bug live on this branch before the change (`"-inf"` where `"6.0"` was expected).

## Other findings

None in scope. (Remaining `buttons()` uses in drag handling were inspected and are correct-predicate uses, not press-gating; not changed here.)
