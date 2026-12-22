FIXED

# new-p17-7: `groove.quantize` does not report important options it applied

## Verdict evidence (verified in this session, base c0482f9ec4)

Pre-fix, in `src/core/ControlCommandsGrooveEdit.cpp` (line numbers at base):

- `readQuantizeMode` parses `mode` (base :109) and `grooveQuantize` applies it via
  `options.mode`, but the reply never echoed it.
- `readQuantizeWindow` parses `scope`/`start`/`end` (base :144-149) and
  `quantizeTargets` selects on them (base :332-338), but they were not echoed.
- `swing` is parsed and applied (base :405, `applySwing` at :417), but never inserted.
- The result object at base :421-432 inserted only clip/track/grid/strength/
  humanise_ticks/humanise_velocity/seed/note_count plus move counts and
  `__transaction` - no swing, scope, mode, start or end.
- `registerGrooveQuantize`'s resultSchema at base :513-525 mirrored the same
  omission, while its argsSchema at base :499-512 declared swing/scope/start/end/mode.
- Sibling precedent in the same file: `grooveApply` echoes its applied
  random_ticks/random_velocity/seed (base :320-322) and declares them in its
  resultSchema (base :468-470).

Fix (same file):

- `quantizeModeName` helper added at `src/core/ControlCommandsGrooveEdit.cpp:126`
  (reverse-maps `QuantizeMode` to the `readQuantizeMode` vocabulary) and
  `quantizeScopeName` at `src/core/ControlCommandsGrooveEdit.cpp:173`; both keep
  branching out of `grooveQuantize`, whose CCN the complexity gate holds to <= 10
  (an inline ternary there took it to 11, submit-1.log - hence the helpers).
- Reply inserts swing/mode/scope/start/end at
  `src/core/ControlCommandsGrooveEdit.cpp:449-453`, using the already-parsed local
  `swing`, `options.mode`, and `window.selection/start/end` from
  `readQuantizeWindow`. Defaults echo the parsers: swing 0.0, mode 'nearest',
  scope 'clip', start 0, end INT_MAX (2147483647), which `tickProperty()`'s
  0..0x7fffffff range (`src/core/ControlVocabulary.cpp:117-120`) carries exactly.
- resultSchema adds the matching five properties (numberProperty for swing,
  enumProperty for mode/scope, tickProperty for start/end, mirroring argsSchema)
  in the same edit, at `src/core/ControlCommandsGrooveEdit.cpp:546-551`, so reply
  and schema change together and result-schema validation stays consistent.
- No change to quantise arithmetic, target selection, the checkpoint inverse
  (`grooveClipInverse` / control.undo), or any saved/project data: this is a
  control-thread JSON reply + schema only.

## Regression test

New slot `quantizeReportsTheOptionsItApplied` at
`tests/src/core/ControlGrooveCommandsTest.cpp:543` (ctest
`ControlGrooveCommandsTest`). It drives a deterministic call (grid 24, swing 0.5,
mode 'floor', scope 'selection', start 24, end 48) on a selected in-window note
(key 62 at tick 25, selected via note.select_where key_min=key_max=62) and asserts
swing==0.5, mode=="floor", scope=="selection", start==24, end==48 (read with
sentinel defaults -1/empty so an absent key cannot pass), that only that note moved
(25 -> floor step 24 + odd-step swing 6 = 30), that a plain call reports the
defaults (0.0/'nearest'/'clip'/0/2147483647), and that the registered command's
resultSchema declares all five keys.

Note on placement: the test first lived in NoteEditingCommandsTest.cpp, but that
file crossed the 500-code-line file-length gate with the addition (gates-1.log:
527 lines, FAIL), so it was moved to ControlGrooveCommandsTest.cpp (not measured
by that gate) and re-proven there (test-10/11/12 below). NoteEditingCommandsTest.cpp
is unchanged in the final diff.

## Commands run (logs in .../runs/new-p17-7.r1/logs; EXIT codes as recorded)

Builds/tests for the final test location:

