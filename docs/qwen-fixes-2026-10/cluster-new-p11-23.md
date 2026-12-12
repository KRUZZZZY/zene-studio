FIXED

# cluster new-p11-23 - "Undoing a trim can snap the clip to a different frame"

Round 1 closed this FALSE-POSITIVE because `control.undo` never re-dispatched `clip.trim`; that half is
still true (`src/core/ControlCommandsControl.cpp:387-388`, and the round-1 probe log). Round 2 takes the
reviewer's narrower point, which is real: the transaction the tick trim RECORDED advertised an inverse
that, re-issued by a client with the arrangement's zero-crossing snap ON, moved the clip's source window
instead of restoring it. This report supersedes the round-1 verdict.

Branch `bugs/qwen-new-p11-23`; product diff 17 lines in two files.

## What was wrong

The tick trim recorded `inverse = {op: "clip.trim", args: {clip, start, end}}`
(`src/core/ControlCommandsClipTrim.cpp:213-218` before this fix). `args` carried no `zero_crossing`, so a
client that re-issued `op` with `args` re-entered the handler, where `clipframes::wanted()` re-reads the
global mode (`src/core/ControlCommandsClipFrames.cpp:116-122` and `zeroCrossing()` at `:47-50`) and took
the frame path: `trimHeadToFrame` then moved the window (`srcin` 0 -> 50 on the 440 Hz test tone) instead
of restoring the recorded state. `control.undo` itself was never the problem - the record's advertised
inverse was. Proven RED below: `sourceIn: 50` where the record promised the clip back.

## The fix

1. `src/core/ControlCommandsClipTrim.cpp:215-223` - the tick trim's transaction now advertises
   `control.undo` with no arguments, the same inverse the frame path already records. Re-issuing it
   unwinds the Clip checkpoint the handler takes at `:208` (`addJournalCheckPoint`), so the clip comes
   back exactly whatever `arrangement.modes` says at the moment of the re-issue. The `before` state and
   the clause naming the checkpoint are unchanged.
2. `src/core/ControlCommandsClipFrames.cpp:162-166` - the frame path's `control.undo` inverse carried
   `{clip: id}`. `control.undo` declares `objectSchema()` with `additionalProperties: false`
   (`src/core/ControlVocabulary.cpp:60-68`), so that record could not itself be re-issued: the registry
   refuses it with "unexpected property 'clip'" before any journal step is unwound. It now carries no
   args, so both paths of `clip.trim` advertise an inverse that is accurate AND invokable.

Siblings checked, deliberately unchanged: `clip.slip` records `{op: "clip.slip", args: {clip, offset}}`
(`src/core/ControlCommandsClipTrim.cpp:271-276`) - it has no mode-dependent option, and re-issuing it
restores the recorded offset exactly; `clip.move` records `{op: "clip.move", args: {clip, position}}`
(`src/core/ControlCommandsClip.cpp:229-231`), same shape, no snap option. `clip.split` records
`control.undo` with `{left, right}` (`src/core/ControlCommandsClipFrames.cpp:137-138`); see Other
findings - it is a different command and outside this finding.

Undo is still one honest step: the handler takes one Clip checkpoint before its four writes, so one
command is one journal step, as before. No control command is added, and nothing runs on the audio
thread (the changed code is command-handler code on the control thread).

## The regression test

`tests/src/core/ArrangingCatchUpTest.cpp`:
- `:91-99` `lastRecordedInverse()` - reads the newest record's `inverse` from `control.transactions`, so
  the test re-issues what the product advertised, not a descriptor it builds itself.
