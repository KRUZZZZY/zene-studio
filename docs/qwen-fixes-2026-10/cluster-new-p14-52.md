FIXED

# cluster new-p14-52 - reversing sample audio left warp markers on different content

## Verdict: REAL
`sample.edit_range` op `reverse` and `sample.reverse` mirror which audio sits at each source frame, but warp markers pin
*source frames*. The old `movesWarpMarkers` doc comment (src/core/ControlCommandsSampleRange.cpp, before the fix) listed
reverse among the ops that "never strand" a marker, which is wrong for a mirror: a marker on a transient at frame f then
pins whatever audio was mirrored into f.

## Fix (refuse, the option the finding offers; consistent with crop/delete which already refuse)
- src/core/ControlCommandsSampleRange.cpp: new `markerInRange()`; `movesWarpMarkers()` returns it for op `reverse`
  (a marker in [from, to) refuses; a range holding no marker still reverses). `editRange` already turns this into
  `Refused` before any write/checkpoint.
- src/core/ControlCommandsSampleEdit.cpp (`registerSampleReverse`): the full-source command refuses (`Refused`, before
  `commitBake`'s checkpoint) when the clip has any warp marker.
- No new command; no audio-thread code touched; refusals write nothing and push no undo step. Both files are already
  fork-sources (tests/fork-sources.txt), so no registration change.

## Test
tests/src/core/ControlSampleBakeGuardTest.cpp `reverseRefusedWhereItWouldMirrorAWarpMarker`: marker inside range ->
Refused + source unchanged; `sample.reverse` with markers -> Refused + unchanged; range between markers still applies
and markers stay; `to` exclusive (marker exactly at `to` allowed); after `warp.remove` the full reverse works.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-52.r1/logs)
- GREEN: `cmake --build build -j4 --target zene ControlSampleBakeGuardTest` EXIT=0 (build-green.log);
  `ctest -R ControlSampleBakeGuardTest` (from build/tests) EXIT=0, 1/1 passed (test-green.log).
- RED (fix reverse-applied via `git diff -- <the two src files> > fix.patch && git apply -R fix.patch`, EXIT=0):
  build EXIT=0 (build-red.log); ctest EXIT=8, 0/1 passed, ControlSampleBakeGuardTest failed at
  ControlSampleBakeGuardTest.cpp:211 `inside.ok` actual 1 expected false (test-red.log).
- Re-applied `git apply fix.patch` EXIT=0; build EXIT=0; ctest EXIT=0 1/1 (build-green2.log, test-green2.log).
- Family: `ctest -R 'ControlSample|SampleEditor|ControlWarp|SampleOperator'` EXIT=0, 7/7 passed (test-family.log).
- After a whitespace/indent-only tidy of ControlCommandsSampleEdit.cpp: rebuild EXIT=0, `ctest -R
  'ControlSampleBakeGuardTest|ControlSampleOperatorTest'` EXIT=0, 2/2 (build-final.log, test-final.log).
  (The red/green proof above ran before this whitespace-only edit.)
- Gates: `python3 .../feature_check.py <worktree>` EXIT=1 - BLOCKED, not a result: the script's baseline step runs
  `git -C .../gate-baselines/tree checkout -q --detach <sha>`, which the bunny-guard refuses ("not allowed in a Bunny
  lane", exit 97). See gates.log. Not worked around. New function `markerInRange` has CCN 3; neither file is new,
  test file grows by ~50 lines (183 -> ~240, under 500).

## Self-check
- Red/green: red EXIT=8 (without the fix, test-red.log), green EXIT=0 (with it, test-green.log / test-green2.log).
- Deterministic: no timing, sleeps or threads; fixed marker frames (100, size-100), fixed ranges, commands run
  synchronously through ControlRegistry on a generated tone clip.
- Complete/sibling: every path that reverses source frames is covered: `sample.edit_range` reverse (the only
  `movesWarpMarkers` caller, ControlCommandsSampleRange.cpp:243) and `sample.reverse` (ControlCommandsSampleEdit.cpp).
  Siblings unaffected: sample.amplify/normalize/fade/edit_range gain/silence/fades keep each frame's audio in place;
  sample.crop already refuses (ControlCommandsSampleTools.cpp:91) and edit_range crop/delete already refused;
  sample.make_unique copies unchanged; sample.generate/spectrogram/split_stereo etc. do not reverse in place.
- Collateral: no saved-data/format change; only a new refusal for reversing under warp markers; clips without markers
  and ranges holding no marker behave as before; the existing refusal message text is unchanged.
- submit_check FAIL is only the gates item (blocked by the bunny-guard, see Gates above).
Unverified: the gate table (blocked, above). No GUI/Song/Undo files changed, so no screenshot/state-sequence.
Delegation: Haiku ran every build and ctest (green, red/green patch proof, test family, final rebuild); I read the logs
and diffs and wrote the fix, test and report.

## Other findings
- The GUI reverse toggle (`SampleClipView.cpp:730`, `m_sample.setReversed`) flips playback direction on a warped clip
  without touching markers; not examined here whether warped playback handles that correctly.
