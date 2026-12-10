FIXED

# new-p8-218: Undo Replace can undo a later edit instead of the drop

## Verdict evidence

REAL, reproduced and fixed. Before the fix, `SessionGridView::undoReplace()`
(src/gui/SessionGridDrop.cpp, pre-fix lines 193-205) compared only
`control.undo_depth`'s `depth` and `evicted` (`undoMark()`, pre-fix
SessionGridDrop.cpp:186-190) against the values captured in `finishDrop`
(pre-fix SessionGridDrop.cpp:179). Both repeat in the reported shape: drop
(depth D) -> Edit > Undo (depth D-1) -> any new undoable edit (depth D again,
evicted unchanged), and the guard passed, so `control.undo` unwound the new
edit. RED run evidence below shows exactly that (`hat` slot emptied).

Fix (at the cause): the button now also names the drop's own undo step by its
journal serial, which never repeats.

- `include/SessionGridView.h:134` declares `topUndoSerial()`; `:165` adds
  `m_undoSerial`, the serial captured just after the drop.
- `src/gui/SessionGridDrop.cpp:182` captures it in `finishDrop()`;
  `:196-200` implements it from `ProjectJournal::topStepSerial()`
  (src/core/ProjectJournalBounds.cpp:116-119; serials are issued by
  `++m_stepSerial` and never rewound, src/core/ProjectJournal.cpp:444-446,
  so a serial from a previous document or an undone step can never match a
  new step).
- `src/gui/SessionGridDrop.cpp:211` refuses unless depth, evictions **and**
  the top step serial all still match, then runs the same `control.undo` as
  before. Check-and-undo are atomic here: both run synchronously on the UI
  thread inside the button handler, and every command dispatch is serialised
  onto the UI thread (`ControlRegistry::runOnUiThread`,
  src/core/ControlRegistry.cpp:219-230); the journal itself is UI-thread
  confined (no lock in ProjectJournal), so no edit can slip between the
  check and the undo.

Siblings checked: `undoMark`/`m_undoAt` have no other caller (grep: only
SessionGridDrop.cpp and SessionGridView.h). The other depth-as-mark use,
src/gui/clips/MidiClipView.cpp:259, is consumed synchronously inside the same
gesture (mergeCheckpointsFrom at :273), so no cross-action repetition is
possible there and it is unchanged. UndoHistoryPanel already identifies its
stack by serial (src/gui/UndoHistoryPanel.cpp:163), the same precedent this
fix follows. A drop undone and then redone now also refuses (redo issues a
fresh serial): the safe direction, and it matches the button's contract
"only while nothing else has been edited since".

No wire change: no command added or altered (`control.undo` /
`control.undo_depth` untouched, snapshot canary unmoved, doc-figures gate
PASS), no saved-data format touched, nothing on the audio thread.

## Regression test

`tests/src/gui/SessionGridViewTest.cpp:530`
`undoReplaceRefusesWhenADepthRepeatHidesANewerEdit`: drives the real drop
(synthetic QDragEnterEvent/QDropEvent on the filled cell, as the existing
drop test does), captures the marked depth/evicted via
`control.undo_depth`, undoes the drop with `control.undo` (Edit > Undo),
makes a new undoable edit (`session.set_slot` "hat" on cell 1,1), asserts
the precondition that depth and evicted have returned to the marked values,
then clicks the real Undo Replace button and asserts the hat edit stands,
kick is back, the button hid, and the status line says "Something else
changed after the drop". No sleeps, timers or wall-clock: every step is a
synchronous event/command on the UI thread; the only waits are the test
framework's own event deliveries. The env-guarded screenshot block at
SessionGridViewTest.cpp:564 (existing pattern in this file) captures the
refusal state when `ZENE_UNDO_REPLACE_REFUSAL_SHOT` is set.

Screenshot (inspected this session): logs/undo-replace-refusal.png shows
the grid with kick restored, hat still in track 2 scene 2, and the status
line "Something else changed after the drop: Edit > Undo steps back through
it." sha256 f1f1ca54cc9eb240999913b36b5bc1a1f9bd2c8caf4b554b149280ef63228570.

## Commands and EXIT codes (logs in .../runs/new-p8-218.r1/logs)