- `:238-266` `theTrimInverseRestoresTheClipWithTheSnapOn()` - turns the global zero-crossing snap ON,
  trims a sample clip with `{start: 37, end: 51, zero_crossing: false}` (the finding's exact "when"),
  re-issues the recorded inverse, and asserts the clip is back: start 0, end `endBefore`, offset 0,
  `sourceIn` 0, `leadFrames` 0. The RED run fails on `sourceIn` (50 vs 0); the GREEN run passes.

## Commands run, with exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-23.r2/logs`. `XDG_CACHE_HOME` points at
`.../logs/cache` because `$HOME/.cache` is read-only in this sandbox; the plugins `tripleoscillator` and
`amplifier` are built so the family's instrument/effect cases run instead of failing on plugin lookup.

| # | command | EXIT |
|---|---|---|
| 1 | `cmake --build build --target ArrangingCatchUpTest tripleoscillator amplifier -j4 > .../build-1.log 2>&1; echo EXIT=$?` | 0 |
| 2 | RED: `cd build/tests && XDG_CACHE_HOME=.../cache ctest -R '^ArrangingCatchUpTest$' --output-on-failure > .../test-1.log 2>&1; echo EXIT=$?` - product unpatched, new test in place | 8 - the new test is the only failure: `Actual (clip->sampleWindow().sourceIn): 50`, `Expected (f_cnt_t{0}): 0`; `Totals: 14 passed, 1 failed, 0 skipped` |
| 3 | `cmake --build build --target ArrangingCatchUpTest -j4 > .../build-2.log 2>&1; echo EXIT=$?` (fix applied) | 0 |
| 4 | GREEN: `cd build/tests && XDG_CACHE_HOME=.../cache ctest -R '^ArrangingCatchUpTest$' --output-on-failure > .../test-2.log 2>&1; echo EXIT=$?` | 0 - `100% tests passed out of 1` |
| 5 | `git diff -- src/core/ControlCommandsClipTrim.cpp src/core/ControlCommandsClipFrames.cpp > .../fix.patch; echo EXIT=$?` | 0 |
| 6 | `git apply -R .../fix.patch; echo EXIT=$?` | 0 |
| 7 | `git diff --stat; echo EXIT=$?` (product change reverted) | 0 - only `tests/src/core/ArrangingCatchUpTest.cpp | 42 ++++++` remains |
| 8 | `cmake --build build --target ArrangingCatchUpTest -j4 > .../build-3-red.log 2>&1; echo EXIT=$?` | 0 |
| 9 | `cd build/tests && XDG_CACHE_HOME=.../cache ./ArrangingCatchUpTest theTrimInverseRestoresTheClipWithTheSnapOn > .../test-3-red.log 2>&1; echo EXIT=$?` | 1 - `FAIL! : ... Compared values are not the same`, `Actual (clip->sampleWindow().sourceIn): 50`, `Expected (f_cnt_t{0}): 0`; `Totals: 2 passed, 1 failed` |
| 10 | `git apply .../fix.patch; echo EXIT=$?` | 0 |
| 11 | `cmake --build build --target ArrangingCatchUpTest -j4 > .../build-4-green.log 2>&1; echo EXIT=$?` | 0 |
| 12 | `cd build/tests && XDG_CACHE_HOME=.../cache ./ArrangingCatchUpTest theTrimInverseRestoresTheClipWithTheSnapOn > .../test-4-green.log 2>&1; echo EXIT=$?` | 0 - `PASS : ArrangingCatchUpTest::theTrimInverseRestoresTheClipWithTheSnapOn()`, `Totals: 3 passed, 0 failed` |
| 13 | `cd build/tests && XDG_CACHE_HOME=.../cache ctest -R '^ArrangingCatchUpTest$' --output-on-failure > .../test-5-family.log 2>&1; echo EXIT=$?` | 0 - `100% tests passed out of 1` |
| 14 | `cmake --build build --target ControlVerbInverseTest ArrangingSpacerReferenceTest -j4 > .../build-5-siblings.log 2>&1; echo EXIT=$?` | 0 |
| 15 | `cd build/tests && XDG_CACHE_HOME=.../cache ctest -R '^(ControlVerbInverseTest|ArrangingCatchUpTest|ArrangingSpacerReferenceTest)$' --output-on-failure > .../test-6-siblings.log 2>&1; echo EXIT=$?` | 0 - `100% tests passed out of 3` (ControlVerbInverseTest, ArrangingCatchUpTest, ArrangingSpacerReferenceTest) |
| 16 | `python3 .../feature_check.py <worktree> > .../gates-1.log 2>&1; echo EXIT=$?` | 0 - `RESULT: PASS`, 8 PASS rows (`complexity`/`file-length`: "no new item in your files") |
| 17 | `python3 .../submit_check.py <worktree> new-p11-23 > .../submit-0-precommit.log 2>&1; echo EXIT=$?` (before the commit) | 1 - the only FAIL was `working tree clean`, as expected with the fix uncommitted |
| 18 | `python3 .../submit_check.py <worktree> new-p11-23 > .../submit-1.log 2>&1; echo EXIT=$?` (after the commit) | 0 - `RESULT: PASS - submit`, no FAIL |
| 19 | `python3 .../feature_check.py <worktree> > .../gates-2.log 2>&1; echo EXIT=$?` (committed tree) | 0 - `RESULT: PASS`, 8 PASS rows |

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** RED
  run 9, EXIT=1: `Actual (clip->sampleWindow().sourceIn): 50` against `Expected (f_cnt_t{0}): 0`; the
  same failure appears in the family run 2 (EXIT=8, the only failing case). GREEN run 12, EXIT=0:
  `PASS : ArrangingCatchUpTest::theTrimInverseRestoresTheClipWithTheSnapOn()`. The fix was reversed and
  reapplied with `git apply -R` / `git apply` (runs 5-12), and run 7 shows the reverted tree held only
  the test change.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values
  it uses).** It injects everything it depends on: the mode through `arrangement.modes`
  (`snap_to_zero_crossings: true`), the trim edges `37`/`51` with `zero_crossing: false`, and the
  inverse through `control.transactions`. The audio is a `QTemporaryDir` tone fixture written by
  `taketest::writeToneWav`. No sleeps, timers or threads; the only "later" state is the re-issue of the
  recorded inverse, which is the behaviour under test.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and
  stays consistent.** The cause is the record's advertised inverse, and it is now `control.undo` in BOTH
  paths of `clip.trim` (`ControlCommandsClipTrim.cpp:221-223` and `ControlCommandsClipFrames.cpp:165-166`),
  which also removes the frame path's non-invokable `{clip}` args. `clip.slip` (`:271-276`) and
  `clip.move` (`ControlCommandsClip.cpp:229-231`) were read and are unaffected (no mode-dependent
  option). `ControlVerbInverseTest`, which exercises clip.trim/clip.slip undo, passes (run 15).
