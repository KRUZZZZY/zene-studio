FALSE-POSITIVE

# Cluster 1609: "The reversibility test never verifies a successful inverse"

## The claim

The finding (against `tests/src/core/ReversibilityContractTest.cpp`, historical
line 459) says that file's `control.undo` coverage is only the irreversible
negative control, and that no test applies a reversible command and checks
that undo restores state — so a misclassified reversible command, or an
inverse that fails to restore, would still pass.

## Why it does not hold (checked on this branch; lines saved in `01-code-evidence.log`)

1. **The A16 suite is split by design into a CONTRACT half and an UNDO half.**
   `tests/src/core/ReversibilityContractTest.cpp:2-5` calls itself "the
   CONTRACT half of the SPEC A16 acceptance tests", and
   `tests/src/core/ReversibilityUndoTest.cpp:2-5` calls itself "the UNDO half".
   `tests/CMakeLists.txt:885-895` records the split explicitly: the record-
   bounds cases were "split out of ReversibilityContractTest to keep that file
   under the file-length ratchet", and the device cases were "split out of
   ReversibilityUndoTest" for the same reason. The named file is therefore
   only expected to hold the *table* to account (every command has a row,
   histogram, coalescing declaration, transaction bounds) plus the negative
   control at `ReversibilityContractTest.cpp:501-536`
   (`irreversibleUndoFailsTypedAndDoesNotUndoAnOlderStep`).

2. **Successful inverses are verified, repeatedly, in the UNDO half.**
   `REV_UNDO_OR_FAIL()` (`tests/src/core/ReversibilityTestSupport.h:49-56`,
   the shared "the undo worked" definition) is used throughout
   `ReversibilityUndoTest.cpp`, each time followed by a read-back of the
   pre-command state, for example:
   - `trackAddIsOneUndoableStep` (`ReversibilityUndoTest.cpp:95-107`):
     `track.add`, class asserted `true_inverse`/`reversible:true`, one
     `control.undo`, track count and track id asserted gone.
   - `scalarsAndFlowsUndoToTheirPreCommandState` (`ReversibilityUndoTest.cpp:178-258`):
     `transport.set_tempo` (apply, read back, undo, read back to the exact
     pre-command tempo, lines 180-187), `transport.seek`, `track.rename`,
     `track.set_mute`, `note.move`, `note.velocity_set`, `clip.move`,
     `clip.resize`, `clip.set_mute` — each applied, read back, undone once
     and read back.
   - `trackSetSoloIsOneUndoableStepForEveryTrack` (`:150-173`) and
     `mixerWritesUndoToTheirPreCommandState` (`:302-324`): one undo restores
     the recorded pre-command state for composite and mixer writes.
   The same pattern continues in the sibling splits:
   `ReversibilityUndoDeviceTest.cpp` (device verbs) and
   `ReversibilityRecordBoundsTest.cpp:191`.

3. **The misclassification scenario the finding worries about is covered.**
   `ReversibilityUndoTest.cpp:100-102` asserts the recorded transaction for
   `track.add` is class `true_inverse` with `reversible:true` *before*
   undoing it, and the scalar slot asserts state restoration for
   `transport.set_tempo`, whose table row is `TrueInverse`
   (`src/core/ControlReversibilityTableLive.cpp:80-83`) and whose handler
   records the journal checkpoint and the inverse `transport.set_tempo`
   with the previous bpm (`src/core/ControlCommandsTransport.cpp:280-300`).
   If that inverse stopped restoring the tempo, the UndoTest slot at
   `ReversibilityUndoTest.cpp:185-187` would fail.

So per-file the literal observation is right (the CONTRACT half contains no
successful-undo slot), but the finding's systemic claim — "No test applies a
reversible command and checks that undo restores state" — is false for the
A16 suite this file belongs to. No product code changed.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/1609.r1/logs`.
No command whose exit code is reported was piped.

| Step | Command | EXIT | Log |
|---|---|---|---|
| Build baseline (before any change; tree was clean) | `cmake --build build --target ReversibilityContractTest ReversibilityUndoTest -j4 > build-baseline.log 2>&1; echo EXIT=$?` | 0 | `build-baseline.log` |
| Baseline run of the pair named by the finding and its UNDO sibling | `ctest -R 'ReversibilityContractTest|ReversibilityUndoTest' --output-on-failure > test-baseline.log 2>&1; echo EXIT=$?` (from `build/tests`) | 0 (`2/2 Passed`) | `test-baseline.log` |
| Build the rest of the A16 family | `cmake --build build --target ReversibilityRecordBoundsTest ReversibilityUndoDeviceTest -j4 > build-2-reversibility-family.log 2>&1; echo EXIT=$?` | 0 | `build-2-reversibility-family.log` |
| Broad regex run (includes two unrelated matches, see Other findings) | `ctest -R Reversibility --output-on-failure > test-2-reversibility-family.log 2>&1; echo EXIT=$?` | 8 — the four `Reversibility*Test` binaries Passed; `ControlArmReversibilityTest` Not Run (binary not built) and `ControlReversibilityTranscript` Failed (plugin.list environment, see Other findings) | `test-2-reversibility-family.log` |
| Precise core-family run | `ctest -R '^Reversibility.*Test$' --output-on-failure > test-3-reversibility-core.log 2>&1; echo EXIT=$?` (from `build/tests`) | 0 (`4/4 Passed`: ReversibilityContractTest, ReversibilityRecordBoundsTest, ReversibilityUndoTest, ReversibilityUndoDeviceTest) | `test-3-reversibility-core.log` |
| Code-evidence capture | `sed -n` ranges of the cited lines into `01-code-evidence.log`; `sha256sum tests/src/core/ReversibilityUndoTest.cpp` | 0 | `01-code-evidence.log` |
| Gates (step 5) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-1609 > feature-check-final.log 2>&1; echo EXIT=$?` | see Gates below | `feature-check-final.log` |

