FALSE-POSITIVE

# Cluster new-p23-26 - session.get_state may publish the wrong column set

The finding claims the loop at `src/core/ControlCommandsSession.cpp:297` is bounded by
`SessionScheduler::PublishedColumns` rather than "the song's actual track/column count", so columns "can be
omitted or include stale idle entries". Both halves are false on this branch: the bound is exactly the
Session View's maximum column count and the same number the engine can publish, and idle readings are
skipped. Iterating over the song's track count instead would have dropped columns that are genuinely
playing - a probe run this session shows it.

## Evidence

1. **The bound is the grid's own limit, not a smaller engine guess.** `SessionScheduler::PublishedColumns`
   is `256` at [include/SessionScheduler.h:378](include/SessionScheduler.h:378), documented as covering
   "the Session View's 256 supported tracks". The model clamps to the same number:
   `MaxTracks = 256` at [src/core/SessionModelPrivate.h:187](src/core/SessionModelPrivate.h:187), applied by
   `SessionModel::resize` at [src/core/SessionModel.cpp:222](src/core/SessionModel.cpp:222) and by the XML
   readers at [src/core/SessionModel.cpp:68](src/core/SessionModel.cpp:68) and
   [src/core/SessionModel.cpp:193](src/core/SessionModel.cpp:193). The command surface agrees:
   `session.set_grid` caps `tracks` at 256 at
   [src/core/ControlCommandsSession.cpp:325](src/core/ControlCommandsSession.cpp:325), and
   `session.launch_clip` caps `track` at 255 at
   [src/core/ControlCommandsSessionLaunch.cpp:125](src/core/ControlCommandsSessionLaunch.cpp:125).

2. **Nothing can be omitted, because no index >= 256 can be non-idle.** The publisher filters the same
   range - `if( slot.track < 0 || slot.track >= PublishedColumns ) { continue; }` at
   [src/core/SessionSceneFollow.cpp:330](src/core/SessionSceneFollow.cpp:330) - and the reader returns the
   default idle column for any index outside it at
   [src/core/SessionSceneFollow.cpp:350](src/core/SessionSceneFollow.cpp:350). So a playing column is by
   construction inside `[0, PublishedColumns)`, which is exactly what the loop visits. The proposed
   "iterate over the song's track count" would visit a *subset* of that domain.

3. **No stale idle entries are included.** The loop skips idle readings at
   [src/core/ControlCommandsSession.cpp:300](src/core/ControlCommandsSession.cpp:300), and `publishColumns`
   rewrites all 256 slots every period ([src/core/SessionSceneFollow.cpp:327](src/core/SessionSceneFollow.cpp:327),
   [src/core/SessionSceneFollow.cpp:342](src/core/SessionSceneFollow.cpp:342)), so no older value survives a
   period. What can be one period old is a *playing* column (documented on the field at
   [src/core/ControlCommandsSession.cpp:294](src/core/ControlCommandsSession.cpp:294)), which is the intended
   read-back of the launch engine.

