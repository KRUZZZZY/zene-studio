ALREADY-FIXED

# Cluster new-p23-18 — landRecoveredTake reports a placed track even if the clip was not created

Branch `bugs/qwen-new-p23-18`. The defect described by the finding is real in the base code, but this branch already
carries the fix: commit `1794ab5d15` (cluster new-p23-22, "place a recovered take only when its clip holds the file")
is an ancestor of HEAD. No product file is changed by this job; this report is the only changed file.

## Finding

Luna BUG 2: `landRecoveredTake` (`src/core/ControlCommandsRecordingPlace.cpp`, finding line 62) ignored
`createClip`'s result and returned the track id anyway, so `record.recovery_place` reported a placed sample track with
no clip or audio attached.

## Evidence (current tree)

1. **The pre-fix shape is exactly the finding.** `git show 1794ab5d15^:src/core/ControlCommandsRecordingPlace.cpp`
   (shown at lines 61-70) reads:

   ```
   if (auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)))) { clip->setSampleFile(audio); }
   return trackIdOf(track);
   ```

   `createClip`'s null result is discarded and the track id is returned regardless — no clip, no audio, reported as
   placed.

2. **The fix is on this branch.** `git merge-base --is-ancestor 1794ab5d15 HEAD` → EXIT 0.
   Current `src/core/ControlCommandsRecordingPlace.cpp:59-77` (`landRecoveredTake`):
   - `:68` `auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));`
   - `:69` the sample file is set only when the cast succeeds;
   - `:71-75` `if (clip == nullptr || clip->sampleFile().isEmpty()) { removeTrack(track); return QString(); }`.
   `SampleClip::setSampleFile` returns `void` (`include/SampleClip.h:301`), so the empty-`sampleFile()` test is the
   "setSampleFile fails" check the finding asks for: a file no decoder reads leaves the clip on the empty buffer with no
   file name.
   `:76` `return trackIdOf(track);` is reached only when the clip exists and names the file.

3. **Both callers are complete.** `:114` (first placement) refuses with `ControlErrorKind::Refused` and rewrites the
   journal back to the offered state, recording no undo step; `:130` (redo) declines the redo and keeps the step on
   the redo stack. `removeTrack` is the plain structural helper (`src/core/ControlEditSupport.cpp:462`), so the failed
   placement adds nothing to the undo history.

4. **No leak on the success path.** `trackIdOf` answers empty only for a null track
   (`src/core/ControlVocabulary.cpp:143-146` → `trackId(track->id())`), and `track` is non-null there, so a landed
   track is always reported and no track can be left behind.

## Regression test (already on the branch; red/green re-measured here)

`tests/src/gui/RecordingRecoveryMenuTest.cpp`:

- `aTakeThatDoesNotDecodeIsNotPlaced` (:514): writes a WAV whose fmt chunk declares 0 bits per sample, asserts the
  premise (`!SampleDecoder::decode(take).has_value()`), then requires `record.recovery_place` to be refused and typed
  `Refused`, with no track added, no undo step, and the journal still `in_progress`.
- `aPlaceThatCannotLandRecordsNoUndoStep` (:544): drives the first placement through the existing synchronous seam
  `control::setRecoveredTakeFailsForTest`, reset before any assertion, and requires no track and no undo step.

Deterministic: fixed take bytes, a synchronous seam, no clocks, sleeps or threads.

## Commands and EXIT codes

Log folder `LOG = /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-18.r1/logs`. All commands run in the worktree
unless the table says otherwise.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Baseline build | `cmake --build build --target RecordingRecoveryMenuTest -j4` | 0 | `build-1.log` |
| Baseline test | `cd build/tests && ctest -R RecordingRecoveryMenuTest --output-on-failure` | **0** | `test-1-green-baseline.log` (1/1 passed) |
| Revert the guard | `git show 1794ab5d15 -- src/core/ControlCommandsRecordingPlace.cpp > LOG/guard-revert.patch` | 0 | — |
| Revert the guard | `git apply -R LOG/guard-revert.patch` | 0 | — |
| Reverted build | `cmake --build build --target RecordingRecoveryMenuTest -j4` | 0 | `build-2-prefix.log` |
| **RED test** | `cd build/tests && ctest -R RecordingRecoveryMenuTest --output-on-failure` | **8** | `test-2-red.log` |
| Restore the fix | `git apply LOG/guard-revert.patch` | 0 | — (`git status --porcelain` empty afterwards) |
| Family build | `cmake --build build -j4 --target ControlRecordingRoutesTest RecordingInputPathTest RecordingCrashLossTest RecordingRealtimeTest RecordingPassTest RecordingLatencyTest TwoTrackRecordingHarness RecordingRecoveryMenuTest` | 0 | `build-3-green-family.log` |
| **GREEN family** | `cd build/tests && ctest -R Recording --output-on-failure` | **0** | `test-3-family-green.log` (9/9 passed) |
| Gates as written | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **1** | `gates-1.log` |