No RED/GREEN run exists to report, because there is no fix to revert: this
verdict changes no product (or test) code, so the step-4b reverse-apply
procedure has no patch to reverse. The verification instead is the existing
UNDO-half suite above, run green at the untouched HEAD in this session.

## Gates

`feature_check.py` on the untouched tree already printed `RESULT: PASS`
(EXIT=0, `feature-check-baseline.log`: fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures PASS;
complexity and file-length "no new item in your files"). The final run after
this report was written printed the same table with EXIT=0
(`feature-check-final.log`, echoed unpiped as `EXIT=0`); this commit adds only this Markdown
report, so no registration, complexity or file-length item can be new.

## Self-check

- **Regression test FAILS with the product change reverted / PASSES with it:**
  not applicable — verdict FALSE-POSITIVE, no product change was made, so
  there is nothing to revert and no defect for a new test to catch (step 4b
  skipped for that reason, stated here rather than faked). The existing
  verification the finding says is missing was run instead:
  `ctest -R '^Reversibility.*Test$'` EXIT=0, 4/4 Passed
  (`test-3-reversibility-core.log`), which includes
  `ReversibilityUndoTest::scalarsAndFlowsUndoToTheirPreCommandState` applying
  `transport.set_tempo` and asserting undo restores the pre-command tempo.
- **Deterministic:** no test was added. The cited tests drive the control
  registry synchronously (`revtest::run`, `ReversibilityTestSupport.h:68-71`)
  with values read back from the model; no wall-clock, sleeps or races are
  involved in the slots cited.
- **Fix at the cause, callers and siblings checked:** no fix, and no code
  changed. Every sibling of the named file was checked for the missing
  coverage: `ReversibilityUndoTest.cpp` (many `REV_UNDO_OR_FAIL` round-trips),
  `ReversibilityUndoDeviceTest.cpp:207,223,248` and
  `ReversibilityRecordBoundsTest.cpp:191` (same macro), plus the named
  file's own negative control (`ReversibilityContractTest.cpp:501-536`).
  The coverage the finding asks for exists in exactly the file the CMake
  split record (`tests/CMakeLists.txt:885-895`) says it was split into.
- **No collateral damage:** `git status` before this report was written was
  clean and this commit touches only `docs/qwen-fixes-2026-10/cluster-1609.md`;
  old projects, saved data and all behaviour are unchanged. No limit or
  check was added.
- **FALSE-POSITIVE evidence:** `tests/CMakeLists.txt:885-895` (the split that
  moved the undo round-trips out of the named file),
  `tests/src/core/ReversibilityUndoTest.cpp:2-5` ("the UNDO half") with the
  round-trips at `:95-107` and `:178-187`, against
  `tests/src/core/ReversibilityContractTest.cpp:2-5` ("the CONTRACT half")
  whose only `control.undo` slot is the negative control at `:501-536`.
  The intended contract is the two-half split, and the undo half satisfies
  the finding's stated requirement. Lines captured in `01-code-evidence.log`.

## Other findings

- **Stale header bullet in both A16 halves (not fixed here).** Both
  `ReversibilityContractTest.cpp:8-14` and `ReversibilityUndoTest.cpp:7-14`
  still carry the pre-split bullet list claiming this file holds the
  contract "in both directions", including the reversible round-trip. In
  the CONTRACT half that bullet is now wrong (it is the UndoTest half's
  job), and in the UNDO half the irreversible bullet belongs to the
  CONTRACT half. The bullets are the likely reason the patrol scoped its
  claim to the wrong file. Left untouched: this verdict needs no code
  change, and a comment tidy-up is separable from the finding.
- **Unrelated baseline failures in the broad `Reversibility` regex
  (not fixed here).** In `test-2-reversibility-family.log` (EXIT=8):
  `ControlArmReversibilityTest` was Not Run because its binary was not built
  in this tree, and `ControlReversibilityTranscript` Failed with
  "plugin.list offered no loadable effect / no 'amplifier' device" in its
  later sections. Both reproduce at the untouched HEAD in this session and
  are outside this finding; the four core `Reversibility*Test` binaries
  passed in the same run.
