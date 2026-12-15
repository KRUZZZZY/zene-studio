FIXED

new-p23-72: FIXED

## The bug and the decision

REAL. `CrossfadeEditorDialog::overlap()` computed the shared span as `min(outEnd, inEnd) - inStart`, which is only the
intersection when `out` starts no later than `in`:

- Before: `src/gui/CrossfadeEditorDialog.cpp:259`
  `return std::max(0, std::min(m_out->endPosition().getTicks(), m_in->endPosition().getTicks()) - m_in->startPosition().getTicks());`
- After: `src/gui/CrossfadeEditorDialog.cpp:256-263`
  `std::max(0, std::min(outEnd, inEnd) - std::max(outStart, inStart))` - the later start to the earlier end, clamped at 0.

Why this is a defect and not just an unenforced precondition:

- `overlap()`'s own contract is order-free: `include/CrossfadeEditorDialog.h:96` says "The ticks the two clips share".
  The claimed value is a symmetric property, the implementation was not.
- The number is what the dialog says the pair shares and what it defaults BOTH ramp lengths to when neither clip has a
  ramp yet (`src/gui/CrossfadeEditorDialog.cpp:286-287` via `sideOf`, and the summary line at
  `src/gui/CrossfadeEditorDialog.cpp:292`). Constructed with `out` starting after `in`, it reported 192 ticks of overlap
  for clips that share 48, put 192-tick ramps in both spin boxes, and then Apply hands those to `clip.crossfade`, whose
  own handler computes the SAME pair of clips as `min(outEnd, inEnd) - max(outStart, inStart)`
  (`src/core/ControlCommandsClipEdits.cpp:536-546`) - 48 - and refuses the 192-tick request through
  `checkFadesFit` (`src/core/ControlCommandsClipEdits.cpp:249-265`). The editor and the command it drives disagreed
  about the same two clips.
- `openFor()` sorts (`src/gui/CrossfadeEditorDialog.cpp:205`), so the product's context-menu path never triggers it; the
  constructor is public and `LMMS_EXPORT`ed, is what the tests and any embedder call directly, and the reversed order
  was the finding's stated trigger. The fix is the finding's, and is a no-op on the documented out-first order.

Regression: `tests/src/gui/CrossfadeEditorTest.cpp:301` `clipsInReverseOrderReportTheTicksTheyShare` builds the editor
on `m_second` (out, ticks 144..336) with `m_first` (in, ticks 0..192), i.e. out starts after in. It asserts
`overlap() == 48` (line 330), both default side lengths 48, the summary line "48 ticks", and then shrinks the earlier
clip so the two stop sharing ticks and asserts `overlap() == 0`. Positions and clip edits are captured and restored, so
the slot is independent of test order.

RED (product change reverted) - `logs/016-test-red-final.log`:

```
FAIL!  : CrossfadeEditorTest::clipsInReverseOrderReportTheTicksTheyShare() Compared values are not the same
   Actual   (dialog.overlap()): 192
   Expected (48)              : 48
   Loc: [../../tests/src/gui/CrossfadeEditorTest.cpp(330)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 2227ms
EXIT=1
```

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-72.r1/logs`. Builds/tests run in the worktree,
`ctest` and the test binary from `build/tests`.

| # | Command | EXIT | Log |
| --- | --- | ---: | --- |
| build | `cmake --build build --target CrossfadeEditorTest -j4` (RED, test added, no fix yet) | 0 | `001-build-red.log` |
| RED | `QT_QPA_PLATFORM=offscreen ./CrossfadeEditorTest clipsInReverseOrderReportTheTicksTheyShare` | 1 | `002-test-red.log` (actual 192, expected 48) |
| build | `cmake --build build --target zene CrossfadeEditorTest -j4` (fix applied) | 0 | `003-build-green.log` |
| GREEN | same test | 0 | `004-test-green.log` (3 passed) |
| family | `ctest -R '^CrossfadeEditorTest$' --output-on-failure` | 0 | `005-ctest-family.log` (1/1) |

4b, proving the test catches the bug (final test file, product hunk reverted and restored):

| # | Command | EXIT | Log |
| --- | --- | ---: | --- |
| 4b-1 | `git diff -- src/gui/CrossfadeEditorDialog.cpp > LOG/fix.patch && git apply -R LOG/fix.patch` | 0 | `fix.patch` (sha256 `0fe294beab8909b31dc6ae9f6f6445c080792c6283618a332a547569d5ccd601`) |
| 4b-2 | `cmake --build build --target zene CrossfadeEditorTest -j4` | 0 | `015-build-red-final.log` |
| 4b-3 | `./CrossfadeEditorTest clipsInReverseOrderReportTheTicksTheyShare` from `build/tests` | 1 | `016-test-red-final.log` |
| 4b-4 | `git apply LOG/fix.patch` | 0 | - |
| 4b-5 | `cmake --build build --target zene CrossfadeEditorTest -j4` | 0 | `017-build-green-final.log` |
| 4b-6 | same test | 0 | `018-test-green-final.log` (3 passed) |
| 4b-7 | `ctest -R '^CrossfadeEditorTest$' --output-on-failure` | 0 | `019-ctest-family-final.log` (1/1) |

GUI evidence (a `src/gui` change):

| # | Command | EXIT | Log |
| --- | --- | ---: | --- |
| harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene LOG/gui` | 0 | `013-gui-harness.log` - every check held (`window.get_state`, `set_view`, `window.toggle`, `window.screenshot` of all three views) |
| dialog shot | `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_EVIDENCE_DIR=LOG/gui-grab ./CrossfadeEditorTest clipsInReverseOrderReportTheTicksTheyShare` | 0 | `012-test-evidence.log`, `020-test-evidence-final.log` |

