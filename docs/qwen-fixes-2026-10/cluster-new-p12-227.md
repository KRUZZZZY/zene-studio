ALREADY-FIXED

# Cluster new-p12-227: "MusicXML measure-count arithmetic overflows for notes near the tick limit"

## Verdict: ALREADY-FIXED, by commit 90a3008549 (cluster 3471) on this branch before the job

The finding names `src/core/ScoreExport.cpp:274` (`end + barTicks - 1` computed as `int`). That expression is
`src/core/ScoreExport.cpp:296` today, and it can no longer see a value that overflows: commit 90a3008549
("Fix cluster 3471: score export snapping overflowed near the top of the tick range") is an ancestor of HEAD
(`git merge-base --is-ancestor 90a3008549 HEAD` EXIT=0), and it bounds every tick that reaches `writeMeasures`.

Evidence in the code as it stands:

- `src/core/ScoreExport.cpp:50-52` - the contract comment names this finding's arithmetic exactly
  (`end + barTicks - 1`, `bars * barTicks`) and defines
  `std::int64_t lastScoreTick(std::int64_t barTicks) { return std::numeric_limits<int>::max() - 2 * barTicks; }`.
- `src/core/ScoreExport.cpp:80,89` - `startsOf` snaps start and end in 64 bits (`snapped`, `:48`) and returns
  `std::nullopt` when either is past `lastScoreTick(barTicks)`:
  `if (start > last || end > last) { return std::nullopt; }`.
- `src/core/ScoreExport.cpp:296` - `writeMeasures` still computes `(end + barTicks - 1) / barTicks` in `int`,
  but `end` is a refused-if-larger value: `end <= INT_MAX - 2*barTicks`, so `end + barTicks - 1 <= INT_MAX - barTicks - 1`
  and `bars*barTicks <= INT_MAX - barTicks - 1`, both below `INT_MAX` for every `barTicks >= Grid` (= 3).
  `bars*barTicks` at `:299,:300` and `bar*barTicks` at `:308` inherit the same bound; every `start + length` of an
  event in `laidOut` (`:125`), `writeBar` (`:270-272`) and `writeMeasures` (`:294`) is at most that `end`.
- `src/core/ScoreExport.cpp:55-59` - `barTicksOf` returns 0 for a bar longer than `INT_MAX/4`, and
  `src/core/ScoreExport.cpp:317-319` refuses the score in that case too (`if (!voices) { return {}; }`).
- `src/core/ControlCommandsScoreExport.cpp:66-69` - the only caller turns the empty score into a `Refused` failure
  and writes no file, so nothing is silently omitted from a written score.
- `include/LmmsTypes.h:35` - `using tick_t = std::int32_t`, so `INT_MAX` is the signed tick limit the finding means.

The finding's own scenario - "a late note whose end is within `barTicks - 1` ticks of `INT_MAX`" - is the first case
of an existing regression test: `ArrangeToolsTest::aScoreRefusesTicksTooLargeToSnap`
(`tests/src/core/ArrangeToolsTestParts1.h:459`, declared at `tests/src/core/ArrangeToolsTest.cpp:226`) puts a note at
tick 2147483646 for 1 tick - end 2147483646 = `INT_MAX - 1`, within 191 ticks of `INT_MAX` under 4/4 - and requires an
empty score, a `Refused` command and no file. Two more cases cover an end that wraps in 32 bits and a note exactly at
`INT_MAX`.

## Proof that this is not a stale claim (re-run this session)

I reversed the 3471 product change in this worktree, rebuilt, and ran the same test. It fails on exactly the finding's
note; with the change restored it passes. No product file of mine changed: the reverse patch is the prior fix
(`logs/prior-3471-code.patch`), and `git status --short` is empty again afterwards.

