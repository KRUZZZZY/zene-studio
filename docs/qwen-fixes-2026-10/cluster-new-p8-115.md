FIXED

# Cluster new-p8-115: mixer audio channel counts are not applied

## Verdict: REAL
- `src/core/DawProjectReadTracks.cpp:398` read `audioChannels` into `ChannelValues`. `parseMixerChannel` stored it in the model at `:518`, but `applyDawProjectModel` (`src/core/DawProjectSession.cpp:638-648`) copies only name, volume, mute and solo. `parseTrack` (`:493-501`) never copied it, so a track's own channel count was dropped.
- The import reply reports `report.loss` (`src/core/ControlCommandsDawProject.cpp:568`), and nothing in it covered the channel count. A file declaring `audioChannels="6"` imported with a clean loss report.
- LMMS mixer strips are always stereo, so the count cannot be applied. The finding allows "explicitly refuse or count unsupported values". Refusing would reject files that import fine today, so the fix counts the value.

## Fix
- `include/DawProjectInterchange.h`: new `DawProjectLossReport::audioChannelsNotApplied`.
- `src/core/DawProjectModel.cpp`: it is added to `toJson()` as `audio_channels_not_applied` and to the `clean()` list.
- `src/core/DawProjectReadTracks.cpp` (`parseChannel`): increments it when `audioChannels != 2`. `parseChannel` is the shared path for mixer strips and track channels, so both are covered.
- `docs/DAWPROJECT-INTERCHANGE.md`: loss row 12.
- Unchanged: the model, the apply path, the commands and their schemas (`resultSchema` already has `loss` as an object). No control command was added. Nothing touches the audio thread. Stereo and absent `audioChannels` (default 2) load exactly as before.

## Test
`DawProjectInterchangeRoundTripTest::nonStereoChannelCountsAreReportedAsLoss` in `tests/src/core/DawProjectInterchangeRoundTripTest.cpp`. It is deterministic and parses inline XML.
- A track channel with 1 and a master strip with 6 give a loss of 2. A stereo track channel and a stereo strip add nothing.
- `clean()` is false and the JSON key is 2.
- A stereo-only file gives 0.

## Commands and results (logs in .../new-p8-115.r1/logs/)
- RED, with the field, JSON and `clean()` present but without the reader increment:
  - `cmake --build build --target DawProjectInterchangeRoundTripTest -j4 > build-red.log` gave EXIT=0.
  - `cd build/tests && ctest -R DawProjectInterchangeRoundTripTest --output-on-failure > test-red.log` gave EXIT=8: 66 passed, 1 failed, `nonStereoChannelCountsAreReportedAsLoss`. The assertion was `Actual (report.loss.audioChannelsNotApplied): 0  Expected: 2` at test line 1752.
- GREEN:
  - `cmake --build build --target zene DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest -j4 > build-green.log` gave EXIT=0.
  - `cd build/tests && ctest -R DawProject --output-on-failure > test-green.log` gave EXIT=0: 2 of 2 passed (RoundTrip and DeflateImport).
- 4b, `git diff -- include/DawProjectInterchange.h src/core/DawProjectModel.cpp src/core/DawProjectReadTracks.cpp > fix.patch && git apply -R fix.patch` gave EXIT=0.
  - Rebuild (`build-4b-reverted.log`) gave EXIT=2: the test no longer compiles, because `audioChannelsNotApplied` does not exist (test lines 1752 and 1765).
  - The ctest that followed (`test-4b-reverted.log`) gave EXIT=0, but it ran the stale binary from before the revert, so it proves nothing. The behavioural proof that the test fails without the reader change is the RED run above. The compile failure shows the test depends on the fix.
  - `git apply fix.patch` gave EXIT=0. Rebuild (`build-4b-restored.log`) gave EXIT=0. `ctest -R DawProject` (`test-4b-restored.log`) gave EXIT=0, 2 of 2 passed.
- No new files, so no registration change. The three product files are already in `tests/fork-sources.txt`.

## Gates: NOT RUN (BLOCKED)
`python3 .../feature_check.py <worktree> > gates.log` gave EXIT=1 with no PASS/FAIL table. The script's baseline step `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` was refused by the `bunny-guard` hook ("not allowed in a Bunny lane"), then raised `CalledProcessError` (exit 97). I did not work around the guard. The complexity, file-length and registration gates are unverified. The only new code is one `if` in `parseChannel`, one `insert` and one list entry, and no new function or file.

## Delegation
Haiku ran every build and ctest run (RED, GREEN, 4b reverted and restored) and the gate script. I checked the RED log tail myself and the gate log tail myself. I wrote the test, the fix and this report myself.

## Other findings
None.

## Self-check
- Fails without the change, passes with it: RED run EXIT=8 (the reader increment absent, the test asserts 2 and got 0), GREEN EXIT=0. The full revert in 4b fails at compile (EXIT=2) because the field does not exist. Its follow-up ctest used a stale binary and proves nothing, as noted above.
- Deterministic: the test parses inline XML through `dawProjectModelFromXml`, with no clock, thread, sleep or file I/O.
- Cause and siblings: `parseChannel` (`src/core/DawProjectReadTracks.cpp`) is the only place that reads `audioChannels`. Its two callers are `parseMixerChannel` and `parseTrack`, so strips and track channels are both counted. The writer (`DawProjectWrite.cpp:408`) writes the model's value, which comes from a stereo session. The new counter is in `toJson()` and `clean()`. `dawproject.read` and `dawproject.import` both return `report.loss.toJson()`.
- Collateral: the model, the apply path and the command schemas are unchanged. Stereo and absent `audioChannels` count 0 and import as before. Nothing is refused, so no file that loaded before is rejected. The only visible change is one extra key in `loss` and `clean()` turning false for a non-stereo file. Both DawProject tests pass.
- Not applicable: this is not ALREADY-FIXED or FALSE-POSITIVE.
- Unverified: `feature_check.py` could not run (see Gates). The `gates` line in submit_check will therefore stay FAIL. That is the `bunny-guard` refusal of the script's baseline `git checkout`, not a gate result.

## Round 2: complexity ratchet
Round 1's inline `if` raised `parseChannel` from CCN 10 to 11, a new function over the target. The count and its read now live in a helper, `channelCountAttribute` (`src/core/DawProjectReadTracks.cpp`, CCN 2). `parseChannel` is back to its original shape, one call where `intAttribute` was. Behaviour is unchanged.
- `bash tests/complexity-gate.sh --check` gave EXIT=2: `lizard is not installed`. I could not measure CCN, so the CCN claim is by reading the code and is unverified by the gate. I did not install anything.
- `feature_check.py` gave EXIT=1 again (`gates.log` in r2): the `bunny-guard` hook refused its baseline `git checkout --detach`. It is not run, and I did not work around it.
- GREEN (logs in `new-p8-115.r2/logs/`): `build-green.log` EXIT=0, `ctest -R DawProject` (`test-green.log`) EXIT=0, 2 of 2 passed.
- 4b (`fix.patch` is the reader-file diff against the pre-fix commit, reverted with `git apply -R`):
  - `build-4b-reverted.log` EXIT=0, so the test compiled.
  - `ctest -R DawProjectInterchangeRoundTripTest` (`test-4b-reverted.log`) EXIT=8: 66 passed, 1 failed, `nonStereoChannelCountsAreReportedAsLoss`. The assertion was `report.loss.audioChannelsNotApplied` 0 where 2 was expected, at test line 1752.
  - `git apply fix.patch` EXIT=0. `build-4b-restored.log` EXIT=0. `ctest -R DawProject` (`test-4b-restored.log`) EXIT=0, 2 of 2 passed.
