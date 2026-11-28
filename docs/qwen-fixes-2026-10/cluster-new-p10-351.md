FIXED

# Cluster new-p10-351: the sample editor's Length field can overflow the range's endpoint

The finding is **REAL**. The dialog's Length field moved the range's end with
`std::min(m_view->frames(), m_view->from() + v)` — two `int` frame counts added before the clamp. Both operands
are legitimate on a long source (the field's own maximum *is* the source's frame count), so their sum can pass
`INT_MAX`, wrap negative, and `setRange()` then selects `[0, from)` instead of clamping to the source. The sum is
now formed in `qint64`, clamped there, and narrowed back.

## Evidence in the product files

- `src/gui/SampleEditorDialog.cpp:190-191` — before this fix the length handler was
  `[this](int v) { m_view->setRange(m_view->from(), std::min(m_view->frames(), m_view->from() + v)); }`; the
  finding's historical line 130 is this connection, moved to 190-191 by the intervening commits.
- `src/gui/SampleEditorDialog.cpp:299` — `syncFields()` sets every range field's maximum to the source's frame
  count (`field->setRange(0, m_view->frames())`), and `src/gui/SampleEditorDialog.cpp:293`
  (`m_length->setLengthStart(from)`) makes the Length field measure from the range's start. So `from` and `v` are
  both in `[0, frames]` and an in-contract pair with `from + v > INT_MAX` exists as soon as the source has more
  than `INT_MAX / 2` frames (about 6.8 hours at 44.1 kHz).
- `include/SampleEditorDialog.h:62-71` — `sampleeditor::detail::representableFrameCount()` accepts a source up to
  and including `INT_MAX` frames (cluster new-p10-355), so `frames()` can reach `INT_MAX` and the sum is reachable.
- `src/gui/SampleSelectionView.cpp:79-88` — `setRange()` swaps and clamps to `[0, m_frames]`; fed a negative end it
  produces `[0, from)`, exactly the "selection jumps to the wrong range" the finding describes. Signed overflow is
  also undefined behaviour on its own.
- The fix: `src/gui/SampleEditorDialog.cpp:63-70` adds
  `int endOfLength(int from, int length, int frames)` returning
  `static_cast<int>(std::min<qint64>(static_cast<qint64>(from) + length, frames))`, used at `:191`. For every
  non-overflowing input the result is identical to the old `min(frames, from + length)`; only the wrapping case
  changes.

## Siblings and other callers checked

- The other two field handlers (`src/gui/SampleEditorDialog.cpp:188-189`) only move one edge; they add nothing and
  are unchanged.
- `syncFields()` (`:288-312`), `rangeText()` (`:314-323`) and `describe()` (`:325-340`) compute `to - from`
  (non-negative, at most `frames`) and `viewFrom() + viewFrames()` (`viewFrom` is clamped to `frames - viewFrames`
  at `src/gui/SampleSelectionView.cpp:115-121`), so neither can overflow.
- The other path into `setRange()` is `window.sample_editor` (`src/gui/ControlCommandsSampleEditor.cpp:70-78`): it
  takes `from` and `to` as integers bounded by the schema (`integerProperty(0, 2147483647)`, `:99-100`) and passes
  them straight to the dialog, with no length→end arithmetic. No change needed, and no control command is added or
  altered.
