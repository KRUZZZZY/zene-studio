FALSE-POSITIVE

# Cluster new-p9-73 — `warp.add` ignores marker application failure

Finding (Luna patrol, BUG 8, `clef_tier: new:needs_context`, confidence low):
`src/core/ControlCommandsWarpEdit.cpp:203` calls
`applyMarkers(clip, next, count + 1, &error);` and drops the result, so "if the clip setter
refuses a value-valid marker set, the command can report an added marker even though the clip
did not accept it". Line 203 is still that exact call on this branch.

## Verdict: the result is dropped, but the refusal it guards cannot happen in this code

The dropped result is real, and it is the only unchecked one of the family: `warp.move`
(`src/core/ControlCommandsWarpEdit.cpp:243`), `warp.remove` (`:276`), `warp.set` (`:303-306`)
and `warp.quantize` (`src/core/ControlCommandsWarpQuantize.cpp:117`) all check it. What is not
real is the reported consequence, because `warp.add` has already validated the identical set,
with the identical predicate, two statements before `:203` — so `applyMarkers` cannot return
false there:

| # | Evidence | Where |
|---|---|---|
| 1 | `warp.add` validates **the same span** (`next.data()`, `count + 1`) with **the same predicate** (`WarpMarkers::set`) before the checkpoint and the write, and refuses a non-monotonic add with `InvalidArgs` | `src/core/ControlCommandsWarpEdit.cpp:181-199` |
| 2 | the capacity case is refused even earlier (`count >= WarpMarkers::MaxMarkers` -> `Refused`), so the `size() > MaxMarkers` check inside `applyMarkers`/`set()` can never be the branch that trips from this caller (`count + 1 <= 128` always) | `src/core/ControlCommandsWarpEdit.cpp:183-188` |
| 3 | `applyMarkers` returns false only when `candidate.set(wanted)` fails or `clip->setWarpMarkers(wanted)` returns false; both receive that same span | `src/core/ControlCommandsWarp.cpp:248-259` |
| 4 | `SampleClip::setWarpMarkers` returns false only when its own `candidate.set(markers)` fails; every other statement on the success path is unconditional | `src/core/SampleClip.cpp:709-722` |
| 5 | `WarpMarkers::set` is a pure function of the span: capacity, sort by source frame, then refuse a duplicate source frame or a non-increasing offset tick | `include/WarpMarkers.h:284-305` |
| 6 | past that check the write cannot refuse: `publishWarp` is `void` and publishes unconditionally | `src/core/Clip.cpp:849-855` |

Same control thread, same buffer, same pure predicate: whenever `applyMarkers`'s internal check
fails, the check at `:192` has already returned `InvalidArgs`. So `:203` is reached only with a
set that `SampleClip::setWarpMarkers` accepts, `applyMarkers` returns true, and the "reported an
add the clip did not accept" outcome cannot occur.

## Negative control: the symptom appears only when the guard is deleted (run here, reverted)

Rather than trust the reading, I deleted exactly the pre-check at `:191-199` and nothing else
(`logs/experiment-precheck-removed.diff`), rebuilt and ran the group's own test:

- shipped code: `refusalsAreTypedAndChangeNothing` passes; a duplicate `warp.add` is
  `InvalidArgs` (`tests/src/core/ControlWarpCommandsTest.cpp:315-320`);
- pre-check deleted: the same test fails at `QCOMPARE(duplicate.ok, false)`
  (`../../tests/src/core/ControlWarpCommandsTest.cpp(318)`), `Actual (duplicate.ok): 1`,
  `Expected (false): 0`, with the marker set unchanged — that is the dropped result reporting an
  add the clip refused, i.e. the finding's scenario.

So the finding's premise ("if the clip setter refuses a value-valid marker set") is satisfiable
only by removing the code that exists to refuse first. The experiment was reverted with
`git checkout -- src/core/ControlCommandsWarpEdit.cpp` (exit 0), `git status --short` printed
nothing, and this branch's commit carries no product change.

## Commands run in this session

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-73`,
build tree `build/`, log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-73.r1/logs`.
Every row below is copied from the session's logs; the test rows were run from `build/tests`.

| # | Command | Exit |
|---|---|---|
| 1 | `cmake --build build --target ControlWarpCommandsTest -j4 > logs/build-1.log 2>&1` | 0 (`BUILD_EXIT=0`) |
| 2 | `ctest -R '^ControlWarpCommandsTest$' --output-on-failure > logs/test-1.log 2>&1` | 0 (`TEST_EXIT=0`, `1/1 ... Passed`) |
| 3 | experiment: pre-check deleted, `cmake --build build --target ControlWarpCommandsTest -j4 > logs/build-2.log 2>&1` | 0 (`BUILD_EXIT=0`) |
| 4 | `ctest -R '^ControlWarpCommandsTest$' --output-on-failure > logs/test-2.log 2>&1` | 8 (`TEST_EXIT=8`, `FAIL! refusalsAreTypedAndChangeNothing ... Actual (duplicate.ok): 1`) |
| 5 | `git checkout -- src/core/ControlCommandsWarpEdit.cpp` then `git status --short` | 0, empty |
| 6 | `cmake --build build --target ControlWarpCommandsTest -j4 > logs/build-3.log 2>&1` | 0 (`BUILD_EXIT=0`) |
| 7 | `ctest -R '^ControlWarpCommandsTest$' --output-on-failure > logs/test-3.log 2>&1` | 0 (`TEST_EXIT=0`, `1/1 ... Passed`) |
| 8 | `cmake --build build --target WarpMarkersTest -j4 > logs/build-4.log 2>&1` | 0 (`BUILD_EXIT=0`) |
| 9 | `ctest -R '^(ControlWarpCommandsTest\|WarpMarkersTest)$' --output-on-failure > logs/test-4.log 2>&1` | 0 (`TEST_EXIT=0`, `2/2` passed) |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1` (after the report was committed) | 0 (`GATES_EXIT=0`, `RESULT: PASS`, 8/8 PASS, `1 changed files`) |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-73 > logs/submit-1.log 2>&1` | 0 (`SUBMIT_EXIT=0`, `RESULT: PASS - submit`) |

