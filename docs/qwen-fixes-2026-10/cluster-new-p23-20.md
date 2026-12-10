FIXED

Verdict: REAL. `bounce_land` (and its sibling `range_bounce`) restored the source
mute captured at queue time instead of the mute live at apply time, so an undo
after a mute change in the applying window restored a stale flag.

Why it is real, and where the stale value survived the existing guard:
- The queued snapshot was `Target::wasMuted`, filled in `captureOperationState`
  (`src/core/ControlCommandsRenderBounce.cpp`, `for (Track* track : tracks) { context->targets.push_back({track->id(), {}, track->isMuted()}); }`) and consumed in
  `applyBounceLand` (`const bool wasMuted = context->targets.front().wasMuted;`)
  and in `makeRangeLanding` (`landing->muted.push_back(target.wasMuted);`) for
  `range_bounce`.
- The fingerprint guard does cover a mute change during the render itself:
  `targetStillMatches` hashes `captureTrackXml` output, and `Track::saveTrack`
  writes the mute (`m_mutedModel.saveSettings(doc, element, "muted")`,
  `src/core/Track.cpp:683`), which `AutomatableModel::saveSettings` serialises as
  the `muted` attribute (`src/core/AutomatableModel.cpp:282`). So a mute flipped
  while the child renders makes the fingerprint differ and the job refuses with
  "target trk-<n> changed while the render was running; no edit was applied".
- The gap is after that check: `RenderQueue::applyFinishedBounce`
  (`src/core/RenderQueueBounce.cpp:255-277`) calls `validateBounceTarget` first
  (line 258), then publishes `phase = "applying"` (line 259) and
  `TaskCenter::progress` (line 260), then installs and applies. A mute changed in
  that applying window is never re-validated, so the queued snapshot is stale at
  exactly the moment it is read. The synchronous sibling `bounce.land` reads
  `source->isMuted()` after its render (`src/core/ControlCommandsBounceLand.cpp:79`);
  the queued path must do the same.

Fix (smallest, at the cause): read the live mute at apply time and drop the
stale field.
- `applyBounceLand`: `const bool wasMuted = source->isMuted();` instead of
  `context->targets.front().wasMuted`.
- `makeRangeLanding`: per-source `live->isMuted()` (via `currentTrack(target.id)`,
  false if the track is gone) instead of `target.wasMuted`.
- `Target` loses `wasMuted`; `captureOperationState` no longer snapshots it.
  The fingerprint and `targetStillMatches` are unchanged, so a mute change during
  the render still refuses the job — only the post-validation applying window now
  reads the live value, matching the synchronous contract.

Undo stays one honest step (the same single `addUndoStep`); no new control
command; no audio-thread code touched (apply runs on the UI thread in
`RenderQueue::applyFinishedBounce`); no project format change.

Regression test: `tests/src/core/RenderQueueFreezeRefusalTest.cpp` (already the
queued-bounce test home, with the applying-phase hook seam). Two new cases use
that seam deterministically (no sleeps, no wall clock): queue `bounce_land` /
`range_bounce`, and in the `TaskCenter::changed` hook for phase `applying` flip
the source mute to true.
- `bounceLandUndoRestoresTheApplyTimeMute`: after the job lands (source muted by
  the landing), `control.undo` must leave the source muted (apply-time state),
  not restore the queued unmuted snapshot.
- `rangeBounceUndoRestoresTheApplyTimeMute`: same for the second source of a
  range bounce; the other (untouched) source still restores to unmuted.