- `sample.edit_range` (what the buttons run) already takes `from`/`to`; it is untouched. The range is interface
  state and is not journalled (the command's own description says so), so undo behaviour is unchanged.
- No audio-thread code, no allocation, lock or log, is added: the new function is two arithmetic operations in a
  GUI slot.

## Regression test and test matrix

`tests/src/gui/SampleEditorDialogTest.cpp:485` — new case
`aLengthThatWouldOverflowTheEndClampsToTheSource()`, next to its sibling `typedValuesSetTheRange()`.

| Path | How it is driven | Assertion |
|---|---|---|
| Normal path | `length->setValue(1000)` after the widened value | the end is `4410 + 1000`, unchanged from before the fix |
| Overflow (failure) | `length->setMaximum(INT_MAX)`, then `length->setValue(INT_MAX)` with the range starting at 4410 | start stays 4410 and the end is the source's last frame (`Rate`), not a wrapped negative |
| Exhaustion of the field's contract | the value is the field's own maximum (`INT_MAX`), the widest a source of `INT_MAX` frames can offer | `setRange()` clamps; nothing is rejected or silently ignored |
| Reconfiguration | the same case re-reads the fields after `syncFields()` ran (the maximum returns to `frames()`), then sets a normal length | both directions still work |
| Audio thread | not reached: the dialog and the view are GUI-only; the case never starts the engine's render path | not applicable |
| Platform | standard C++ (`qint64`, `std::min`), no Qt-6-only API; Qt 5.15/MSVC build the same code | — |

Determinism seam: the source is the file's existing one-second `toneClip()`; the huge source is simulated by
widening the Length field's own maximum (`QSpinBox::setMaximum`, a public Qt API) to the value a source of
`INT_MAX` frames would give it (`src/gui/SampleEditorDialog.cpp:299`), because allocating 2^31 frames is not
possible in a test. No timer, sleep, event-loop wait or thread is involved; the assertion is on the two integers
`SampleSelectionView::from()/to()` immediately after the value change.

## Commands and exit codes (logs in the run's log folder, `.../new-p10-351.r1/logs`)

| Step | Command | EXIT | Log |
|---|---|---:|---|
| RED build | `cmake --build build --target zene SampleEditorDialogTest -j4` | 0 | `build-1.log` |
| RED test | `ctest -R SampleEditorDialogTest --output-on-failure` (from `build/tests`) | 8 | `test-1.log` — `FAIL! ... Actual (m_dialog->view()->from()): 0 / Expected (4410): 4410`, `Totals: 27 passed, 1 failed` |
| GREEN build | `cmake --build build --target zene SampleEditorDialogTest -j4` | 0 | `build-2.log` |
| GREEN test | `ctest -R SampleEditorDialogTest --output-on-failure` | 0 | `test-2.log` — `1/1 Test #477 ... Passed` |
| GREEN, one case | `./SampleEditorDialogTest aLengthThatWouldOverflowTheEndClampsToTheSource` | 0 | `test-2-direct.log` — `Totals: 3 passed, 0 failed` |
| Family build | `cmake --build build --target SampleEditorDocsTest -j4` | 0 | `build-3-family.log` |
| Family test | `ctest -R '^(SampleEditorDialogTest\|SampleEditorDocsTest)$' --output-on-failure` | 0 | `test-4-family.log` — `2/2 ... Passed` (`test-3-family.log` EXIT 8 was the same run before `SampleEditorDocsTest` was built: `Not Run`) |
| 4b save patch | `git diff -- src/gui/SampleEditorDialog.cpp > .../logs/fix.patch` | 0 | 28-line patch |
| 4b reverse | `git apply -R .../logs/fix.patch` | 0 | — |
| 4b reverse build | `cmake --build build --target zene SampleEditorDialogTest -j4` | 0 | `build-4.log` |
| 4b reverse test | `ctest -R SampleEditorDialogTest --output-on-failure` | 8 | `test-5-reverted.log` — the same `Actual 0 / Expected 4410` failure, `Totals: 27 passed, 1 failed` |
| 4b restore | `git apply .../logs/fix.patch` | 0 | — |
| 4b restore build | `cmake --build build --target zene SampleEditorDialogTest -j4` | 0 | `build-5.log` |
| 4b restore test | `ctest -R SampleEditorDialogTest --output-on-failure` | 0 | `test-6-restored.log` |
| Guards | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 | `gates-1.log` — aborts in `base_listings()`: the guard refuses `git ... checkout --detach` and the baseline cache is read-only (see Limitations) |
| Gate 1 | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| Gate 2 | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce.log` |
| Gate 3 | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| Gate 5 | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| Gate 6 | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| Gate 8 | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| Gate 4 (complexity) | `PATH=$TMPDIR/lizard-venv/bin:$PATH bash tests/complexity-gate.sh --check` | 0 | `gate-complexity-2.log` — `PASS (check mode: no regressions; baseline not written)`; neither changed file is listed |
| Gate 7 (file length) | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log` — `PASS` |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 <logs>/gui-drive.py <worktree> <worktree>/build/zene <logs>/gui` | 0 | `gui-harness-1.log` — 10 checks ok |
| GUI screenshot | `sha256sum gui/sample-editor-range.png` | 0 | `gui-sha256.txt` — `99aff27cd399c37d4daee4da5a770b4354e2b9ef9e2c2e3ce154ae409c6cfcb1`, 815x331, 25235 bytes |

All gates were run individually because the wrapper cannot run in this lane; `gates-manual-summary.log` holds their
eight exit codes in one file (0, 0, 0, 0, 0, 0, then complexity 2 before its declared dependency was available and 0
after, then 0).

### GUI harness

`window.sample_editor` was driven on a generated tone clip: the real dialog opened, the range was set to sample
frames 18900..37800 in the `samples` unit, and the reply was the dialog's own state
(`{"channels": 2, "clip": "clip-10", "end_text": "37800 smp", "frames": 75600, "from": 18900, "length": 18900,
"length_text": "18900 smp", "start_text": "18900 smp", "unit": "samples", "to": 37800, ...}`).
`window.screenshot` with `window: "active"` then rendered that dialog
(`gui/sample-editor-range.png`, sha256 above): the image shows the waveform with both selection handles and the
Start / End / Length fields reading `18900 smp`, `37800 smp`, `18900 smp`, the field whose endpoint this fix
computes.

## Files in the commit

- `src/gui/SampleEditorDialog.cpp` — `endOfLength()` and its one caller (the Length field's handler).
- `tests/src/gui/SampleEditorDialogTest.cpp` — the regression case.
- `tests/upstream-modifications.txt` — the registration line required for the changed inherited test file.
- `docs/qwen-fixes-2026-10/cluster-new-p10-351.md` — this report.

## Limitations

- `feature_check.py` cannot finish in this session, and the pre-submit check's `gates` row is the one FAIL it
  leaves (`submit-check-1.log`: 4 PASS, `FAIL gates (feature_check.py)`). The wrapper computes a baseline listing by
  checking the base commit out in `~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree` and caching a JSON beside
  it. That whole tree is mounted read-only for this session -
  `mount` shows `... on /home/kruzzzzy/.local/share/zene-bunny-fix type btrfs (ro,...)`, `touch
  ~/.local/share/zene-bunny-fix/qwen/.writetest` → `Read-only file system` - and the lane guard refuses the
  checkout it would run first: `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach
  3f0657056d...' is not allowed in a Bunny lane`. `feature_check.py` therefore exits 1 with
  `CalledProcessError: ... returned non-zero exit status 97` (`gates-1.log`). No lane can supply that cache, and
  rebuilding the wrapper elsewhere would be re-anchoring a gate, so it was not done. The eight gates it wraps were
  run directly instead (table above): all exit 0, and neither ratchet lists a file this branch changed
  (`gate-complexity-2.log` names no `SampleEditorDialog` line; `gate-file-length.log` reports `PASS`).
- The complexity gate needs `lizard`, which is not installed on this box and cannot be installed into the system
  Python (PEP 668). It was installed into a scratch virtualenv under `$TMPDIR` (`venv-lizard.log`: `Successfully
  installed lizard-1.26.1`) and that venv's `python3` was put first on `PATH` for the one gate run; the gate script
  itself is unmodified.

## Other findings

- `src/gui/SampleSelectionView.cpp:132-137` (`zoomToSelection()`) computes `to() - from() + 2 * pad` in `int`,
  where `pad` is `(to() - from()) / 20`. On a source whose selection is longer than about `INT_MAX / 1.1` frames
  that sum can overflow. Same class of defect, different symptom (the view's zoom, not the selection's end), and no
  user-ranged regression can reach it in the editor's tests, so it is left for its own job rather than fixed here.
- `src/gui/SampleEditorDialog.cpp:325-340` (`describe()`) reports `length` as `to - from`; that is safe today
  because both are clamped to `frames() <= INT_MAX`, but it is the same "two frame counts" shape worth keeping in
  mind if `frames()` ever becomes a 64-bit count.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** RED before the
  fix: `test-1.log` EXIT=8, `Actual (m_dialog->view()->from()): 0` against `Expected (4410)`. The 4b reverse run on
  the patch-reverted product file: `git apply -R fix.patch` EXIT=0, `build-4.log` EXIT=0, `test-5-reverted.log`
  EXIT=8 with the identical failure. Restored: `git apply fix.patch` EXIT=0, `build-5.log` EXIT=0,
  `test-6-restored.log` EXIT=0.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It sets one `QSpinBox` value and reads two
  integers straight out of the view; the "huge source" is the field's own maximum widened with
  `QSpinBox::setMaximum`, not a timer or a synthetic event. No `QTest::qWait`, sleep, thread or clock is used.
- **The fix is at the cause and complete.** The cause is the `int` sum at the old `:191`; it is now
  `qint64` in `endOfLength()` (`:63-70`) and clamped before narrowing. Every caller and sibling is listed above:
  the start/end handlers add nothing, `syncFields`/`rangeText`/`describe` only subtract or add clamps,
  `window.sample_editor` takes `from`/`to` directly, and `SampleSelectionView::setRange` still clamps. No header
  declaration changed, so no extra target needed rebuilding beyond `zene` and the two test targets.
- **No collateral damage.** No saved data, project format, journal, undo step or control command changes: the
  range is interface state and `sample.edit_range` is untouched. The fix adds no limit at all — it only stops a
  sum from wrapping, and every input that did not overflow keeps its exact previous endpoint (`length->setValue
  (1000)` in the new case, and the existing `typedValuesSetTheRange` case, still pass).
- **This verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so the code-or-contract evidence item does not
  apply; the decision's evidence is in "Evidence in the product files" above, and the observed RED failure is the
  reproduction (the wrapped endpoint collapsed the selection to `[0, 4410)`).
- **Completion check (`submit_check.py new-p10-351`, `submit-check-1.log`, EXIT 1).** PASS on commits, working
  tree, report and changed tests. The single FAIL is the `gates (feature_check.py)` row, and its cause is the
  read-only `~/.local/share/zene-bunny-fix` mount plus the lane guard's refusal of the baseline checkout, both
  quoted with their commands in "Limitations". Every gate that row wraps was run in this session and exited 0
  (`gates-manual-summary.log`), with the ratchet logs checked for new items in the two files this branch changed.
  Nothing in the product code, the test or the registration is outstanding.