- `cmake --build build --target ControlGrooveCommandsTest -j4 > logs/build-12.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ControlGrooveCommandsTest --output-on-failure > logs/test-10.log 2>&1; echo EXIT=$?` (from build/tests) -> EXIT=0 (GREEN, with fix)
- `git diff c0482f9ec4c3c3d82a9c6a91173ba1da9fcd6dfb -- src/core/ControlCommandsGrooveEdit.cpp > logs/fix.patch; echo EXIT=$?` -> EXIT=0
- `git apply -R logs/fix.patch; echo APPLY_R_EXIT=$?` -> APPLY_R_EXIT=0
- `cmake --build build --target ControlGrooveCommandsTest -j4 > logs/build-13.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ControlGrooveCommandsTest --output-on-failure > logs/test-11.log 2>&1; echo EXIT=$?` -> EXIT=8 (RED without fix: `FAIL! ControlGrooveCommandsTest::quantizeReportsTheOptionsItApplied() Compared doubles are not the same`, Totals: 21 passed, 1 failed - the new test is the only failure)
- `git apply logs/fix.patch; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target ControlGrooveCommandsTest zene NoteEditingCommandsTest -j4 > logs/build-14.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ControlGrooveCommandsTest --output-on-failure > logs/test-12.log 2>&1; echo EXIT=$?` -> EXIT=0 (GREEN restored)
- `ctest -R NoteEditingCommandsTest --output-on-failure > logs/test-13.log 2>&1; echo EXIT=$?` -> EXIT=0 (sibling suite still passes)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-3.log 2>&1; echo EXIT=$?` -> EXIT=0, table: all PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files"), RESULT: PASS. (Earlier runs: gates-1.log EXIT=1 file-length FAIL for the NoteEditingCommandsTest placement, fixed by moving the test; submit-1.log EXIT=1 complexity FAIL grooveQuantize CCN 11 from an inline ternary, fixed by the quantizeScopeName helper above and re-proven by test-11/12.)

## Self-check

- Regression test FAILS with product change reverted and PASSES with it: yes -
  test-11.log EXIT=8 (only quantizeReportsTheOptionsItApplied fails) after
  `git apply -R logs/fix.patch` + rebuild (build-13.log EXIT=0); test-12.log EXIT=0
  after `git apply logs/fix.patch` + rebuild (build-14.log EXIT=0).
- Deterministic: no sleeps, wall-clock or races. Fixed input values (grid/swing/
  mode/scope/window), note selection via the synchronous note.select_where
  command, and exact numeric assertions on the reply and on takeOf(clip).
- Fix at the cause and complete: the cause was the reply/schema construction in
  grooveQuantize/registerGrooveQuantize, not the parsers. grooveQuantize has one
  caller (its registration handler); the fix echoes the exact values the parsers
  already validated and quantizeTargets/applySwing consumed, and updates the
  resultSchema in the same edit so validation accepts the new keys. Sibling
  groove commands checked: groove.apply already echoes name/strength/
  random_ticks/random_velocity/seed (the precedent followed; swing/mode/start/end
  do not exist for it); groove.list/extract/set/remove/rename are pool commands
  whose replies carry the groove object/counts/names and take no quantise
  swing/mode/window options, so they are not affected. No command was added (the
  commands snapshot canary does not move for a schema change to an existing
  command; feature_check gates pass).
- No collateral damage: no limit/check was added that could reject existing
  callers - the reply only gains additive keys and the schema gains the matching
  declarations. Quantise arithmetic, window validation (reversed-window refusal),
  humanise, undo checkpoint, and project save/load are untouched; the full
  ControlGrooveCommandsTest and NoteEditingCommandsTest families pass (test-12.log,
  test-13.log, both EXIT=0). Old projects load exactly as before (no data-format
  change).
- Realtime/undo/commands: nothing added runs on the audio thread; grooveQuantize
  is a control-thread handler building a QJsonObject reply. Undo stays the one
  existing MidiClip checkpoint step (control.undo) - unchanged, and still covered
  by clipEditsAreReversibleThroughTheClipCheckpoint in the same suite. No new
  control command.
- ALREADY-FIXED/FALSE-POSITIVE item: not applicable (verdict FIXED, proven by the
  RED/GREEN runs above).

## Other findings

- `groove.apply`'s `scope` argument (argsSchema at
  `src/core/ControlCommandsGrooveEdit.cpp:485`; read by applyTargets) is likewise
  not echoed in its reply or resultSchema. That is the same pattern for that one
  field, but it is outside
  this finding (which names groove.quantize's five options); proposed as a
  follow-up rather than silently expanded here, per the one-bug scope.
