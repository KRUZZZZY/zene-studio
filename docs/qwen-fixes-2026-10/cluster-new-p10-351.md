FIXED

# Cluster new-p10-351: the sample editor's Length field can overflow the range's endpoint

The finding is **REAL**. The dialog's Length field moved the range's end with
`std::min(m_view->frames(), m_view->from() + v)` - two `int` frame counts added before the clamp. Both operands are
legitimate on a long source (the field's own maximum *is* the source's frame count), so their sum can pass
`INT_MAX`, wrap negative, and `setRange()` then selects `[0, from)` instead of clamping to the source. The sum is
formed in `qint64` now, clamped there, and narrowed back.

## The synthetic seam, stated plainly

The Length field's own maximum is widened to `INT_MAX` with `QSpinBox::setMaximum` instead of allocating a source
of more than `INT_MAX / 2` frames (several gigabytes). That is not an invented state: the product sets that
maximum to the source's frame count on every selection change (`src/gui/SampleEditorDialog.cpp:299`,
`field->setRange(0, m_view->frames())`), so a source of `INT_MAX` frames hands the field exactly that maximum. The
widened maximum is a test seam - no product code reads it, and nothing outside the test sets it.

## Evidence in the product files

- `src/gui/SampleEditorDialog.cpp:191` - the Length handler. Before this fix the line was
  `[this](int v) { m_view->setRange(m_view->from(), std::min(m_view->frames(), m_view->from() + v)); }`
  (read back at `:183` after the fix was reversed this session); the finding's historical line 130 is this
  connection, moved by the intervening commits.
- `src/gui/SampleEditorDialog.cpp:299` - `syncFields()` sets every range field's maximum to the source's frame
  count, and `:293` (`m_length->setLengthStart(from)`) makes the Length field measure from the range's start. So
  `from` and `v` are both in `[0, frames]`, and an in-contract pair with `from + v > INT_MAX` exists as soon as the
  source has more than `INT_MAX / 2` frames (about 6.8 hours at 44.1 kHz).
- `include/SampleEditorDialog.h:62-71` - `sampleeditor::detail::representableFrameCount()` accepts a source up to
  and including `INT_MAX` frames (cluster new-p10-355), so `frames()` can reach `INT_MAX` and the sum is reachable.
- `src/gui/SampleSelectionView.cpp:79-88` - `setRange()` swaps and clamps to `[0, m_frames]`; fed a negative end it
  produces `[0, from)`, exactly the "selection jumps to the wrong range" the finding describes. A signed `int`
  overflow is also undefined behaviour on its own.
- The fix: `src/gui/SampleEditorDialog.cpp:64-70` adds
  `int endOfLength(int from, int length, int frames)` returning
  `static_cast<int>(std::min<qint64>(static_cast<qint64>(from) + length, frames))`, used at `:191`. For every
  non-overflowing input the result is identical to the old `min(frames, from + length)`; only the wrapping case
  changes.

## Visual evidence: the red/green pair, which is the behaviour proof

Both images come from the same case, the same one-second fixture and the same Length edit
(`setMaximum(INT_MAX)` then `setValue(INT_MAX)` with the range starting at 4410); only the product file differs
(`git apply -R fix.patch` versus `git apply fix.patch`). The capture sits between the edit and the assertions
(`tests/src/gui/SampleEditorDialogTest.cpp:495-504`), so the rejected build renders the wrapped range as well.

| Image (`new-p10-351.r4/logs/`) | Build | Fields as rendered | sha256 | Test |
|---|---|---|---|---|
| `evidence-red/sample-editor-length-overflow.png` | product fix reversed | Start **0 smp**, End **4410 smp**, Length **4410 smp** - the wrapped endpoint collapsed the selection to `[0, 4410)` | `981618b41d38762ffd48c8d0b2d0e65fe6156b963d8d9e82e599e8647c90216f` | EXIT 8, `Actual (from()): 0` / `Expected: 4410` |
| `evidence-green/sample-editor-length-overflow.png` | fix in place | Start **4410 smp**, End **44100 smp**, Length **39690 smp** - the end clamped to the source's last frame | `92f0a88fa94b3697a01d86c2acf14c194e3d3f3578e35894c7775550c63e8c1a` | EXIT 0 |