`LOG/gui-grab/crossfade-editor-reversed.png` (479x393, sha256
`28fbf86443eadef078712c343b42718ebedb65e244fe6473b8eb7a22a37a7ce2`) is the changed entry point in its fixed state:
"The clips overlap by 48 ticks", both Length fields 48 ticks, Equal Power, Apply/Close. It is grabbed by the regression
slot itself (`recordEditor`, `tests/src/gui/CrossfadeEditorTest.cpp:114-122`) after the dialog is shown under the
offscreen platform. The socket's `window.screenshot` cannot reach this dialog: the crossfade editor is only opened by
the clip context menu's QAction (`src/gui/shell/ShellMenuEntries.cpp:172-183`), and no control command opens it
(`window.screenshot` itself grabs the main window or the active top-level window,
`src/gui/ControlCommandsShell.cpp:393-431`). The harness run above proves the same binary still renders and drives the
shell.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (unpiped, `021-feature-check-final.log`):

```
feature-check kads-new-p23-72 (base 34b5e30a2, 3 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

(An earlier identical run on the two product/test files, `014-feature-check.log`, was also PASS/EXIT 0; the third file is
the registration ledger edit below.)

Registration: `src/gui/CrossfadeEditorDialog.cpp` is fork-NEW product code and already in `tests/fork-sources.txt:2393`;
`tests/src/gui/CrossfadeEditorTest.cpp` is an inherited file already in `tests/upstream-modifications.txt:2727`, whose
reason now also names cluster new-p23-72.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: build 0
  (`015-build-red-final.log`), test EXIT 1 (`016-test-red-final.log`, actual 192 vs expected 48). Restored: build 0
  (`017-build-green-final.log`), test EXIT 0 (`018-test-green-final.log`, 3 passed), family `ctest -R
  '^CrossfadeEditorTest$'` EXIT 0, 1/1 (`019-ctest-family-final.log`). Both halves were run against the committed test
  file; the reverted half also rebuilt `zene`, so no stale binary was involved.
- **Deterministic.** The test injects its own geometry (first clip 0..192, second 144..336) and zeroed `ClipEdits`,
  reads `overlap()`, the two spin-box values and the summary label, then injects a shorter length (100) and reads 0.
  No wall-clock, sleep, timer or race; the evidence grab only runs when `ZENE_EVIDENCE_DIR` is set and changes no model
  state.
- **Fix at the cause, callers and siblings consistent.** `overlap()` has three callers, all in this dialog:
  `reload()` twice (`src/gui/CrossfadeEditorDialog.cpp:286-287`) and `sync()` (`:292`). Its only other reference is the
  test. The matching command path, `clip.crossfade`, already computes `max(outStart,inStart) .. min(outEnd,inEnd)`
  (`src/core/ControlCommandsClipEdits.cpp:536-546`) and the dialog now agrees with it exactly. `overlapping()`'s
  hit test (`src/gui/CrossfadeEditorDialog.cpp:224`) is already order-free and needed no change. `openFor()` still
  sorts (`:205`), so the documented out-first path takes the identical value it did before. No header, no signature and
  no command was touched, so no `ControlCommandsSnapshot` canary moved.
- **No collateral damage.** The value feeds only the summary label and the default ramp lengths; it is not saved,
  loaded, rendered or sent to the audio thread, and the formula is unchanged for any out-first pair (there,
  `max(outStart,inStart) == inStart`). No new limit or check was added, so nothing that legitimately exceeded a bound
  can be rejected. The dialog's own Apply/undo path is untouched: `clip.crossfade` still writes one Track checkpoint
  step. `CrossfadeEditorTest`'s seven existing slots and the painting slot all still pass in the family run.
- **Not applicable.** The verdict is REAL and FIXED, so there is no ALREADY-FIXED or FALSE-POSITIVE claim to cite.

## Other findings

- `CrossfadeCurveView::paintEvent` shades the band between the incoming clip's start and the outgoing clip's end
  (`src/gui/CrossfadeEditorDialog.cpp:127`) and its comment calls that "the overlap" (`:117`). That is the same out-first
  shortcut, but it is a painter input (feed from `sync()` at `:296`), it is unchanged by this fix and identical before
  and after, and correcting it would change the public `CrossfadeCurveView::setRamps()` contract - out of scope for this
  finding. It is visible in the evidence image as a band spanning the whole canvas for the reversed pair. Left as is.