| step | command | exit |
| --- | --- | --- |
| build | `cd <wt> && cmake --build build --target zene ArrangeToolsTest -j4 > <logs>/build-1.log 2>&1` | 0 |
| baseline, family | `cd build/tests && ctest -R ArrangeToolsTest --output-on-failure > <logs>/test-green-1.log 2>&1` | 0 (1/1 passed) |
| baseline, slot | `cd build/tests && ./ArrangeToolsTest aScoreRefusesTicksTooLargeToSnap > <logs>/test-green-slot-1.log 2>&1` | 0 (`PASS`) |
| make patch | `cd <wt> && git diff 90a3008549^ 90a3008549 -- src/core/ScoreExport.cpp src/core/ControlCommandsScoreExport.cpp > <logs>/prior-3471-code.patch` | 0 |
| revert fix | `cd <wt> && git apply -R <logs>/prior-3471-code.patch` | 0 |
| rebuild | `cd <wt> && cmake --build build --target zene ArrangeToolsTest -j4 > <logs>/build-2-red.log 2>&1` | 0 (both TUs rebuilt) |
| RED | `cd build/tests && ./ArrangeToolsTest aScoreRefusesTicksTooLargeToSnap > <logs>/test-red-1.log 2>&1` | **1** |
| restore fix | `cd <wt> && git apply <logs>/prior-3471-code.patch` | 0 |
| rebuild | `cd <wt> && cmake --build build --target zene ArrangeToolsTest -j4 > <logs>/build-3-green.log 2>&1` | 0 |
| GREEN, slot | `cd build/tests && ./ArrangeToolsTest aScoreRefusesTicksTooLargeToSnap > <logs>/test-green-slot-2.log 2>&1` | 0 (`PASS`) |
| GREEN, family | `cd build/tests && ctest -R ArrangeToolsTest --output-on-failure > <logs>/test-green-2.log 2>&1` | 0 (1/1 passed) |
| gates (before commit) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > <logs>/gates-1.log 2>&1` | 0 (`RESULT: PASS`, 8/8 gates) |
| gates (after commit) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > <logs>/gates-2.log 2>&1` | 0 (`RESULT: PASS`, 8/8 gates, 1 changed file - this report) |
| completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> new-p12-227 > <logs>/submit-1.log 2>&1` | 0 (`RESULT: PASS - submit`) |

`<wt>` is `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-227`;
`<logs>` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-227.r1/logs`.

The RED output (`logs/test-red-1.log`):

```
FAIL!  : ArrangeToolsTest::aScoreRefusesTicksTooLargeToSnap() 'musicXmlOf(*clip, 4, 4, QStringLiteral("Big")).isEmpty()' returned FALSE. (note at 2147483646 for 1)
   Loc: [../../tests/src/core/ArrangeToolsTestParts1.h(470)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 500ms
```

I reverted the whole 3471 product change rather than only the `startsOf` guard because removing the guard alone leaves
the 64-bit snapping in place, and the note at 2147483646 then produces ~11.2 million measures before any assertion can
fire - the "impractical number of measures" the finding itself mentions. The full revert restores the shipped defect:
the note wraps in 32-bit snapping, the score is not refused, and the test fails at once.

## Test matrix

- Normal path: `ArrangeToolsTest::aClipBecomesAScore` (two measures, a chord and a tie across the bar line) and
  `aChordOfMixedLengthsBecomesVoices` (voices, `<backup>`, `<forward>`), both in the family run above, EXIT=0.
- Failure path: `aScoreRefusesTicksTooLargeToSnap` - empty score, `ControlErrorKind::Refused`, no file on disk.
- Exhaustion / boundary: the same test's three notes (`INT_MAX-1` for 1, `INT_MAX-10` for 20, `INT_MAX` for 0); the
  middle one's end wraps a 32-bit `int`, which is why `startsOf` adds `pos + length` in 64 bits.
- Reconfiguration: the time signature leg (`barTicksOf` returning 0) shares the same refusal at
  `ScoreExport.cpp:317-319`; it has no test of its own (see Other findings). Nothing in the arithmetic depends on
  project state, undo, or the audio engine.