4. **Probe run this session, with the current code unchanged.** A temporary test (never committed) set a
   256-column grid, wrote a cell at column 255, launched it, ran two scheduler periods with injected clock
   contexts, and read `session.get_state`:
   `PROBE song tracks 0, grid tracks 256, columns [{"phase":"playing","scene":0,"track":255}]`
   ([logs/test-3-probe.log](#commands-run)). The song had **zero** tracks; the finding's proposed bound
   (the song's track count) would have returned an empty `columns` array and hidden a playing cell. The same
   probe first asserts `session.set_grid tracks=300` is refused with `InvalidArgs`, so the grid cannot even
   hold more than 256 columns.

5. **The one sibling stays consistent.** `session.capture_scene` loops
   `std::min(model->trackCount(), SessionScheduler::PublishedColumns)` at
   [src/core/ControlCommandsSessionPerform.cpp:125](src/core/ControlCommandsSessionPerform.cpp:125). That is
   correct there because it copies *model* cells into a new scene row (a model operation bounded by the
   grid), while `session.get_state` reports the *engine's* reading of the whole published domain. Two
   different questions, two correct bounds; no change is needed in either.

6. **Existing coverage of the far end of the range.** `SessionSceneFollowTest` launches track 64 and checks
   the published phase/scene (`tests/src/core/SessionSceneFollowTest.cpp:112`), the fix that raised
   `PublishedColumns` from 64 to 256 (`docs/qwen-fixes-2026-10/cluster-new-p9-422.md`). The grid maximum is
   exercised through the command surface in
   `tests/src/gui/SessionGridViewTest.cpp:526` (a 256 x 512 grid, then `session.get_state`).

## Test matrix considered

| Path | What would have to break for the finding to be real | Result |
| --- | --- | --- |
| normal | a playing column is not reported | reported; `MidiCommandBindingsTest` already asserts a playing column through `session.get_state`, and the probe reported track 255 |
| failure | no session model | `sessionModelOrNull` returns the error before the loop ([ControlCommandsSession.cpp:280](src/core/ControlCommandsSession.cpp:280)); untouched by the columns loop |
| exhaustion / boundary | a playing column at the last supported index (255) or past it | 255 is reported (probe); >= 256 is idle by construction ([SessionSceneFollow.cpp:330](src/core/SessionSceneFollow.cpp:330), [:350](src/core/SessionSceneFollow.cpp:350)) and unlaunchable ([ControlCommandsSessionLaunch.cpp:125](src/core/ControlCommandsSessionLaunch.cpp:125)) |
| reconfiguration | a grid shrink leaves an out-of-grid playing column reported forever | `publishColumns` recomputes every column from the live slot table each period; a stopped cell drops out within one audio period, which is the documented read-back age |
| audio thread | the loop runs on the audio thread or allocates there | it runs on the model thread in a command handler; the audio-thread publisher is unchanged by this finding |
| platforms | a Qt-6-only or platform-specific API involved | none: plain integer loop over a `constexpr` |

## Commands run

All commands ran in `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-26`
unless the row says `build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-26.r1/logs`.

| # | Exact command | EXIT |
| --- | --- | ---: |
| 1 | `cmake --build build --target SessionPerformTest -j4 > .../logs/build-1-probe.log 2>&1` | 0 |
| 2 | `cd build/tests && ctest -R '^SessionPerformTest$' --output-on-failure > .../logs/test-1-probe.log 2>&1` | 8 (first probe run failed on the probe's own wrong assumption - it asserted the song had 0 tracks after a suite that leaves 2 - not on the claim) |
| 3 | `cmake --build build --target SessionPerformTest -j4 > .../logs/build-2-probe.log 2>&1` | 0 |
| 4 | `cd build/tests && ctest -R '^SessionPerformTest$' --output-on-failure > .../logs/test-2-probe.log 2>&1` | 0 (100% tests passed, 1 of 1) |
| 5 | `cd build/tests && ./SessionPerformTest probeColumnsReachTheLastSupportedColumn > .../logs/test-3-probe.log 2>&1` | 0; `QINFO ... PROBE song tracks 0, grid tracks 256, columns [{"phase":"playing","scene":0,"track":255}]`, `Totals: 3 passed, 0 failed` |
| 6 | `git checkout -- tests/src/core/SessionPerformTest.cpp` (revert the temporary probe) | 0; `git status --porcelain` printed nothing |
| 7 | `cmake --build build --target SessionPerformTest -j4 > .../logs/build-4-reverted.log 2>&1` | 0 |
| 8 | `cd build/tests && ctest -R '^SessionPerformTest$' --output-on-failure > .../logs/test-4-reverted.log 2>&1` | 0 (the reverted baseline still passes) |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1` | 0; all eight gates PASS, `RESULT: PASS` |

The probe lives only in logs 1-5; the worktree carries no product or test change, so step 4b's RED/GREEN
reversal does not apply: there is nothing to reverse, and a test asserting the current behaviour would pass
before and after any change.

## Why no regression test

The loop already reports every column the engine can publish, so the only "test" for the finding would
assert behaviour that is correct today - it would pass with and without any alteration, which is exactly
what the procedure rejects. The probe above is the reverse experiment: it shows the finding's own suggested
fix would remove a playing column. It was removed after the run so that the branch carries no test that
cannot fail.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not
  applicable: the verdict is FALSE-POSITIVE and no product file changed (`git status` clean; `git diff`
  against the branch head is empty). The probe's exit codes are in the table above (rows 2-5).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probe injected its own
  `SessionClockContext` values and drove `SessionScheduler::processAudio` exactly twice, the same seam
  `SessionPerformTest` and `SessionSceneFollowTest` use; there is no `qWait` and no thread. The probe is not
  committed.
- **The fix is at the cause and complete: every caller and sibling checked.** No fix was needed. Checked:
  the `session.get_state` loop and its idle skip
  ([ControlCommandsSession.cpp:297-300](src/core/ControlCommandsSession.cpp:297)), the reader
  `SessionScheduler::columnState` ([SessionSceneFollow.cpp:347-355](src/core/SessionSceneFollow.cpp:347)),
  the publisher `publishColumns` ([SessionSceneFollow.cpp:325-344](src/core/SessionSceneFollow.cpp:325)), the
  sibling `captureScene` ([ControlCommandsSessionPerform.cpp:125](src/core/ControlCommandsSessionPerform.cpp:125)),
  the grid clamp ([SessionModel.cpp:222](src/core/SessionModel.cpp:222)) and the two command schemas that
  bound a column ([ControlCommandsSession.cpp:325](src/core/ControlCommandsSession.cpp:325),
  [ControlCommandsSessionLaunch.cpp:125](src/core/ControlCommandsSessionLaunch.cpp:125)). All agree on 256.
- **No collateral damage: old projects and saved data still load as before.** No product code, schema, limit
  or save path was touched; the branch differs from its head only by this report.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** `PublishedColumns = 256` ([include/SessionScheduler.h:378](include/SessionScheduler.h:378))
  equals `MaxTracks = 256` ([src/core/SessionModelPrivate.h:187](src/core/SessionModelPrivate.h:187)); the
  publisher and the reader both reject indices outside that range
  ([SessionSceneFollow.cpp:330](src/core/SessionSceneFollow.cpp:330),
  [SessionSceneFollow.cpp:350](src/core/SessionSceneFollow.cpp:350)); idle readings are skipped
  ([ControlCommandsSession.cpp:300](src/core/ControlCommandsSession.cpp:300)). The probe (row 5 above) shows
  a playing column at 255 reported with the song holding 0 tracks.
- **`submit_check.py` result: PASS, no FAIL.** `python3
  /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-26` printed `RESULT:
  PASS - submit` with EXIT=0 (log `logs/submit-check-1.log`); the five ASK items of that run are the five
  bullets above, answered in order. The gates row ran the shared `feature_check.py` again inside the check
  and passed. The proof manifest is `logs/proof.json` (`unit` new-p23-26, `commit` the report commit,
  `code-reference` artifacts at `src/core/ControlCommandsSession.cpp:297` and
  `include/SessionScheduler.h:378`, and the probe and gate logs).

## Other findings

- The probe's first run (row 2) failed because `SessionPerformTest` leaves two song tracks behind, not
  because of the columns loop; the run is recorded rather than hidden. No product issue.
- `session.get_state` reports `launch`/`columns` from the scheduler's last published period, so immediately
  after `session.set_grid` shrinks the grid a column can still read as playing for one audio period. That is
  the documented contract of the field ([ControlCommandsSession.cpp:294](src/core/ControlCommandsSession.cpp:294)),
  not a defect.
