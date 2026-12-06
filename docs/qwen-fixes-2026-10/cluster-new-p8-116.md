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

Answers to the `?` items from
`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-116`
(EXIT=0, RESULT: PASS; logged as `submit-check-1.log`):

- **The regression test FAILS with the product change reverted and PASSES with
  it.** Evidence above (procedure 4b): with `src/core/DawProjectReadTracks.cpp`
  reverted via `git apply -R fix.patch`, rebuild EXIT=0 and
  `ctest -R DawProjectInterchangeRoundTripTest` EXIT=8
  (`test-3-reverted.log`: `audioClipsSkipped` actual 2, expected 1); with the
  fix re-applied, rebuild EXIT=0 and the same ctest EXIT=0
  (`test-4-restored.log`). The first RED run before any fix also failed the
  same way (`test-1-red.log`, EXIT=8) while the other 70 tests passed.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The
  test feeds eight fixed inline XML documents to `dawProjectModelFromXml` and
  asserts the loss counts in the returned report; there is no timing, waiting
  or threading involved — the seam is the pure XML-to-model reader function
  itself, with all values written literally in the test table.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The only counting sites for these two fields are this reader
  (`DawProjectReadTracks.cpp:251-260` after the fix) and the session writer
  (`DawProjectSession.cpp:445,447`), which already counts each session clip
  once by track type; a search over `src/core/DawProject*.cpp` for
  `clip.name.isEmpty` / the increment sites confirmed no other reader path
  classified by name (the remaining `name.isEmpty()` in `DawProjectWrite.cpp`
  only decides whether to write a `name` attribute). The fallback for a
  contentless clip deliberately mirrors the session writer's sample-track rule.
- **No collateral damage.** No limit or check was added and no format, save or
  load behaviour changed besides the two loss counters: notes clips are still
  kept, contentless positive-duration clips are still counted once (the
  pre-existing `automationClipsSkipped == 1` case still passes), and old
  documents load identically. Evidence: the full
  `DawProjectInterchangeRoundTripTest` binary (71 tests) passes with the fix
  (`test-4-restored.log` EXIT=0), the `ctest -R DawProject` family passes 3/3
  (`test-6-family.log` EXIT=0), `zene` rebuilds (EXIT=0), and
  `feature_check.py` passes with no new complexity/file-length item (EXIT=0).
  Nothing new runs on the audio thread (import-time XML parsing only, no
  allocation/locking/logging added) and no control command or undo step changed.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is
  FIXED; the defect was reproduced on this branch before the fix (RED evidence
  above), so neither alternative verdict applies.

## Other findings

None. (The `test-5-family.log` "Not Run" above was an unbuilt sibling test
binary in this fresh build tree, not a code defect; it passes once built.)