- Audio thread: none of this runs there. Export is a control-thread file write (`QSaveFile`), and my product diff is
  empty, so no allocation, lock, wait or log was added to any audio path.
- Platforms: no product change, and the code involved uses `QXmlStreamWriter`, `std::optional`, `std::int64_t` only -
  Qt 5.15- and MSVC-compatible, as written by 3471.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** My product diff is
  empty (verdict ALREADY-FIXED); the change under test is the prior fix 90a3008549. Reverted and rebuilt:
  `./ArrangeToolsTest aScoreRefusesTicksTooLargeToSnap` EXIT=1 (`logs/test-red-1.log`, failing assertion at
  `ArrangeToolsTestParts1.h:470`, "note at 2147483646 for 1"). Restored and rebuilt: EXIT=0
  (`logs/test-green-slot-2.log`, `PASS`), and `ctest -R ArrangeToolsTest` EXIT=0 (`logs/test-green-2.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses fixed `tick_t` values
  (`std::numeric_limits<tick_t>::max()` minus 1 and 10, and the maximum itself), a freshly created in-memory
  `MidiClip`, and a `QTemporaryDir`. No clock, sleep, thread, timer or randomness.
- **The fix is at the cause and complete: every caller and sibling was checked.** The only callers of `musicXmlOf` are
  `src/core/ControlCommandsScoreExport.cpp:64` (which now maps the refusal to `Refused`, `:66-69`) and the tests in
  `ArrangeToolsTestParts1.h:395,444,470`. Inside `ScoreExport.cpp` every tick arithmetic is bounded: `snapped` (`:48`,
  64-bit), the note end (`:86-88`, added in 64 bits, `Note::endPos()` at `include/Note.h:344` is no longer used),
  `lastScoreTick` (`:52`), `barTicksOf` (`:55-59`), and `writeMeasures` (`:296-308`), whose `end + barTicks - 1` and
  `bars * barTicks` stay under `INT_MAX` by the bound in the evidence section. This cluster has no product change, so
  no other command, undo step or snapshot moved.
- **No collateral damage.** No product file changed, so old projects and saved data load exactly as before. Every
  snapped tick within `INT_MAX - 2*barTicks` produces the same score bytes as before; only values that used to overflow
  `int` are refused, with a `Refused` error and no file. I added no limit or check.
- **If your verdict is ALREADY-FIXED: the code (file:line) or the intended contract that shows it.**
  `src/core/ScoreExport.cpp:52` (`lastScoreTick`), `:89` (the refusal), `:296-300,:308` (the arithmetic it bounds),
  `:317-319` (refusal in `musicXmlOf`), `src/core/ControlCommandsScoreExport.cpp:66-69` (`Refused`, no file), and the
  existing regression test at `tests/src/core/ArrangeToolsTestParts1.h:459`. Commit 90a3008549 is an ancestor of HEAD
  (`git merge-base --is-ancestor 90a3008549 HEAD` EXIT=0), and the test goes red when that commit's product change is
  reversed (EXIT=1 above).

## Other findings

- A note whose snapped end is just under the limit (for example 2 billion ticks) is still accepted and writes millions
  of `<measure>` elements - slow and memory-hungry. This is pre-existing behaviour, and the finding's "cap the
  measures" suggestion is a policy decision that would reject exports that work today, so I did not add it. It is also
  listed in `docs/qwen-fixes-2026-10/cluster-3471.md`.
- The time-signature leg of the refusal (`barTicksOf` returning 0 for a bar longer than `INT_MAX/4`,
  `src/core/ScoreExport.cpp:55-59` and `:317-319`) has no test of its own.
- `Note::endPos()` (`include/Note.h:344-348`) still wraps a `TimePos` for positions near `INT_MAX`; `ScoreExport`
  stopped using it, but its other callers were not audited here.
