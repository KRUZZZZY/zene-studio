FIXED

# Cluster new-p8-116: skipped clip loss counts double-counted and misclassified clips

## Verdict and evidence

REAL, fixed. In `src/core/DawProjectReadTracks.cpp` (`parseClips`, originally lines
220-243) an unsupported child such as `<Audio>` incremented
`loss.audioClipsSkipped` immediately, and a clip with no `<Notes>` and positive
duration then incremented a second time — `audioClipsSkipped` if the clip had a
name, `automationClipsSkipped` if it did not. So a named audio clip was counted
twice and an unnamed one was counted as both audio and automation; a clip with
several media children was counted once per child.

The fix (same function, now `src/core/DawProjectReadTracks.cpp:205-260`):

- Child elements now only set flags: media children `<Clips>`, `<Audio>`,
  `<Warps>`, `<Video>`, `<Lanes>` set `hasAudioContent` (`:225-231`);
  `<Points>`/`<Timeline>` set `hasAutomationContent` (`:232-236`). Nothing is
  counted while the clip is being read.
- After `</Clip>` the clip's uncarried content is counted exactly once
  (`:251-260`): audio content wins, then automation content, then — only for a
  clip with no classifying content element at all (counted when it has no
  `<Notes>` and positive duration, as before) — the track's declared type
  (`typeName == "sample"`, the same rule the session writer uses at
  `src/core/DawProjectSession.cpp:443-447`), otherwise automation. The clip
  `name` is never consulted for classification.
- Behaviour outside the bug is preserved: a `<Notes>` clip is still kept
  (`:239-244`), a notes clip carrying uncarried media content still counts that
  content once (as the old per-child increment did), and a contentless
  positive-duration clip on a non-sample track still counts as one automation
  clip, which is what the pre-existing case at
  `tests/src/core/DawProjectInterchangeRoundTripTest.cpp` (`readerRefusesATimelineEndpointPastTheTickRange`,
  unnamed empty clip expecting `automationClipsSkipped == 1`) asserted.

Sibling check: a search for `audioClipsSkipped++` / `automationClipsSkipped++`
over `src/core/DawProject*.cpp` found only this reader site and the session
writer (`DawProjectSession.cpp:445,447`, which already counts each session clip
once by track type). No other reader path counts skipped clips.

## Regression test

`skippedClipsAreCountedOnceByContentNotName`
(`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:2521`) parses eight
one-clip documents and asserts the two loss counts and the kept-clip count:

| case | track contentType | expected audio | expected automation | kept clips |
|---|---|---|---|---|
| named `<Audio>` clip | notes | 1 | 0 | 0 |
| unnamed `<Audio>` clip | notes | 1 | 0 | 0 |
| `<Audio>` + `<Warps>` clip | notes | 1 | 0 | 0 |
| named `<Points>` clip | notes | 0 | 1 | 0 |
| unnamed `<Points>` clip | notes | 0 | 1 | 0 |
| named empty clip | notes | 0 | 1 | 0 |
| unnamed empty clip | audio | 1 | 0 | 0 |
| `<Notes>` + `<Audio>` clip | notes | 1 | 0 | 1 |

Test matrix beyond the table: normal path (notes clip kept, above), failure
path (the same test fails on the unfixed reader, below), exhaustion/reconfiguration:
not applicable — the reader is a pure XML-to-model conversion with no limits,
queues or reconfiguration added; audio thread: not touched — this code runs on
document import, adds only two booleans and comparisons, no allocation, locking,
logging or new control commands; platform build: built and run on this Linux
Qt6 tree (`zene` target also rebuilt, below).

## Commands and EXIT codes (logs in .../runs/new-p8-116.r1/logs)

RED (test added, product code untouched):

- `cmake --build build --target DawProjectInterchangeRoundTripTest -j4 > .../logs/build-1-red.log 2>&1` EXIT=0
- `ctest -R DawProjectInterchangeRoundTripTest --output-on-failure > .../logs/test-1-red.log 2>&1` (run from `build/tests`) EXIT=8 —
  `FAIL! ... skippedClipsAreCountedOnceByContentNotName() Actual (report.loss.audioClipsSkipped): 2 Expected: 1`;
  the other 70 tests in the binary passed.

GREEN (after the fix above):

- `cmake --build build --target DawProjectInterchangeRoundTripTest -j4 > .../logs/build-2-green.log 2>&1` EXIT=0
- `ctest -R DawProjectInterchangeRoundTripTest --output-on-failure > .../logs/test-2-green.log 2>&1` EXIT=0

Proof the test catches the bug (procedure 4b):

- `git diff -- src/core/DawProjectReadTracks.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` EXIT=0
- rebuild (`build-3-reverted.log`) EXIT=0; `ctest -R DawProjectInterchangeRoundTripTest ... > .../logs/test-3-reverted.log 2>&1` EXIT=8 (fails without the fix)
- `git apply .../logs/fix.patch` EXIT=0; rebuild (`build-4-restored.log`) EXIT=0;
  `ctest -R DawProjectInterchangeRoundTripTest ... > .../logs/test-4-restored.log 2>&1` EXIT=0

Family and product build:

- `ctest -R DawProject --output-on-failure > .../logs/test-5-family.log 2>&1` EXIT=8 on the
  first run only because `DawProjectDeflateImportTest` had never been built in
  this tree ("Unable to find executable ... Not Run"); after
  `cmake --build build --target DawProjectDeflateImportTest -j4 > .../logs/build-5-family.log 2>&1` EXIT=0,
  the rerun `ctest -R DawProject ... > .../logs/test-6-family.log 2>&1` EXIT=0
  (3/3: round-trip, deflate import, control export-loss).
- `cmake --build build --target zene -j4 > .../logs/build-6-zene.log 2>&1` EXIT=0

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-116 > .../logs/feature-check-1.log 2>&1`
  EXIT=0 — fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures PASS; complexity and file-length
  "no new item in your files"; RESULT: PASS.

## Self-check

Filled in after the first `submit_check.py` run; see the committed version of
this section (the check itself is run before the final commit and its output
recorded here).

## Other findings

None. (The `test-5-family.log` "Not Run" above was an unbuilt sibling test
binary in this fresh build tree, not a code defect; it passes once built.)