The `ctest` runs are from `build/tests`; `logs/` stands for the absolute log folder above. Row 10
was first run before the commit too (`logs/gates-1.log`, `GATES_EXIT=0`, `RESULT: PASS` with `0
changed files`), which is why it was repeated afterwards. `logs/submit-1.log` records the
completion check on this branch; it lists the five ASK items that the `## Self-check` section
below answers, and reports `PASS - submit`. Both were run again on this branch's final commit:
`logs/gates-3.log` (`GATES_EXIT=0`, `RESULT: PASS`, 8/8 PASS) and `logs/submit-2.log`
(`SUBMIT_EXIT=0`, `RESULT: PASS - submit`, no FAIL).

## Self-check

Answers to the pre-submit ASK list. Verdict is claim-only (FALSE-POSITIVE), so there is no
product change and therefore no RED/GREEN pair of my own; the negative control stands in for it.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit
   codes)."** There is no product change to revert — the verdict is FALSE-POSITIVE and the only
   committed file is this report. The equivalent control, run here: with the pre-check deleted
   (the only way to reach the line the finding cites) `ControlWarpCommandsTest` exits 8 and the
   existing refusal assertion fails (`logs/test-2.log`); restored, the same target exits 0
   (`logs/test-3.log`), and the group plus the value-type test exit 0 together
   (`logs/test-4.log`). Adding the one-line `if (!applyMarkers(...)) { return error; }`
   hardening would change no observable behaviour (evidence rows 1-6), so a test for it would
   pass with the line reverted — a test that proves nothing, which is exactly what step 4b
   forbids. That is why it is not in this commit.

2. **"The test is deterministic: no wall-clock timing, sleeps or races."** No new test. The
   tests used as evidence are existing ones and are deterministic: `ControlWarpCommandsTest`
   drives `ControlRegistry::invoke` with literal arguments and literal marker values on one
   thread (`tests/src/core/ControlWarpCommandsTest.cpp:311-320`), and `WarpMarkersTest` exercises
   a pure value type (`tests/src/core/WarpMarkersTest.cpp:167-211`). No wait, sleep or timer is
   involved; `logs/test-1.log`, `test-3.log` and `test-4.log` show identical, sub-second runs.

3. **"The fix is at the cause and complete: every caller and sibling of what you changed was
   checked and stays consistent."** Nothing is changed, so nothing can drift. For completeness
   I walked every caller of the helper the finding names: `applyMarkers` has exactly five call
   sites — `warp.add` (`src/core/ControlCommandsWarpEdit.cpp:203`), `warp.move` (`:243`),
   `warp.remove` (`:276`), `warp.set` (`:303`) and `warp.quantize`
   (`src/core/ControlCommandsWarpQuantize.cpp:117`); the other four check the result, and its
   only declaration besides the definition is `include/ControlWarpSupport.h:120`. Its only
   producer is `SampleClip::setWarpMarkers` (`src/core/SampleClip.cpp:709`), whose runtime
   callers inside the product are that one line in `applyMarkers`; the rest of the call sites are
   tests that build fixtures.

4. **"No collateral damage: old projects and saved data still load as before, and any limit or
   check you added does not hit other callers that legitimately exceed it."** No code, schema,
   command id or limit changed, so nothing can be re-read differently; `git diff` for this
   cluster contains this report only. The project-file reader is untouched
   (`src/core/Clip.cpp:787-847`), and the refusal predicate itself is unchanged
   (`include/WarpMarkers.h:284-305`).

5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** The table above: `src/core/ControlCommandsWarpEdit.cpp:181-199`
   (identical pre-validation), `:183-188` (capacity refused earlier),
   `src/core/ControlCommandsWarp.cpp:248-259` (single refusal condition),
   `src/core/SampleClip.cpp:709-722` (refuses only on the same predicate),
   `include/WarpMarkers.h:284-305` (that predicate, pure), `src/core/Clip.cpp:849-855` (the write
   cannot refuse). Together they make `:203` unreachable with a refused set.

## Other findings

1. The dropped result at `src/core/ControlCommandsWarpEdit.cpp:203` is a latent landmine, not a
   defect today: the negative control above is its reproduction. If the pre-check at `:191-199`
   is ever removed, or `SampleClip::setWarpMarkers` gains a second refusal reason, `warp.add`
   will report success for a refused set. Whoever makes such a change should, in the same
   commit, check the result as the four sibling handlers do. It is not changed here because no
   observable behaviour would move, so the required failing test cannot exist.
2. Nothing else was noticed in this area.