Read side by side, the pair is the bug: the same edit leaves the selection at frames 0-4410 in the rejected build
and at 4410-44100 in the fixed one, and each image's waveform shows exactly that selection between its handles.

## Render check of the GUI entry point (not the behaviour proof)

`window.sample_editor` opens the real dialog on a generated tone clip; the driver sets the range in sample frames
and `window.screenshot` with `window: "active"` renders it. Ten checks held and the image is
`gui/sample-editor-range.png`, 815x331, sha256 `99aff27cd399c37d4daee4da5a770b4354e2b9ef9e2c2e3ce154ae409c6cfcb1`.
It shows the dialog, its Start / End / Length fields and the selection - an ordinary range, because no socket
command can type into a field.

Why no socket driver can reach the Length handler: `window.sample_editor`'s arguments are
`clip`/`from`/`to`/`unit`/`zoom` (`src/gui/ControlCommandsSampleEditor.cpp:99-103`) and its handler passes `from`
and `to` straight to `SampleSelectionView::setRange` (`:71-78`). The Length field is filled from the selection by
`syncFields()` (`src/gui/SampleEditorDialog.cpp:294-301`), so its value→end arithmetic runs only when a person
types or steps the field. Adding a `length` argument to that command would change its recorded `args_schema` in
`tools/mcp-zene-control/zene_control/commands_snapshot.json` - the ControlCommandsSnapshot canary - and a bug fix
must not move it. The handler's own rendered proof is therefore the red/green pair above.

## Regression test and test matrix

`tests/src/gui/SampleEditorDialogTest.cpp:485` - `aLengthThatWouldOverflowTheEndClampsToTheSource()`, next to its
sibling `typedValuesSetTheRange()`.

| Path | How it is driven | Assertion |
|---|---|---|
| Normal path | `length->setValue(1000)` after the widened value | the end is `4410 + 1000`, unchanged from before the fix |
| Overflow (failure) | `length->setMaximum(INT_MAX)`, then `length->setValue(INT_MAX)` with the range starting at 4410 | start stays 4410 and the end is the source's last frame (`Rate`), not a wrapped negative |
| Exhaustion of the field's contract | the value is the field's own maximum (`INT_MAX`), the widest a source of `INT_MAX` frames can offer | `setRange()` clamps; nothing is rejected or silently ignored |
| Reconfiguration | the same case re-reads the fields after `syncFields()` ran (the maximum returns to `frames()`), then sets a normal length | both directions still work |
| Evidence capture | `ZENE_EVIDENCE_DIR` set: `m_dialog->grab().save(...)` before the assertions (the `TouchLayoutTest` `qEnvironmentVariable` convention) | the image shows the rendered range; unset, the case behaves exactly as before |
| Audio thread | not reached: the dialog and the view are GUI-only; the case never starts the engine's render path | not applicable |
| Platform | standard C++ (`qint64`, `std::min`), no Qt-6-only API; Qt 5.15/MSVC build the same code | - |

Determinism: the source is the file's existing one-second `toneClip()`, the "huge source" is the widened field
maximum, and the assertion reads the two integers `SampleSelectionView::from()/to()` immediately after the value
change. No timer, sleep, thread or event-loop wait; the capture's `processEvents()` is a single-threaded flush
before `grab()`, and its result is not asserted on.

## Commands and exit codes (this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-351.r4/logs`. The product change is the committed
hunk `ff85432b36`, so the patch is taken from that commit (`git diff` with no revision is empty).

