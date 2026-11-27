FIXED

# Cluster new-p12-219 - a clip muted as it enters its span could not resume when unmuted

## Verdict: REAL

`SampleTrack::play` latched a clip as playing (`SampleClip::setIsPlaying(true)`) when the clip entered its
span, but the mute check lives later, in the `flushScheduledClips` lambda
(`src/tracks/SampleTrack.cpp`, `if( contributesHandle(...) )`, formerly `!st->isMuted() || namedByComposite(...)`).
A muted clip got no handle yet kept the latch, and the scheduler only starts a clip whose latch is clear
(`sClip->isPlaying() == false` in the arrangement branch; `if (sClip->isPlaying()) return false;` in the
`_clip_num >= 0` branch), so unmuting inside the span never scheduled it until the span was re-entered.
Both branches had the defect (arrangement, and the pattern-store branch that calls `setIsPlaying(true)` / `setPlaying(true)`).

## Fix (src/tracks/SampleTrack.cpp)

- `contributesHandle(track, clip)`: the one admission rule (unmuted, or muted but named by the composite), now
  used by the flush and by the latch decisions.
- `startableThisPass(...)`: folds the existing record/active-take admission and `contributesHandle` into one
  predicate for the arrangement branch (this also lowers `play`'s branching).
- Pattern-store branch: `if (!contributesHandle(*this, *sClip)) { return false; }` before the latch.
- Nothing new on the audio thread allocates, locks or logs (same segment scan the flush already did, now only for muted clips).
  No control command added. Muted clips that played before the mute are unaffected (their handle already exists).

## Regression test

`tests/src/tracks/SamplePatternPassWindowTest.cpp`: `arrangementClipMutedAtItsStartResumesWhenUnmuted`,
`patternClipMutedAtItsStartResumesWhenUnmuted`. Deterministic (play is driven with explicit tick positions;
`drainPlayHandles` is only the existing cleanup).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-219.r1/logs)

- RED (test added, no fix): `cmake --build build --target SamplePatternPassWindowTest -j4 > build-1.log` EXIT=0;
  `cd build/tests && ctest -R SamplePatternPassWindowTest --output-on-failure > test-1.log` EXIT=8
  (`3 passed, 2 failed`, both new slots: `'!clip->isPlaying()' returned FALSE`).
- GREEN + family: `ctest -R 'SampleClip|SamplePattern|SampleTrack|TakeLane|StableTrackIds|FreezeRegion' > test-6.log`
  EXIT=0 (`100% tests passed out of 19`, build-5.log EXIT=0).
- 4b on the final patch (`git diff -- src/tracks/SampleTrack.cpp > fix.patch && git apply -R fix.patch` EXIT=0):
  build-6.log EXIT=0, `ctest -R SamplePatternPassWindowTest > test-7.log` EXIT=8 (3 passed, 2 failed);
  `git apply fix.patch` EXIT=0, build-7.log EXIT=0, `ctest ... > test-8.log` EXIT=0 (100% passed).
- Gates run individually (see below): fork-sources-gate EXIT=0, no-upstream-regression-gate EXIT=0,
  no-tautology-gate EXIT=0, file-length-gate --check EXIT=0.

## Gate limitations (unverified)

- `feature_check.py` could not run: it calls `git -C .../gate-baselines/tree checkout --detach`, which the
  bunny-guard refuses (`gate-1.log`, EXIT=1). I did not work around it.
- `tests/complexity-gate.sh --check` EXIT=2: `lizard is not installed`, so CCN is unmeasured. `SampleTrack::play`
  baseline is 18; the change removes the `startable`/`activeTake` branching from `play` and adds one `if`
  in the pattern branch, so I expect it not to grow, but this is not measured.
- Local TSan unavailable; races reasoned: the latch is written only on the audio thread, as before.

## Delegation

Haiku ran every build and ctest (RED, GREEN, family, negative control); I read the logs and the diff.

## Other findings

None.
