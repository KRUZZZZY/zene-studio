ALREADY-FIXED

# cluster review-079ef60b3 — Form collection validation failure retains prior successful answer

## Verdict: ALREADY-FIXED

The defect was real and is fixed on this branch by commit `99dac980c9`
("fix(rework 079ef60b3): a refused form after a success still showed the old answer").
No product change was needed in this session; the session added the GUI-evidence
capture to the shipped regression test and proved it red/green against the
pre-fix ordering.

## Evidence in the current code

- [src/gui/CommandForm.cpp:357](../../src/gui/CommandForm.cpp#L357) `dropAnswer();` runs at the start of every `accept()` attempt, before validation.
- [src/gui/CommandForm.cpp:358](../../src/gui/CommandForm.cpp#L358) `if (!collect(&args, &error, &invalid))` early-return happens after that clear; [src/gui/CommandForm.cpp:360](../../src/gui/CommandForm.cpp#L360) preserves `showError(error, invalid)`, and the handler invoke at [src/gui/CommandForm.cpp:363](../../src/gui/CommandForm.cpp#L363) is not reached.
- [src/gui/CommandForm.cpp:330](../../src/gui/CommandForm.cpp#L330) `dropAnswer()` sets `m_succeeded = false;` and lines 331-335 clear/hide the answer and Copy button and reset Run/Cancel labels.
- [src/gui/CommandForm.cpp:303](../../src/gui/CommandForm.cpp#L303) `resultText()` returns empty when the answer is hidden, so the cleared state is what callers observe.
- [tests/src/gui/CommandFormTest.cpp:604](../../tests/src/gui/CommandFormTest.cpp#L604) regression `aRefusedEditorAfterASuccessDropsTheAnswerToo()` covers exactly this scenario: succeed with `name=good`, set `field:count` to `abc`, call `accept()`, assert handler args empty (line 623), error shown (line 624), `resultText()` empty (line 625) and Copy hidden (line 626).
- Sibling [tests/src/gui/CommandFormTest.cpp:579](../../tests/src/gui/CommandFormTest.cpp#L579) `aFailedRerunDropsTheAnswerThePreviousRunLeft()` covers the handler-failure rerun; the pre-clear keeps both refusals consistent (handler-failure branch at [src/gui/CommandForm.cpp:365](../../src/gui/CommandForm.cpp#L365) relies on the same pre-clear).
- `git log --all -S aRefusedEditorAfterASuccessDropsTheAnswerToo` → `99dac980c9`; `git show 99dac980c9` shows the 3-line move of `dropAnswer()` from the handler-failure branch to the start of `accept()` plus the 25-line test.

## Pitfall checked (unchanged, by the shipped design)

`dropAnswer()` does not reset the `m_result` member returned by `result()`
([include/CommandForm.h:105](../../include/CommandForm.h#L105)) in its body; it clears `m_succeeded`,
the visible answer and Copy. After a collect refusal `result().ok` can still read the
last handler success. The shipped fix and its regression treat the cleared
answer/Copy/`m_succeeded` (and hence `reject()`'s Close-vs-Cancel branch at
[src/gui/CommandForm.cpp:386](../../src/gui/CommandForm.cpp#L386)) as the required semantics, and no
product caller reads `result().ok`/`.result` after a validation refusal (the
callers of `resultText()`/`result()` found by fff are tests asserting the
cleared state). Left untouched deliberately: changing `result()` semantics is a
new contract decision, not this finding.

## Session change

`tests/src/gui/CommandFormTest.cpp` (+2 lines): the regression now also calls
the file's existing `saveFormShot()` ([tests/src/gui/CommandFormTest.cpp:185](../../tests/src/gui/CommandFormTest.cpp#L185))
to keep a picture of the refused-rerun state when `ZENE_FORM_SHOT` names a
folder — the same evidence seam the file already uses at line 507. Product
code is byte-identical to the shipped fix; this session did not re-land it.

## Test matrix

| Path | Case | Where | Result |
|---|---|---|---|
| Normal | successful run keeps the answer on screen; valid rerun works | `acceptRunsTheCommandAndKeepsARefusalOnScreen()` [CommandFormTest.cpp:563](../../tests/src/gui/CommandFormTest.cpp#L563), `theResultIsShownAndAnIrreversibleCommandWarns()` [:886](../../tests/src/gui/CommandFormTest.cpp#L886) | PASS |
| Failure (handler) | success then handler refusal drops the answer | `aFailedRerunDropsTheAnswerThePreviousRunLeft()` [:579](../../tests/src/gui/CommandFormTest.cpp#L579) | PASS |
| Failure (validation) | success then invalid collected input (`abc` for an integer field) drops the answer, handler not invoked | `aRefusedEditorAfterASuccessDropsTheAnswerToo()` [:604](../../tests/src/gui/CommandFormTest.cpp#L604) | PASS; FAILS with pre-fix ordering (see Commands) |
| Exhaustion | none: no queue, pool or capacity involved | code reading | n/a |
| Reconfiguration | the same form is reused across runs (success → refused → corrected); each test builds its form from the schema | regression above | PASS |
| Audio thread | `CommandForm.cpp` is GUI-only; `accept()` runs on the GUI thread; nothing new on the audio thread | code reading; the test is a GUI test | n/a |
| Platforms | `QWidget::grab()`/`QDir().mkpath()` already used in this file; no Qt-6-only API added | existing seam | n/a |

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/review-079ef60b3.r1/logs`.
Builds ran from the worktree root, ctest from `build/tests`, statuses read from the unpiped commands.

| Stage | Command | EXIT | Evidence |
|---|---|---:|---|
| Verify shipped ordering (build) | `cmake --build build --target CommandFormTest -j4` | 0 | `build-1.log` |
| Verify shipped ordering (test) | `ctest -R CommandFormTest --output-on-failure` (from `build/tests`) | 0 | `test-2.log`: `1/1 Test #687: CommandFormTest Passed` (the single slot also passed standalone, `SINGLE_EXIT=0`) |
| Add screenshot capture (build) | `cmake --build build --target CommandFormTest -j4` | 0 | `build-2.log` |
| Add screenshot capture (test + capture) | `ZENE_FORM_SHOT=<logs>/gui ctest -R CommandFormTest --output-on-failure` | 0 | `test-3.log`; `gui/command-form-refused-rerun.png` sha256 `665c7b446587b980d06bb41246b0b6f88f2b23013bda952c32315354722fec1c` (`sha256-1.log`) |
| RED setup | restore pre-fix ordering in `src/gui/CommandForm.cpp` (move `dropAnswer()` back to the handler-failure branch); `git diff -- src/gui/CommandForm.cpp > logs/reverse-fix.patch` | 0 | `reverse-fix.patch` is the exact inverse of `99dac980c9`'s product change |
| RED build | `cmake --build build --target CommandFormTest -j4` | 0 | `build-3-red.log` |
| RED test | `ctest -R CommandFormTest --output-on-failure` | **8** | `test-4-red.log`: `FAIL! CommandFormTest::aRefusedEditorAfterASuccessDropsTheAnswerToo() 'form.resultText().isEmpty()' returned FALSE. (a refused attempt left the previous answer on screen)`, Totals 44 passed / 1 failed |
| Restore | `git checkout -- src/gui/CommandForm.cpp` | 0 | shipped product code restored byte-identical; only the test file differs |
| GREEN build | `cmake --build build --target CommandFormTest zene -j4` | 0 | `build-4-green.log` |
| GREEN test | `ctest -R CommandFormTest --output-on-failure` | 0 | `test-5-green.log`: `100% tests passed out of 1` |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log`: all eight rows PASS, `RESULT: PASS` |

## GUI evidence

The changed entry point is `CommandForm::accept()` — the form's own Run path.
No registered command opens a `CommandForm` through the socket (the menus that
do are GUI actions, and the finding is about the form's internal ordering), so
the widget itself was driven by the QtTest that builds the real `CommandForm`
with a real editor and calls `accept()` — the same route as the shipped fix.
`saveFormShot()` captured the state the refused rerun leaves:

- `gui/command-form-refused-rerun.png` (560x480, sha256 `665c7b44…fec1c`, in `sha256-1.log`) — opened and inspected this session: Name `good`, Count `abc` (the invalid value), the error `Count: "abc" is not a whole number`, command id `formtest.echo`, and **Run / Cancel** buttons — no answer panel and no Copy Result button, i.e. the previous success's answer is gone. With the pre-fix ordering the same test fails before the capture (RED above).

## Self-check

- **Decision with evidence.** ALREADY-FIXED: the `dropAnswer();` at
  [src/gui/CommandForm.cpp:357](../../src/gui/CommandForm.cpp#L357) before `collect()`
  at :358, the clearing body at :326-336, commit `99dac980c9`, and the passing
  regression at [CommandFormTest.cpp:604](../../tests/src/gui/CommandFormTest.cpp#L604) are all verified this session.
- **Test fails without the fix, passes with it.** Pre-fix ordering restored:
  build EXIT 0 (`build-3-red.log`), `ctest` EXIT **8**
  (`test-4-red.log`, failure on `resultText().isEmpty()`). Shipped ordering:
  build EXIT 0 (`build-4-green.log`), `ctest` EXIT **0** (`test-5-green.log`).
  The reverse patch is `reverse-fix.patch` in the log folder; `git checkout`
  restored the product file byte-identical, so no product diff is committed.
- **Deterministic.** No sleeps, wall-clock values or races: the test sets the
  field text it checks (`abc`) and asserts synchronously after `accept()`;
  `QWidget::grab()` is a synchronous render.
- **Fix at the cause and complete.** The cause was the ordering inside
  `accept()`; both refusal paths (validation at :358 and handler failure at
  :365) now share the single pre-clear, and `reject()`'s `m_succeeded` branch
  (:386) reads the cleared flag. Sibling regression for the handler-failure
  path passes in the same run.
- **No collateral damage.** No product code changed this session (test-only
  +2 lines); no save format, limit, registration or undo path touched; no
  control command added.
- **Realtime/undo.** GUI-thread only; nothing on the audio thread allocates,
  locks or logs; filling a form field is not a project change, so undo is
  untouched.
- **Gates.** `feature_check.py` EXIT 0, all eight rows PASS (`feature-check-1.log`).

## Other findings

- The `result()`/`m_result` pitfall above: after a validation refusal
  `result().ok` still reads the last handler outcome. The shipped semantics
  were left as-is deliberately; if a future caller wants `result()` to read
  "no run" after a refused attempt, that is its own contract decision with
  its own regression — not part of this finding.
