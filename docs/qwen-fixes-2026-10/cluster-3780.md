FIXED

# Cluster 3780 — Chord detection accepts an impossible pitch-class minimum

Finding: `src/core/ControlChordSupport.cpp` (Luna patrol, "BUG 17", historical lines 299-307).
Verdict: **REAL, FIXED** — `min_pitch_classes` is now bounded by the number of pitch classes (12)
wherever it is read and wherever it is published, so a threshold no key can answer is refused typed
instead of being accepted and answered with an empty list.

## Verdict and evidence

**REAL.** There are twelve pitch classes (`include/ChordVocabulary.h:158`:
`pitchClassOf(key) = ((key % 12) + 12) % 12`), so a slice can sound at most twelve distinct classes;
`ChordDetect::detectChords()` reads the threshold as an `int` and skips every slice whose distinct
count is below it (`src/core/ChordDetect.cpp:110`, `:121`). Before the fix the reader accepted up to
13 (`src/core/ControlChordSupport.cpp:310`, `readOptionalTicks(..., 1, 13, ...)`), so
`min_pitch_classes: 13` passed the schema, reached the detector, matched nothing and came back `ok`
with `count: 0`.

Measured on this branch before the fix: the new test fails at its first behavioural assertion,
`'!tooMany.ok' returned FALSE (a minimum no key can meet was accepted)`
(`tests/src/core/ControlChordCommandsTest.cpp:243`, log `test-2-red.log`, EXIT=8).

The same impossible bound was PUBLISHED three times: `chord.detect`'s arguments
(`src/core/ControlCommandsChord.cpp:317`), the option `chord.detect` echoes back in its result
(`src/core/ControlCommandsChord.cpp:324`), and `chord.detect_to_track`'s arguments
(`src/core/ControlCommandsChordEdit.cpp:454`) — all `integerProperty(1, 13)` — plus the three
matching entries of the committed offline surface
(`tools/mcp-zene-control/zene_control/commands_snapshot.json:3806`, `:3869`, `:3897`).

## The fix (cause, complete)

One definition of the bound, used by the reader and by all three published schemas:

- `include/ControlChordSupport.h:63-68` — `constexpr int MaxPitchClasses = 12`, with the reason
  (twelve classes exist, so no slice can meet a higher threshold) recorded next to it.
- `src/core/ControlChordSupport.cpp:310` — `readDetectOptions()` reads `min_pitch_classes` with
  `readOptionalTicks(..., 1, MaxPitchClasses, ...)` instead of `1, 13`.