| Step | Command | EXIT | Log / result |
|---|---|---:|---|
| Patch | `git diff ff85432b36^ ff85432b36 -- src/gui/SampleEditorDialog.cpp > .../logs/fix.patch` | 0 | `fix.patch`, the product hunk only |
| RED, reverse | `git apply -R .../logs/fix.patch` | 0 | `:183` reads `std::min(m_view->frames(), m_view->from() + v)` again |
| RED build | `cmake --build build --target zene SampleEditorDialogTest -j4` | 0 | `build-1-red.log` |
| RED test | `ctest -R SampleEditorDialogTest --output-on-failure` with `ZENE_EVIDENCE_DIR=.../evidence-red` (in `build/tests`) | **8** | `test-1-red.log`: `FAIL! ... Actual (m_dialog->view()->from()): 0 / Expected (4410): 4410 / Loc: [../../tests/src/gui/SampleEditorDialogTest.cpp(505)]`; red image 19811 bytes |
| GREEN, restore | `git apply .../logs/fix.patch` | 0 | `git status --porcelain` empty afterwards (0 lines) |
| GREEN build | `cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest -j4` | 0 | `build-2-green.log` |
| GREEN test | `ctest -R '^(SampleEditorDialogTest\|SampleEditorDocsTest)$' --output-on-failure` with `ZENE_EVIDENCE_DIR=.../evidence-green` | 0 | `test-2-green.log`: both tests `Passed`, `100% tests passed out of 2`; green image 20324 bytes |
| Image hashes | `sha256sum evidence-{red,green}/sample-editor-length-overflow.png` | 0 | `evidence-sha256.txt` (hashes in the table above) |
| Render check | `QT_QPA_PLATFORM=offscreen python3 .../logs/gui-drive.py <worktree> <worktree>/build/zene .../logs/gui` | 0 | `gui-render-check.log`, every check ok |
| Render image hash | `sha256sum gui/sample-editor-range.png` | 0 | `gui-sha256.txt` |
| Gate wrapper | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **1** | `gates-1-wrapper.log`: `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 3f0657056d...' is not allowed in a Bunny lane`, then `CalledProcessError ... 97` |
| Gate 1 | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| Gate 2 | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce.log` |
| Gate 3 | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| Gate 4 | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| Gate 5 | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| Gate 6 | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| Gate 7 (complexity) | `PATH=<scratch venv>/bin:$PATH bash tests/complexity-gate.sh --check` | 0 | `gate-complexity.log`: `PASS (check mode: no regressions; baseline not written)`; no `SampleEditorDialog` line |
| Gate 8 (file length) | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log`: `PASS` |

All eight exit codes are in `gates-manual-summary.log` in one file. The complexity gate needs `lizard`, which the
system Python cannot install (PEP 668) and which is not installed on this box; the scratch virtualenv of this run
(`~/.config/kads/zene/state/runs/new-p10-351.r1/tmp/lizard-venv`) has it, and only its `bin` was put first on
`PATH` for that one run - the gate exited 0 with it, which shows the import worked. The gate script is unmodified.

## Branch history, and why this round exists

The round-3 send-back was a manifest problem, not a code one: `proof.json` named `b55546a2b6`, and by the time the
check ran the branch had been rewound to `be24339978`, so that commit was no longer in `HEAD` (it is still in the
object database as a dangling commit). The product fix (`ff85432b36`) and the test capture (`be24339978`) are
untouched and in `HEAD`; this round re-proves the pair from scratch in `new-p10-351.r4` and re-creates the report
as a fresh commit on the current `HEAD`, and the manifest names that commit (`git rev-parse HEAD` at the end of the
session). No product code changed between `ff85432b36` and `HEAD` (`git diff --stat ff85432b36..HEAD -- src/` is
empty).

## Files in the commit