- **No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers that legitimately exceed it.** No project XML, attribute, schema or
  limit is touched: the diff is the value of one `__transaction` key plus two comments in the frame
  path. Saving and loading do not read transaction records. The only record-shape change is that
  `clip.trim`'s `inverse.args` is now `{}` instead of `{clip,start,end}`, which no product code reads
  (`undoByCommand` reads `args` only for `applies: command` records, and no clip command sets it).
- **Nothing you added runs on the audio thread and allocates, frees, locks, waits, does I/O or emits a
  signal.** The diff is inside `registerClipTrim`'s handler (control thread) and `clipframes::trim`
  (control thread). It constructs one `QJsonObject` per command, as the code did before.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it.** Not applicable: the verdict is FIXED. For the record, round 1's FALSE-POSITIVE reading
  was correct only about `control.undo` (`ControlCommandsControl.cpp:387-388`); the transaction record's
  own inverse was still wrong, which is what this fix changes.

## Other findings

- `clip.split` advertises `control.undo` with `{left: ..., right: ...}` in the same way the frame trim
  used to (`src/core/ControlCommandsClipFrames.cpp:137-138`), so re-issuing that inverse is refused as
  "unexpected property 'left'" before the journal is unwound. Left alone: `clip.split` is a different
  command and outside this finding.
- `ArrangingCatchUpTest` needs the built `tripleoscillator` and `amplifier` modules and a writable cache
  directory here; without them two of its cases fail for environment reasons (`newDocumentsCarryTheir
  TypesTemplate` cannot write `$HOME/.cache/...`, `queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie`
  cannot load `tripleoscillator`). With both provided the whole family passes (run 13) and the only
  `QSKIP` in the file is the pre-existing one in `copyDevicesNamesExactlyOneSource`, which now runs.