- `src/core/ControlCommandsChord.cpp:317` and `:324`, `src/core/ControlCommandsChordEdit.cpp:454` —
  the three schemas state `integerProperty(1, MaxPitchClasses)`.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json:3806`, `:3869`, `:3897` — the three
  published maxima move from 13 to 12, nothing else in the file changes.

Why a schema change is the right fix and not collateral damage: the registry validates arguments
against the command's `argsSchema` BEFORE the handler runs (`src/core/ControlRegistry.cpp:255`), so
13 is now a typed `InvalidArgs` naming the bound — `"min_pitch_classes: 13 is above the maximum 12"`
(`src/core/ControlSchema.cpp:96-97`) — which is discoverable from `control.commands_list` because
the schema is what it publishes. No control command was added or removed, so the
ControlCommandsSnapshot canary does not move (it compares ids), and that test still passes.

The snapshot was updated in place rather than regenerated: a `snapshot_commands.py --socket` capture
from this worktree rewrites the whole 940-entry provenance block (binary path, sha, lane, captured_at)
of a file last captured from another lane, which is unrelated churn. The claim that the three numbers
are the binary's own is measured instead: `live-schema-check.py` starts the built `zene`, asks it for
`control.commands_list` and compares — `chord.detect` args, `chord.detect` result and
`chord.detect_to_track` args all report `live maximum 12, snapshot maximum 12, schema identical: True`
(`live-schema-check.log`, EXIT=0).

## Callers and siblings checked

- `readDetectOptions()` has exactly two callers: `chord.detect`
  (`src/core/ControlCommandsChord.cpp:196`) and `chord.detect_to_track`
  (`src/core/ControlCommandsChordEdit.cpp:312`). They are the only commands that take
  `min_pitch_classes` (repo-wide search), and both are bounded by the same constant.
- The engine half, `ChordDetect::DetectOptions::minPitchClasses` (`include/ChordDetect.h:66-68`), is
  deliberately unchanged: it is a pure function with no error channel whose documented contract is
  "a slice with fewer distinct classes is not reported"; 13 is no longer reachable from the wire, and
  narrowing the struct would make an in-process caller's mistake silently mean something else.
- The lower bound is untouched (1) and asserted so; the default (2) is untouched.
- The result echo (`ControlCommandsChord.cpp:210`) can now only be 1..12, so the result schema and
  the reader agree; the key estimate's `pitch_classes` result field was already `0..12`
  (`src/core/ControlChordSupport.cpp:217`).
- `chord.set/remove/clear/get_state/progression_list/track_write/progression_generate/follow_set`
  do not take the option, so nothing else in the group changes.

## Regression test

`tests/src/core/ControlChordCommandsTest.cpp` (existing surface test for this area):

- `:71-83` `publishedPitchClassMaximum()` — reads the `maximum` a command publishes for the property,
  off `argsSchema`/`resultSchema`, returning -1 when the command or property is gone so a removed
  schema fails rather than passes (CCN 1).
- `:227-279` `thePitchClassMinimumCannotExceedTheTwelvePitchClasses()` — the behaviour: 13 is
  `InvalidArgs` on `chord.detect` and on `chord.detect_to_track`, with "above the maximum 12" in the
  message; the write half changes nothing (track still empty, `undoDepth()` unchanged); 0 is still
  `InvalidArgs`; 12 is accepted and echoed back, and a clip holding a triad is below it (`count: 0`);
  a twelve-note cluster is exactly one slice that meets it (`count: 1`), so 12 is reachable and not
  an over-strict limit.
- `:281-289` `thePitchClassBoundIsPublishedAsTwelve()` — the same bound where it is published (the
  three surfaces above).

Deterministic: no timing, sleeps, threads or clocks. Every value is injected through the product's
own commands (`track.add`, `clip.add`, `note.add`) and every reading is taken off the wire through
`ControlRegistry::invoke`, the entry the socket dispatches to.

## Command evidence

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3780`.
`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/3780.r1/logs`. Each EXIT is the `EXIT=` line
that command wrote into its own log; none were piped.

