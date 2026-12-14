FALSE-POSITIVE

new-p15-180: FALSE-POSITIVE

# Cluster new-p15-180: "Play handles borrow clip and track state without retaining its lifetime"

## Verdict

The finding says that a clip's `SamplePlayHandle` borrows four things through raw pointers and does not keep their owners alive:
- the clip's active-take-lane atomic,
- the track's play-all-takes atomic,
- the Rubber Band voice from the clip's pool,
- and, by the same pattern, `m_sample` and `m_effectsClip`.

It claims that undo, or deleting a track, can free that state while a handle is still alive.

The finding's own suggested fix is "ensure handles retire before clip/track destruction". The code already does that, and does it synchronously: every handle a clip or track owns is disposed under the engine change lock before any of the borrowed state is destroyed. The borrowed objects are also never replaced while their owner lives. A handle therefore cannot outlive the state it points to. No product code was changed.

## Evidence (file:line, read this session)

What the handle borrows and where it gets it:
- Fields: `include/SamplePlayHandle.h:168` (`m_rubberBand`), `:207` (`m_sample`), `:208` (`m_track`), `:213` (`m_effectsClip`), `:291-292` (`m_activeTakeLane`, `m_playAllTakes`).
- Set in the clip constructor, `src/core/SamplePlayHandle.cpp:138-149` and `:194-207`. `m_sample` is `&clip->sample()` (`:139`), `m_track` is `clip->getTrack()` (`:141`), and the two atomics come from `clip->activeTakeLaneState()` and `m_track->takeLanes().playAllTakesState()` (`:147-148`).
- Read on the render path: `src/core/SamplePlayHandle.cpp:431-436` (the take gate) and `:682` (clip effects).
- Read in the destructor: `src/core/SamplePlayHandle.cpp:482-485`, which calls `m_rubberBand->release()`.
- The only live producer of clip handles is `src/tracks/SampleTrack.cpp:222-224` (`new SamplePlayHandle(st, scheduled.window)`).
- A handle matches a track if `m_track` or `m_patternTrack` is that track: `src/core/SamplePlayHandle.cpp:880-883`.

The borrowed objects have stable addresses for their owner's whole life:
- `Clip::m_activeTakeLane` is a value member: `include/Clip.h:216`, `&m_activeTakeLane`.
- `TakeLaneModel::m_playAllTakes` is a value member: `include/TakeLane.h:212`. `Track::m_takeLanes` is itself a value member: `include/Track.h:580`.
- Rubber Band pools are "built at most once ... never replaced once built" (`include/SampleClip.h:355-360`). `SampleClip::ensureRubberBandPool` returns early if the slot is already built (`src/core/SampleClip.cpp:837-849`).
- A clip's track never changes: `Clip::m_track` (`include/Clip.h:387`) is assigned only in the two constructors (`src/core/Clip.cpp:58`, `:99`).

Retirement before clip destruction (the undo case in the finding):
- `SampleClip::~SampleClip` (`src/core/SampleClip.cpp:158-168`) calls `sampletrack->updateClips()`. This runs in the destructor body, before the members (`m_sample`, `m_rubberBands`) and the `Clip` base (`m_activeTakeLane`) are destroyed.
- `SampleTrack::updateClips` (`src/tracks/SampleTrack.cpp:393-398`) calls `AudioEngine::removePlayHandlesOfTypes(this, SamplePlayHandle)`.
- `AudioEngine::removePlayHandlesOfTypes` (`src/core/AudioEngine.cpp:1902-1978`) runs under `requestChangeInModel()` (`:1904`), which excludes the render. It disposes every matching handle in three lists:
  - the active list (`:1905-1918`),
  - the not-yet-merged staging list (`:1926-1955`),
  - the capacity-deferred list (`:1960-1976`).
- `disposePlayHandle` (`src/core/AudioEngine.cpp:453-469`) deletes a clip handle synchronously. Clip handles are not pooled, and `handOverToOwner()` defaults to false (`include/PlayHandle.h:91-93`). So the handle's destructor, including `m_rubberBand->release()`, runs while the clip's pool still exists.
- Undo and redo rebuild a track's clips through `Track::loadTrack`, which calls `deleteClips()` under `requestChangesGuard()` (`src/core/Track.cpp:938-939`). `deleteClips()` is a plain synchronous `delete` loop (`src/core/Track.cpp:1139-1145`), so each `~SampleClip` above runs.
- The only `deleteLater` on a clip is `src/gui/clips/ClipView.cpp:297`. It postpones `~SampleClip`; it does not skip it. The borrowed state stays alive until that destructor, which retires the handle first.
- The only bypass is `clipUpdatesSuspended()`: while it is set, `updateClips` does nothing (`src/tracks/SampleTrack.cpp:395`). It is set only by the RAII `ClipUpdatesSuspension`, around clip creation in `SampleClip::overdub` (`src/core/SampleClip.cpp:375-381`) and `SampleClip::newLaneClip` (`:391-402`). Neither scope deletes a clip. Both run on the main thread, which is also the thread that deletes clips.

