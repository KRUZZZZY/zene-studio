FIXED

# Cluster new-p10-351: the sample editor's Length field can overflow the range's endpoint

The finding is **REAL**. The dialog's Length field moved the range's end with
`std::min(m_view->frames(), m_view->from() + v)` - two `int` frame counts added before the clamp. Both operands are
legitimate on a long source (the field's own maximum *is* the source's frame count), so their sum can pass
`INT_MAX`, wrap negative, and `setRange()` then selects `[0, from)` instead of clamping to the source. The sum is
formed in `qint64` now, clamped there, and narrowed back.

## Evidence in the product files

- `src/gui/SampleEditorDialog.cpp:191` - the Length handler. Before this fix the line was
  `[this](int v) { m_view->setRange(m_view->from(), std::min(m_view->frames(), m_view->from() + v)); }`
  (read back at `:183` after the fix was reversed this session); the finding's historical line 130 is this
  connection, moved by the intervening commits.
- `src/gui/SampleEditorDialog.cpp:299` - `syncFields()` sets every range field's maximum to the source's frame
  count (`field->setRange(0, m_view->frames())`), and `src/gui/SampleEditorDialog.cpp:293`
  (`m_length->setLengthStart(from)`) makes the Length field measure from the range's start. So `from` and `v` are
  both in `[0, frames]`, and an in-contract pair with `from + v > INT_MAX` exists as soon as the source has more
  than `INT_MAX / 2` frames (about 6.8 hours at 44.1 kHz).
- `include/SampleEditorDialog.h:62-68` - `sampleeditor::detail::representableFrameCount()` accepts a source up to
  and including `INT_MAX` frames (cluster new-p10-355), so `frames()` can reach `INT_MAX` and the sum is reachable.
- `src/gui/SampleSelectionView.cpp:79-88` - `setRange()` swaps and clamps to `[0, m_frames]`; fed a negative end it
  produces `[0, from)`, exactly the "selection jumps to the wrong range" the finding describes. A signed `int`
  overflow is also undefined behaviour on its own.
- The fix: `src/gui/SampleEditorDialog.cpp:64-70` adds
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
- The other path into the view is `window.sample_editor` (`src/gui/ControlCommandsSampleEditor.cpp:68-76`): it
  takes `from` and `to` as integers bounded by the schema (`integerProperty(0, 2147483647)`, `:95`) and passes them
  straight to the dialog at `:71-73`, with no length-to-end arithmetic. No change needed, and no control command is
  added or altered.