Commands and EXIT codes (all logs in the run log folder):
- Build RED test: `cmake --build build --target RenderQueueFreezeRefusalTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- RED run: `ctest -R RenderQueueFreezeRefusal --output-on-failure > .../test-1-red.log 2>&1; echo EXIT=$?` (from build/tests) -> EXIT=8. Both new cases FAIL (`'source->isMuted()' returned FALSE`, `'b->isMuted()' returned FALSE`); the two pre-existing cases PASS.
- GREEN build: `cmake --build build --target RenderQueueFreezeRefusalTest zene -j4 > .../build-2-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- GREEN run: `ctest -R RenderQueueFreezeRefusal --output-on-failure > .../test-2-green.log 2>&1; echo EXIT=$?` -> EXIT=0 (Passed).
- Family: first `ctest -R "ControlBounceRender|RenderQueueFreezeRefusal|ControlRenderJob|BounceInPlace|BatchFreeze"` -> EXIT=8 only because four binaries were not built yet (Not Run); `cmake --build build --target BounceInPlaceTest ControlBounceRenderTest ControlRenderJobTest BatchFreezeTest -j4 > .../build-3-family.log 2>&1; echo EXIT=$?` -> EXIT=0, rerun -> EXIT=0, 5/5 passed (`test-4-family.log`).
- Proof (step 4b): `git diff -- src/core/ControlCommandsRenderBounce.cpp > .../fix.patch` EXIT=0; `git apply -R .../fix.patch` EXIT=0; rebuild EXIT=0 (`build-4-reverted.log`); `ctest -R RenderQueueFreezeRefusal` EXIT=8 (`test-5-reverted.log`, both new cases FAIL); `git apply .../fix.patch` EXIT=0; rebuild EXIT=0 (`build-5-restored.log`); `ctest -R RenderQueueFreezeRefusal` EXIT=0 (`test-6-restored.log`, Passed).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../feature-check-1.log 2>&1; echo EXIT=$?` -> EXIT=0, all 8 PASS (`no new item in your files` for complexity and file-length).
- Completion check: recorded below after it runs.

## Self-check

`submit_check.py` (`submit-check-1.log`): RESULT PASS — commits on the branch PASS,
working tree clean PASS, report PASS, tests added/changed PASS, gates PASS. No
FAIL left. The five ASK items, answered with evidence:

1. Test fails with the product change reverted and passes with it: RED (product
   unchanged) `ctest -R RenderQueueFreezeRefusal` EXIT=8, both new cases FAIL
   (`test-1-red.log`). GREEN EXIT=0 (`test-2-green.log`). Step 4b: `git apply -R
   fix.patch` EXIT=0, rebuild EXIT=0, `ctest` EXIT=8 (`test-5-reverted.log`);
   `git apply fix.patch` EXIT=0, rebuild EXIT=0, `ctest` EXIT=0
   (`test-6-restored.log`).
2. Deterministic, no wall-clock/sleeps/races: both cases drive the existing
   synchronisation seam — `connect(&TaskCenter::instance(), &TaskCenter::changed,
   ...)` gated on `job->phase == "applying"` (the seam
   `RenderQueueBounce.cpp:259-260` publishes after validation). The test event
   loop quits on the job-ended change (`waitForJob`); no sleeps or timing.
3. Fix at the cause, complete across siblings: the two consumers of the queued
   snapshot were `applyBounceLand` (line 206) and `makeRangeLanding` (line 277);
   both now read the live mute. `Target::wasMuted` (its producer in
   `captureOperationState`) was removed, so no stale consumer remains (`grep
   wasMuted src/core/ControlCommandsRenderBounce.cpp` shows only the new
   apply-time read). The synchronous sibling `bounce.land`
   (`ControlCommandsBounceLand.cpp:79`) already read post-render and is unchanged.
4. No collateral damage: no project/saved-data format change (the removed field
   was in-memory only; nothing persisted). No new limit or check added;
   `targetStillMatches` still refuses a mute change during the render. Family
   `ctest -R "ControlBounceRender|RenderQueueFreezeRefusal|ControlRenderJob|
   BounceInPlace|BatchFreeze"` EXIT=0, 5/5 passed (`test-4-family.log`).
5. Verdict is REAL/FIXED, not ALREADY-FIXED/FALSE-POSITIVE, so this item does not
   apply; the evidence for REAL is in the verdict section above.

Note on the fingerprint: a mute flipped *during* the render already failed the
job via `targetStillMatches` before this fix. The defect was the applying window
after that validation (`RenderQueueBounce.cpp:258` validates, `:259` publishes
"applying", then applies), which the new tests model deterministically. TSan
does not run on this box (per the brief); the read is a plain UI-thread model
read in the apply path, introducing no new cross-thread access.