| Purpose | Exact command | EXIT |
|---|---|---|
| Build the test target, first (single-slot) test | `cd <worktree> && cmake --build build --target ControlChordCommandsTest -j4 > LOGS/build-1-red.log 2>&1; echo EXIT=$?` | 0 |
| RED, first version | `cd <worktree>/build/tests && ctest -R ControlChordCommandsTest --output-on-failure > LOGS/test-1-red.log 2>&1; echo EXIT=$?` | **8** — `FAIL! ... 13 vs 12` |
| Build the split two-slot test | `cd <worktree> && cmake --build build --target ControlChordCommandsTest -j4 > LOGS/build-2-red.log 2>&1; echo EXIT=$?` | 0 |
| **RED**: both slots, old product code | `cd <worktree>/build/tests && ctest -R ControlChordCommandsTest --output-on-failure > LOGS/test-2-red.log 2>&1; echo EXIT=$?` | **8** — `'!tooMany.ok' returned FALSE` at `:243`; `13 vs 12` at `:287` |
| Build with the fix (`zene` relinked, header changed) | `cd <worktree> && cmake --build build --target zene ControlChordCommandsTest -j4 > LOGS/build-3-green.log 2>&1; echo EXIT=$?` | 0 |
| **GREEN** | `cd <worktree>/build/tests && ctest -R ControlChordCommandsTest --output-on-failure > LOGS/test-3-green.log 2>&1; echo EXIT=$?` | **0** |
| The two slots by name | `cd <worktree>/build/tests && ./ControlChordCommandsTest thePitchClassMinimumCannotExceedTheTwelvePitchClasses thePitchClassBoundIsPublishedAsTwelve > LOGS/test-10-slots.log 2>&1; echo EXIT=$?` | **0** — `Totals: 4 passed, 0 failed` |
| Build the chord family | `cd <worktree> && cmake --build build --target ChordDetectTest ChordTrackTest ChordProgressionTest ControlChordWriteTest ChordProgressionPanelTest -j4 > LOGS/build-4-family.log 2>&1; echo EXIT=$?` | 0 |
| Chord family (`ctest -R Chord`) | `cd <worktree>/build/tests && ctest -R Chord --output-on-failure > LOGS/test-6-family.log 2>&1; echo EXIT=$?` | 0 — **7/7 passed** |
| Live binary vs committed snapshot schemas | `cd LOGS && QT_QPA_PLATFORM=offscreen python3 live-schema-check.py > live-schema-check.log 2>&1; echo EXIT=$?` | **0** — three entries `maximum 12`, `schema identical: True` |
| 4b: save and reverse the product hunks | `cd <worktree> && git diff -- include/ControlChordSupport.h src/core/ControlChordSupport.cpp src/core/ControlCommandsChord.cpp src/core/ControlCommandsChordEdit.cpp tools/mcp-zene-control/zene_control/commands_snapshot.json > LOGS/fix.patch; echo DIFF_EXIT=$?; git apply -R LOGS/fix.patch; echo REVERSE_EXIT=$?` | DIFF_EXIT=0, REVERSE_EXIT=0 |
| 4b: rebuild without the fix | `cd <worktree> && cmake --build build --target zene ControlChordCommandsTest -j4 > LOGS/build-5-reverted.log 2>&1; echo EXIT=$?` | 0 |
| 4b: **RED again** | `cd <worktree>/build/tests && ctest -R ControlChordCommandsTest --output-on-failure > LOGS/test-7-reverted.log 2>&1; echo EXIT=$?` | **8** — same two failures |
| 4b: re-apply the fix | `cd <worktree> && git apply LOGS/fix.patch; echo REAPPLY_EXIT=$?` | REAPPLY_EXIT=0 |
| 4b: rebuild with the fix | `cd <worktree> && cmake --build build --target zene ControlChordCommandsTest -j4 > LOGS/build-6-restored.log 2>&1; echo EXIT=$?` | 0 |
| 4b: **GREEN again** | `cd <worktree>/build/tests && ctest -R ControlChordCommandsTest --output-on-failure > LOGS/test-8-restored.log 2>&1; echo EXIT=$?` | **0** |
| Schema/registry surface | `cd <worktree> && cmake --build build --target ControlRegistryTest -j4 > LOGS/build-7-registry.log 2>&1; echo EXIT=$?` then `cd <worktree>/build/tests && ctest -R 'ControlRegistryTest\|ControlCommandsSnapshot' --output-on-failure > LOGS/test-9-schema-surface.log 2>&1; echo EXIT=$?` | 0, then **0** — 2/2 passed |
| Gates | `cd <worktree> && FEATURE_CHECK_LOG_DIR=LOGS/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1; echo EXIT=$?` | **0** — `RESULT: PASS` |

Gate table (`gates-1.log`): fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression
PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity "no new item in your
files" PASS, file-length "no new item in your files" PASS, `RESULT: PASS`, EXIT=0.

## Registration, realtime, undo

- No new product file, so `tests/fork-sources.txt` is unchanged (`include/ControlChordSupport.h` is
  already listed at line 1140; `fork-sources` and `all-sources-reproduce` PASS). No inherited file
  changed, so `tests/upstream-modifications.txt` is unchanged.
- Realtime: nothing added runs on the audio path. The changed code is the control layer's argument
  reader and schema builders (main/control thread); no allocation, lock, wait, I/O or log statement
  is added anywhere, and no audio-path file is touched.
- Undo: unchanged. The schema refusal happens in `ControlRegistry::dispatch` before the handler, so a
  refused detection records no step and cannot half-write; asserted with
  `Engine::projectJournal()->undoDepth()` before and after.

## Other findings