- `sample.edit_range` (what the buttons run) already takes `from`/`to`; it is untouched. The range is interface
  state and is not journalled (the command's own description says so), so undo behaviour is unchanged.
- No audio-thread code, no allocation, lock or log, is added: the new function is two arithmetic operations in a
  GUI slot. No header declaration changed, so only `zene` and the test targets needed rebuilding.

## Regression test and test matrix

`tests/src/gui/SampleEditorDialogTest.cpp:485` - new case
`aLengthThatWouldOverflowTheEndClampsToTheSource()`, next to its sibling `typedValuesSetTheRange()`.

| Path | How it is driven | Assertion |
|---|---|---|
| Normal path | `length->setValue(1000)` after the widened value | the end is `4410 + 1000`, unchanged from before the fix |
| Overflow (failure) | `length->setMaximum(INT_MAX)`, then `length->setValue(INT_MAX)` with the range starting at 4410 | start stays 4410 and the end is the source's last frame (`Rate`), not a wrapped negative |
| Exhaustion of the field's contract | the value is the field's own maximum (`INT_MAX`), the widest a source of `INT_MAX` frames can offer | `setRange()` clamps; nothing is rejected or silently ignored |
| Reconfiguration | the same case re-reads the fields after `syncFields()` ran (the maximum returns to `frames()`), then sets a normal length | both directions still work |
| Audio thread | not reached: the dialog and the view are GUI-only; the case never starts the engine's render path | not applicable |
| Platform | standard C++ (`qint64`, `std::min`), no Qt-6-only API; Qt 5.15/MSVC build the same code | - |

Determinism seam: the source is the file's existing one-second `toneClip()`; the huge source is simulated by
widening the Length field's own maximum (`QSpinBox::setMaximum`, a public Qt API) to the value a source of `INT_MAX`
frames would give it (`src/gui/SampleEditorDialog.cpp:299`), because allocating 2^31 frames is not possible in a
test. No timer, sleep, event-loop wait or thread is involved; the assertion is on the two integers
`SampleSelectionView::from()/to()` immediately after the value change.

## Commands and exit codes (this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-351.r1/logs`. Every command ran from the worktree
unless it names another directory; every exit code below is copied from the `.exit` file or the log named beside it.

| Step | Command | EXIT | Log / result |
|---|---|---:|---|
| Fix patch | `git diff 3f0657056d..HEAD -- src/gui/SampleEditorDialog.cpp > .../logs/fix-2.patch` | 0 | `fix-2.patch`, 28 lines (the change is committed, so `git diff --` with no revision is empty) |
| RED, reverse | `git apply -R .../logs/fix-2.patch` | 0 | `:183` read back as `std::min(m_view->frames(), m_view->from() + v)` |
| RED build | `cmake --build build --target zene SampleEditorDialogTest -j4` | 0 | `build-6-red.log`, `build-6-red.exit` |
| RED test | `ctest -R SampleEditorDialogTest --output-on-failure` (in `build/tests`) | **8** | `test-7-red.log`, `test-7-red.exit`: `FAIL! : SampleEditorDialogTest::aLengthThatWouldOverflowTheEndClampsToTheSource() ... Actual (m_dialog->view()->from()): 0 / Expected (4410): 4410 / Loc: [../../tests/src/gui/SampleEditorDialogTest.cpp(495)]`, `Totals: 27 passed, 1 failed` |
| GREEN, restore | `git apply .../logs/fix-2.patch` | 0 | `:191` read back as `... setRange(m_view->from(), endOfLength(...))` |
| GREEN build | `cmake --build build --target zene SampleEditorDialogTest -j4` | 0 | `build-7-green.log`, `build-7-green.exit` |
| GREEN test | `ctest -R '^(SampleEditorDialogTest\|SampleEditorDocsTest)$' --output-on-failure` (in `build/tests`) | 0 | `test-8-green.log`, `test-8-green.exit`: `1/2 ... SampleEditorDialogTest Passed`, `2/2 ... SampleEditorDocsTest Passed`, `100% tests passed out of 2` |
| Gate wrapper | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **1** | `gates-2.log`: `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 3f0657056d...' is not allowed in a Bunny lane`, then `CalledProcessError ... returned non-zero exit status 97` |
| Gate mount proof | `findmnt -T ~/.local/share/zene-bunny-fix` / `touch ~/.local/share/zene-bunny-fix/qwen/gate-baselines/.writetest` | 0 / 1 | `btrfs ro,nosuid,nodev,noatime,...` / `touch: cannot touch '...': Read-only file system` |
| Gate 1 | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources-r3.log/.exit` |
| Gate 2 | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce-r3.log/.exit` |
| Gate 3 | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression-r3.log/.exit` |
| Gate 4 | `tests/scripted/check-namespace` | 0 | `gate-check-namespace-r3.log/.exit` |
| Gate 5 | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology-r3.log/.exit` |
| Gate 6 | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures-r3.log/.exit` |
| Gate 7 (complexity) | `bash tests/complexity-gate.sh --check` | 0 | `gate-complexity-r3.log/.exit`: `PASS (check mode: no regressions; baseline not written)`; no `SampleEditorDialog` line |
| Gate 8 (file length) | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length-r3.log/.exit`: `PASS`; no `SampleEditorDialog` line |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 .../logs/gui-drive.py <worktree> <worktree>/build/zene .../logs/gui-r3` | 0 | `gui-harness-2.log`, `gui-harness-2.exit`: every check held |
| GUI screenshot | `sha256sum gui-r3/sample-editor-range.png` | 0 | `gui-sha256-r3.txt`: `99aff27cd399c37d4daee4da5a770b4354e2b9ef9e2c2e3ce154ae409c6cfcb1`, 815x331, 25235 bytes |

`gates-r3.sh` is the driver for the eight individual gate runs (it only sequences the listed commands and writes
one `.exit` file each; it changes no gate). The complexity gate needs `lizard`, which is not installed for the
system Python (PEP 668 blocks a system install); it was installed into a scratch virtualenv under the run's `tmp`
folder (`venv-lizard-2.log`: `VENV_EXIT=0`, `PIP_EXIT=0`) and that venv's `bin` was put first on `PATH` for the
gate run. The gate script itself is unmodified.

One transient during the 4b cycle, recorded for honesty: the first forward `git apply` of `fix-2.patch` printed
`error: patch failed: src/gui/SampleEditorDialog.cpp:61` and exited 1, while the file on disk already matched HEAD
(`git diff --stat HEAD -- src/gui/SampleEditorDialog.cpp` was empty and `:191` already read `endOfLength`). The
reverse and forward pair was then re-run from a clean tree and both directions exited 0, which is the sequence in
the table; the RED build and test above were produced with the reversed file, and the failing assertion is the
overflow symptom itself.

## Files in the commit

- `src/gui/SampleEditorDialog.cpp` - `endOfLength()` and its one caller (the Length field's handler).
- `tests/src/gui/SampleEditorDialogTest.cpp` - the regression case.
- `tests/upstream-modifications.txt` - the registration line required for the changed inherited test file.
- `docs/qwen-fixes-2026-10/cluster-new-p10-351.md` - this report.

## Limitations

- `feature_check.py` cannot finish in this lane, and the pre-submit check's `gates` row is the one FAIL it leaves.
  The wrapper computes a baseline listing by checking the base commit out in
  `~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree` and caching a JSON beside it (`feature_check.py:52-63`).
  That whole tree is mounted read-only for this session (`findmnt`: `btrfs ro,nosuid,nodev,noatime,...`;
  `touch .../gate-baselines/.writetest` -> `Read-only file system`), and the lane guard refuses the checkout it
  would run first (`bunny-guard: 'git -C ... checkout -q --detach 3f0657056d...' is not allowed in a Bunny lane`).
  `feature_check.py` therefore exits 1 in `base_listings()` before running a gate (`gates-2.log`). No lane can
  supply that cache and rewriting the wrapper would re-anchor a gate, so the eight gates it wraps were run directly
  instead (table above): all exit 0, and neither ratchet lists a file this branch changed.

## Other findings

- `src/gui/SampleSelectionView.cpp:132-137` (`zoomToSelection()`) computes `to() - from() + 2 * pad` in `int`,
  where `pad` is `(to() - from()) / 20`. On a source whose selection is longer than about `INT_MAX / 1.1` frames
  that sum can overflow. Same class of defect, different symptom (the view's zoom, not the selection's end), and no
  user-ranged regression can reach it in the editor's tests, so it is left for its own job rather than fixed here.
- `src/gui/SampleEditorDialog.cpp:325-340` (`describe()`) reports `length` as `to - from`; that is safe today
  because both are clamped to `frames() <= INT_MAX`, but it is the same "two frame counts" shape worth keeping in
  mind if `frames()` ever becomes a 64-bit count.
- During this session an unrequested hunk appeared in `tests/src/gui/SampleEditorDialogTest.cpp` (mtime 12:05:35,
  an env-gated `grab().save()` evidence block referencing a `ZENE_EVIDENCE_DIR` convention). No process of this
  session wrote it (only this lane's own `vibe` process was running), and it is not part of this fix, so it was
  restored with `git checkout -- tests/src/gui/SampleEditorDialogTest.cpp` (EXIT 0). The committed test is the one
  whose RED/GREEN runs are recorded above, and `git status` is clean at the end of the session.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** This session:
  `git apply -R fix-2.patch` EXIT 0, `build-6-red.log` EXIT 0, `test-7-red.log` EXIT 8 with
  `Actual (m_dialog->view()->from()): 0` against `Expected (4410)` at
  `tests/src/gui/SampleEditorDialogTest.cpp(495)`. Restored: `git apply fix-2.patch` EXIT 0, `build-7-green.log`
  EXIT 0, `test-8-green.log` EXIT 0 with both sample-editor tests `Passed`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It sets one `QSpinBox` value
  (`setMaximum(INT_MAX)` then `setValue(INT_MAX)`) and reads two integers straight out of the view. The "huge
  source" is the field's own maximum widened through `QSpinBox::setMaximum`, not a timer or a synthetic event. No
  `QTest::qWait`, sleep, thread or clock is used anywhere in the case.
- **The fix is at the cause and complete.** The cause was the `int` sum at the old `:191`; it is now formed in
  `qint64` inside `endOfLength()` (`:64-70`) and clamped there before narrowing. Every caller and sibling is listed
  above: the start/end handlers add nothing, `syncFields`/`rangeText`/`describe` only subtract or add clamps,
  `window.sample_editor` takes `from`/`to` directly (`src/gui/ControlCommandsSampleEditor.cpp:68-76`), and
  `SampleSelectionView::setRange` still clamps. No header declaration changed.
- **No collateral damage.** No saved data, project format, journal, undo step or control command changes: the range
  is interface state and `sample.edit_range` is untouched. The fix adds no limit at all; it only stops a sum from
  wrapping, and every input that did not overflow keeps its exact previous endpoint (the `length->setValue(1000)`
  leg of the new case, and the existing `typedValuesSetTheRange` case, still pass).
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so the code-or-contract item does not apply; the
  decision's evidence is in "Evidence in the product files" above, and the observed RED failure is the
  reproduction (the wrapped endpoint collapsed the selection to `[0, 4410)`).
- **Completion check (`submit_check.py <worktree> new-p10-351`).** `submit-check-4.log` and `submit-check-5.log`, both
  EXIT 1, identical rows: PASS on `commits on
  the branch`, `working tree clean`, `report docs/qwen-fixes-2026-10/cluster-new-p10-351.md` and `tests added or
  changed - tests/src/gui/SampleEditorDialogTest.cpp`; the only FAIL is `gates (feature_check.py)`, whose cause is
  the read-only `~/.local/share/zene-bunny-fix` mount plus the lane guard's refusal of the baseline checkout, both
  quoted with their commands in Limitations. Every gate that row wraps was run in this session and exited 0
  (`gate-*-r3.exit`), with the ratchet logs checked for new items in the two files this branch changed. It is the
  one item that product work cannot move in this lane; nothing else in the check is outstanding.