Retirement before track destruction:
- `SampleTrack::~SampleTrack` (`src/tracks/SampleTrack.cpp:73-77`) removes the track's `SamplePlayHandle`, `InputMonitorHandle` and `SessionCellHandle` handles.
- `Track::~Track` (`src/core/Track.cpp:417-425`) removes them again, under the engine change lock. Both run before the clips are deleted (`:439-442`) and before the `m_takeLanes` member is destroyed. Since the removal precedes them, a handle cannot reach a freed `TakeLaneModel` or clip.

Conclusion: the lifetime contract the finding asks for, "handles retire before clip/track destruction", already holds on every deletion path into `SampleClip` and `SampleTrack`. Each path cited above (undo rebuild, GUI delete, track delete) ends in `removePlayHandlesOfTypes` before the borrowed state is freed. The finding's own confidence was "low".

## Commands run (copied from the logs)

No product change, so there is no regression test and no RED/GREEN pair.

The test binaries are not built in this worktree's build tree; only `zene` is. A delegated attempt to run two neighbouring tests found both missing:
- `cd build/tests && ctest -R 'FrozenTakeRoundTwoTest$' --output-on-failure > .../logs/test-01-FrozenTakeRoundTwoTest.log 2>&1; echo EXIT=$?` gave EXIT=8, "Not Run" (`Unable to find executable`).
- `cd build/tests && ctest -R 'SlicerTPlayheadTest$' --output-on-failure > .../logs/test-02-SlicerTPlayheadTest.log 2>&1; echo EXIT=$?` gave EXIT=8, "Not Run" (`Unable to find executable`).

These runs prove nothing either way. They are listed only because they were run. The verdict rests on the code references above.

Gates: see `## Self-check` below.

## Self-check

Answers to the `submit_check.py` items, from `logs/submit-1.log` (EXIT=1):

- **Gates (`feature_check.py`): BLOCKED by the environment; not run to a table.**
  - Command: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` gave EXIT=1.
  - The log has no PASS/FAIL table. The script's own baseline step (`feature_check.py:60`, `base_listings`) runs `git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...`. The lane guard refuses that command: "bunny-guard: '... checkout -q --detach ...' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)". The script then dies with `CalledProcessError ... returned non-zero exit status 97`.
  - I did not work around the guard; the brief says to stop a refused step and report it.
  - This commit changes only this report under `docs/`. It adds no product file, no test and no registration entry, so there is nothing new for the complexity, file-length or registration gates to judge. That is my reasoning, not a gate result. The train needs to re-run the gates.
- **The regression test fails with the product change reverted and passes with it:** not applicable. The verdict is FALSE-POSITIVE, and no product code was changed, so there is nothing to revert and no RED/GREEN pair.
- **The test is deterministic:** not applicable. No test was added, because the verdict rests on the code references.
- **The fix is at the cause and complete; every caller and sibling checked:** not applicable, because there is no fix. Every deletion path into the borrowed state was checked instead:
  - the clip destructor (`src/core/SampleClip.cpp:158-168`);
  - undo's `Track::loadTrack` → `deleteClips` (`src/core/Track.cpp:938-939`, `:1139-1145`);
  - GUI delete (`src/gui/clips/ClipView.cpp:297`, `deleteLater`, which only defers `~SampleClip`);
  - the track destructors (`src/tracks/SampleTrack.cpp:73-77`, `src/core/Track.cpp:417-425`);
  - the `clipUpdatesSuspended` bypass, which is scoped to clip creation only (`src/core/SampleClip.cpp:375-381`, `:391-402`);
  - Rubber Band pool replacement, which never happens (`include/SampleClip.h:355-360`, `src/core/SampleClip.cpp:837-849`).
- **No collateral damage:** no product, project-format or saved-data change. The diff is this report only.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** see "Evidence" above. The key lines:
  - `src/core/SampleClip.cpp:166` (`updateClips()` in `~SampleClip`)
  - `src/tracks/SampleTrack.cpp:396` (`removePlayHandlesOfTypes`)
  - `src/core/AudioEngine.cpp:1902-1978` (synchronous disposal under `requestChangeInModel`, across all three handle lists)
  - `src/core/AudioEngine.cpp:453-469` (`delete handle`)
  - `src/tracks/SampleTrack.cpp:75` and `src/core/Track.cpp:424` (the track destructors)
- **Races:** local TSan does not run on this machine. The argument is from the design: removal and disposal happen inside `requestChangeInModel()`, which keeps the render from running a period during them (`src/core/AudioEngine.cpp:1904`, `:1977`).

Delegation:
- Haiku #1 traced the clip-deletion paths (undo `loadTrack`/`deleteClips`, `deleteLater` sites) and looked for existing handle-removal tests. Both test runs it tried were "Not Run", because the test binaries are not built. I re-checked the Track.cpp and ClipView.cpp lines myself.
- Haiku #2 ran `feature_check.py` and `submit_check.py` and reported their output. I read `gates-1.log` myself.
- Sonnet and DeepSeek were not used. There was no fix or test to write, and the diagnosis needed my own reading of the code.

## Other findings

- `feature_check.py` cannot run in this lane, because its baseline `git checkout` in `gate-baselines/tree` is refused by the bunny guard (exit 97). This is a tooling or guard conflict for the pipeline owner to resolve.