- RED (test added, no product change):
  `cmake --build build --target SessionGridViewTest -j4` EXIT=0 (build-1.log);
  `ctest -R SessionGridViewTest --output-on-failure` (from build/tests)
  EXIT=8 (test-1-red.log): FAIL undoReplaceRefusesWhenADepthRepeatHidesANewerEdit,
  Actual slot(1,1) name "" vs Expected "hat" - the later edit was unwound.
- GREEN:
  `cmake --build build --target zene SessionGridViewTest -j4` EXIT=0 (build-2.log);
  `ctest -R SessionGridViewTest --output-on-failure` EXIT=0 (test-2-green.log).
- Reverse proof (procedure 4b, final test file):
  `git diff -- src/gui/SessionGridDrop.cpp include/SessionGridView.h > logs/fix.patch` EXIT=0;
  `git apply -R logs/fix.patch` EXIT=0;
  `cmake --build build --target SessionGridViewTest -j4` EXIT=0 (build-7-reverse2.log);
  `ctest -R SessionGridViewTest --output-on-failure` EXIT=8 (test-8-reverse2.log),
  same FAIL (Actual "" vs Expected "hat");
  `git apply logs/fix.patch` EXIT=0;
  `cmake --build build --target zene SessionGridViewTest SessionGridRecordTest SessionSubSceneGridTest UndoHistoryPanelTest -j4` EXIT=0 (build-8-final.log);
  `ctest -R 'SessionGrid|SessionSubSceneGrid|UndoHistoryPanel' --output-on-failure` EXIT=0 (test-10-family-final.log, 4/4 passed).
- Screenshot driver (from build/tests):
  `QT_QPA_PLATFORM=offscreen ZENE_UNDO_REPLACE_REFUSAL_SHOT=logs/undo-replace-refusal.png ./SessionGridViewTest undoReplaceRefusesWhenADepthRepeatHidesANewerEdit`
  EXIT=0 (test-9-shot2.log).
- Gates:
  `python3 .../qwen/feature_check.py <worktree>` EXIT=0 (feature-check-1.log): all PASS
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length).

Files changed: include/SessionGridView.h, src/gui/SessionGridDrop.cpp,
tests/src/gui/SessionGridViewTest.cpp, tests/upstream-modifications.txt
(test entry appended; both product files are fork-added per
tests/fork-sources.txt:1446,2470, the test file's existing entry is at
tests/upstream-modifications.txt:2560).

## Self-check

- Regression test FAILS with the product change reverted and PASSES with it:
  Yes. Reverted: EXIT=8, FAIL at the hat assertion (Actual "" / Expected
  "hat", test-8-reverse2.log). Applied: EXIT=0 (test-10-family-final.log).
  Commands recorded above.
- Deterministic, no wall-clock/sleeps/races: Yes. Synchronous synthetic
  drag/drop events and registry commands on the UI thread, button clicked
  via QTest::mouseClick; the depth-repeat precondition is asserted from
  `control.undo_depth` before the click, so the test cannot pass for the
  wrong reason. No QTest::qWait/sleep in the new test.
- Fix at the cause and complete, siblings consistent: Yes. The guard now
  compares the drop step's serial in addition to the previous depth/evicted
  checks (which are kept, so every previous refusal still refuses).
  `m_undoAt`/`undoMark` have no other caller; MidiClipView's intra-gesture
  mark cannot repeat across actions and is unchanged; UndoHistoryPanel's
  serial identity is the same precedent. Header change rebuilt by zene and
  every test target including it (build-8-final.log EXIT=0).
- No collateral damage: No saved data, project format or wire schema is
  touched; no command added (canary PASS under doc-figures). The added
  check refuses only when the journal top is not the drop's step; the
  normal path is covered by the pre-existing
  aDropOnAFilledCellShowsTheReplacementAndUndoes test, still passing.
  Undo+redo of the drop now conservatively refuses (fresh serial) instead
  of undoing - safe direction, named in the refusal text.
- ALREADY-FIXED / FALSE-POSITIVE evidence: Not applicable; verdict is
  FIXED, proven by the RED/GREEN runs above.

## Other findings

None noticed in the touched code beyond the finding itself.