- The earlier patrol record `docs/bunny-fixes-2026-10-05/control/batch-01.md:126-133` marked this
  SKIPPED-SCOPE because lowering the bound also edits the three published schemas. This job owns the
  schema, so the sibling inconsistency it deferred is closed here, and the snapshot's three entries
  are updated with it.
- `docs/CHORD-TRACK.md:148` and `:153` list `min_pitch_classes` among the args without stating a
  range, so no manual text contradicts 12; no manual change is needed (doc-figures gate PASS).
- `ChordDetect::DetectOptions::minPitchClasses` (`include/ChordDetect.h:68`) remains an unbounded
  `int` for in-process callers. Not changed: it is a pure function that documents "fewer distinct
  classes is not reported", it has no error channel, and the wire no longer admits an impossible
  value. Recorded here so the next reader knows the choice was made, not missed.

## Self-check

Answers to the six ASK items of `submit_check.py` for a fix (`submit-1.log`: `RESULT: PASS - submit`,
EXIT=0). The fifth applies only to an ALREADY-FIXED or FALSE-POSITIVE verdict; it is answered as such.

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
   (`git apply -R LOGS/fix.patch`, REVERSE_EXIT=0; rebuild `build-5-reverted.log` EXIT=0):
   `ctest -R ControlChordCommandsTest` exits **8**, `FAIL! ... '!tooMany.ok' returned FALSE` at
   `tests/src/core/ControlChordCommandsTest.cpp:243` and `13 vs 12` at `:287` (`test-7-reverted.log`).
   Restored (`git apply LOGS/fix.patch`, REAPPLY_EXIT=0; rebuild `build-6-restored.log` EXIT=0): the
   same command exits **0** (`test-8-restored.log`). The pre-fix pair `test-2-red.log` (EXIT=8) and
   `test-3-green.log` (EXIT=0) agrees.
2. **Deterministic.** No wall clock, sleeps, timers, threads or randomness. Values are injected
   through the product's own commands and the assertions are synchronous readings off
   `ControlRegistry::invoke`: 13 and 12 and 0 as `min_pitch_classes`, three notes at tick 0 for the
   triad, twelve notes at tick 0 for the cluster, and `Engine::projectJournal()->undoDepth()` as the
   "nothing recorded" seam.
3. **Fix at the cause and complete.** The cause is one bound stated in four places; it now has one
   definition (`include/ControlChordSupport.h:68`) that the reader (`ControlChordSupport.cpp:310`)
   and all three schemas (`ControlCommandsChord.cpp:317`, `:324`,
   `ControlCommandsChordEdit.cpp:454`) use, with the offline surface updated to match and verified
   against the live binary (`live-schema-check.log`). `readDetectOptions()`'s only two callers are the
   two commands; no other command takes the option; the result echo and its schema cannot disagree.
4. **No collateral damage.** Nothing persisted changes: the bound lives in argument validation and in
   the published surface, not in project XML, and no loader/save path was touched, so old projects
   load exactly as before. A legitimate caller is not rejected: 12 — the largest satisfiable value —
   is accepted and proved reachable by a twelve-class cluster, and 1..11 behave as before (the
   existing detection tests and the six other chord-family binaries pass, `test-6-family.log` 7/7
   EXIT=0). The only callers that change behaviour are those that asked for 13, a request that could
   never match anything. No control command was added, so the ControlCommandsSnapshot canary is
   untouched (`test-9-schema-surface.log`, 2/2 EXIT=0).
5. **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so no contract citation is owed; the
   reachability evidence is in the Verdict section (`include/ChordVocabulary.h:158`,
   `src/core/ChordDetect.cpp:110,121`, `src/core/ControlChordSupport.cpp:310` before the fix).
6. **Sibling commands in the changed files.** `chord.get_state`, `chord.progression_list`,
   `chord.set`, `chord.remove`, `chord.clear`, `chord.track_write`, `chord.progression_generate` and
   `chord.follow_set` do not take `min_pitch_classes`, so none of them is affected; `chord.detect`
   (read) and `chord.detect_to_track` (write) are the two that do, and both are fixed and asserted.