- `src/gui/SampleEditorDialog.cpp` - `endOfLength()` and its one caller (the Length field's handler; `ff85432b36`).
- `tests/src/gui/SampleEditorDialogTest.cpp` - the regression case and its env-gated capture (`ff85432b36`, `be24339978`).
- `tests/upstream-modifications.txt` - the registration line for the changed inherited test file (`ff85432b36`).
- `docs/qwen-fixes-2026-10/cluster-new-p10-351.md` - this report (this commit).

## Limitations

- `feature_check.py` cannot finish in this lane, and the pre-submit check's `gates` row is the one FAIL it leaves.
  It computes a baseline listing by checking the base commit out in
  `~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree` and caching a JSON beside it (`feature_check.py:52-63`).
  That whole tree is mounted read-only (`touch ~/.local/share/zene-bunny-fix/qwen/.writetest` -> `Read-only file
  system`) and the lane guard refuses the checkout it would run first, so it exits 1 in `base_listings()` before
  running a gate (`gates-1-wrapper.log`). Rewriting the wrapper would re-anchor a gate, so the eight gates it wraps
  were run directly: all exit 0, and neither ratchet lists a file this branch changed.
- Local TSan does not run on this box; the change is arithmetic in a GUI slot and adds no shared state, so there is
  no concurrency path to reason about.

## Other findings

- `src/gui/SampleSelectionView.cpp:132-137` (`zoomToSelection()`) computes `to() - from() + 2 * pad` in `int`,
  where `pad` is `(to() - from()) / 20`. On a source whose selection is longer than about `INT_MAX / 1.1` frames
  that sum can overflow. Same class of defect, different symptom (the view's zoom, not the selection's end), so it
  is left for its own job rather than fixed here.
- `src/gui/SampleEditorDialog.cpp:325-340` (`describe()`) reports `length` as `to - from`; safe today because both
  are clamped to `frames() <= INT_MAX`, but it is the same "two frame counts" shape worth keeping in mind if
  `frames()` becomes a 64-bit count.
- The branch was rewound between rounds (see "Branch history"); the round-2 report commit was dropped, and an
  uncommitted copy of the capture block was once restored by another session as a "stray hunk". Both are
  re-created here and committed, so `git status` is clean and every artifact the manifest names is committed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** This session:
  `git apply -R fix.patch` EXIT 0, `build-1-red.log` EXIT 0, `test-1-red.log` EXIT 8 with
  `Actual (m_dialog->view()->from()): 0` against `Expected (4410)` at
  `tests/src/gui/SampleEditorDialogTest.cpp(505)`. Restored: `git apply fix.patch` EXIT 0 (worktree clean),
  `build-2-green.log` EXIT 0, `test-2-green.log` EXIT 0 with both sample-editor tests `Passed`.
- **The screenshot shows the Length edit that triggers the overflow and the clamped result.** The pair in "Visual
  evidence" is rendered by the case itself, after `setMaximum(INT_MAX)` + `setValue(INT_MAX)` and before the
  assertions: Start 0 / End 4410 / Length 4410 without the fix against Start 4410 / End 44100 / Length 39690 with
  it. The socket render check is labelled as a render check only and is not presented as behaviour proof.
- **The test is deterministic: no wall-clock timing, sleeps or races.** One `QSpinBox` value through public Qt
  API, two integers read back from the view, and an optional `grab().save()` whose result is not asserted on. No
  `QTest::qWait`, sleep, thread or clock.
- **The fix is at the cause and complete.** The cause was the `int` sum at the old `:191`/`:183`; it is now formed
  in `qint64` inside `endOfLength()` (`:64-70`) and clamped there before narrowing. Siblings: the start/end
  handlers add nothing, `syncFields`/`rangeText`/`describe` only subtract or add clamps, `window.sample_editor`
  takes `from`/`to` directly (`src/gui/ControlCommandsSampleEditor.cpp:71-78`), and
  `SampleSelectionView::setRange` still clamps. No header declaration changed.
- **No collateral damage.** No saved data, project format, journal, undo step or control command changes: the range
  is interface state and `sample.edit_range` is untouched. The fix adds no limit at all; every input that did not
  overflow keeps its exact previous endpoint (the `length->setValue(1000)` leg and the existing
  `typedValuesSetTheRange` case still pass). The capture is inert unless `ZENE_EVIDENCE_DIR` is set.
- **The manifest commit is a commit of this branch.** Round 3 was sent back because `proof.json` named
  `b55546a2b6`, which the rewind left out of `HEAD`; this round writes the manifest after the final commit and
  names that commit, and `git merge-base --is-ancestor <manifest commit> HEAD` is checked at the end.
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so the code-or-contract item does not apply; the
  decision's evidence is in "Evidence in the product files", and the RED image plus the RED assertion are the
  reproduction.
- **Completion check (`submit_check.py <worktree> new-p10-351`).** PASS on `commits on the branch`, `working tree
  clean`, `report ...` and `tests added or changed`; the only FAIL is `gates (feature_check.py)`, whose cause is the
  read-only `~/.local/share/zene-bunny-fix` mount plus the lane guard's refusal of the baseline checkout, quoted
  with its command in Limitations. Every gate that row wraps was run in this session and exited 0
  (`gates-manual-summary.log`); nothing else in the check is outstanding.