**RED evidence** (`test-2-red.log`): `aTakeThatDoesNotDecodeIsNotPlaced` fails at
`tests/src/gui/RecordingRecoveryMenuTest.cpp(533)`: `'!placed.ok' returned FALSE` — the command reported success with no
audio, the finding's exact symptom; `aPlaceThatCannotLandRecordsNoUndoStep` fails at `:566` with undo depth 3 where 2 is
expected. Totals: 12 passed, 2 failed. With the guard restored the same binary passes inside the family run
(`test-3-family-green.log`: `RecordingRecoveryMenuTest ....... Passed`, 9/9 family tests passed, ctest EXIT 0) and had
already passed 1/1 in `test-1-green-baseline.log`.

**Gates.** `feature_check.py` is refused before any gate runs, by the lane guard, at its base-baseline checkout
(`gates-1.log`):

```
bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not
allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
```

I did not work around the guard or seed its baseline cache. The eight gate commands it wraps were run directly in the
worktree (`gates-2-direct.log`, one log per gate):

| Gate | Command | EXIT |
| --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 |
| check-namespace | `tests/scripted/check-namespace` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 |
| complexity (ratchet) | `bash tests/complexity-gate.sh --check` | **2** — `lizard is not installed — run: pip install lizard`; 0 REGRESSION lines |
| file-length (ratchet) | `bash tests/file-length-gate.sh --check` | 0 — `PASS (check mode: no regressions; baseline not written)`; 0 REGRESSION lines |

Both ratchet gates can only fail on an item in a file this branch changed, and the only changed file is this report
(`docs/…/cluster-new-p23-18.md`); the file-length run lists no item in it, and the complexity gate produced no listing at
all because `lizard` is absent from this box.

## Self-check

1. **The regression test fails with the product change reverted and passes with it.** Reverting the fix's hunk
   (`git apply -R LOG/guard-revert.patch`, EXIT 0) and rebuilding (`build-2-prefix.log`, EXIT 0) makes
   `ctest -R RecordingRecoveryMenuTest` exit **8** with both tests failing at `:533` and `:566`
   (`test-2-red.log`); restoring it (`git apply`, EXIT 0) makes the same family exit **0** with 9/9 passing
   (`test-3-family-green.log`). The product change is commit `1794ab5d15`, already on this branch; this job authored no
   product change.
2. **Deterministic.** The take bytes are fixed (`writeWav(take, kFrames, 0)`), the failure is injected through the
   existing synchronous seam `control::setRecoveredTakeFailsForTest`, and the decode premise is asserted before the
   command runs. No clocks, sleeps or threads.
3. **Cause and complete.** The cause is the unchecked clip and sample file in `landRecoveredTake`, guarded at `:71-75`.
   Both callers (`:114` first placement, `:130` redo) were read: both treat an empty id as failure and neither records an
   undo step for it. `removeTrack` (`src/core/ControlEditSupport.cpp:462`) and `trackIdOf`
   (`src/core/ControlVocabulary.cpp:143-146`) were checked for leaks and cannot leave a track behind. `landRecoveredTake`
   has no other caller (grep: `:62`, `:114`, `:130`). The clip-null half of the guard is unreachable through
   `SampleTrack::createClip`, so the test proves the sample-file half — the reachable one and the one the finding names
   in its `when`.
4. **No collateral damage.** This job changes no product, test, data or registration file; the only commit is this
   report. `record.recovery_place`'s behaviour on old projects, project load/save and the journal format are untouched.
   The `-R Recording` family (9 tests, including the live-instance Python test `ControlRecordingRecovery`) passes with
   the code as committed.
5. **ALREADY-FIXED evidence.** `src/core/ControlCommandsRecordingPlace.cpp:71-75` contains the "remove the track and
   return an empty id" cleanup for both a missing clip and an unnamed clip, `:76` is reachable only with a loaded file,
   and commit `1794ab5d15` that introduced it is an ancestor of HEAD (`git merge-base --is-ancestor` EXIT 0). The
   pre-fix body in the same file's history is the finding verbatim.
6. **Gates.** Seven of the eight gates pass directly (the six simple gates and the file-length ratchet, exit 0);
   `feature_check.py` cannot run because the lane guard refuses the
   base-baseline checkout in `qwen/gate-baselines/tree` (`gates-1.log`), and the complexity gate cannot run because
   `lizard` is not installed on this box. Both are environment limits, reported here rather than worked around; the
   `submit_check.py` row `gates (feature_check.py)` therefore stays FAIL.

## Other findings

Recorded by the twin cluster (`docs/qwen-fixes-2026-10/cluster-new-p23-22.md`), not re-verified here and not fixed in
this job: the same unchecked-`setSampleFile` shape in `src/core/ControlCommandsBounceLand.cpp` (`landTrack`) and
`src/core/ControlCommandsBrowserMedia.cpp` (`loadAsSampleTrack`), an unchecked `createClip` in
`src/core/ControlCommandsConsolidate.cpp`, and an unchecked `AafImportBuild.cpp` allocation.
