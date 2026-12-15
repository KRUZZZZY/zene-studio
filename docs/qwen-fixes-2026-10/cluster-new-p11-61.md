FALSE-POSITIVE

# cluster new-p11-61: "Background extraction ignores the decoder's success result"

Finding (Luna patrol, `new:needs_context`, confidence low): `src/core/ControlCommandsVideo.cpp:218`
(historical numbering) — "The background path ignores `extractVideoAudio`'s return value and decides
success solely from whether `why` is non-empty. The synchronous path checks the return value. … If
extraction returns false with an empty reason, the completion callback proceeds to create a track and
marks the task Done even though decoding failed."

## Verdict: FALSE-POSITIVE

The code shape the finding describes is real and is still there today: the background worker drops the
`bool` and the landing decides on the message. But the trigger — "extraction returns false with an empty
reason" — cannot happen on this branch, because `extractVideoAudio` computes its return value *from that
message*. The background path's `why.isEmpty()` therefore carries exactly the information the return value
would carry; there is no state in which the two disagree.

1. **The worker drops the bool** (`src/core/ControlCommandsVideo.cpp:307-316`):
   ```cpp
   QThreadPool::globalInstance()->start([control, video, wav, taskToken, shutdownConnection] {
       VideoAudio audio;
       QString why;
       extractVideoAudio(video.path, wav, &audio, &why, control.get());   // :310, result discarded
       QMetaObject::invokeMethod(&TaskCenter::instance(), [video, wav, taskToken, why, shutdownConnection,
           cancelled = control->cancel.load()] {
           QObject::disconnect(shutdownConnection);
           landExtracted(video, wav, taskToken, why, cancelled);          // :314
       }, Qt::QueuedConnection);
   });
   ```
2. **The landing decides on that same message** (`src/core/ControlCommandsVideo.cpp:273-290`):
   `landExtracted` finishes the task as `Cancelled` or `Failed` with `why` when it is non-empty (`:276-280`),
   fails it when the project's clip changed (`:281-287`), and only with an empty `why` creates the track and
   answers `Done` (`:288-289`).
3. **The bool *is* the message** (`src/core/VideoAudioExtract.cpp:287-292`):
   ```cpp
   bool extractVideoAudio(const QString& video, const QString& wav, VideoAudio* out, QString* error, VideoExtractControl* control)
   {
       *error = extract(video, wav, out, control);
       releaseClaim(wav);
       return error->isEmpty();          // :291 — false ⟺ a non-empty reason
   }
   ```
   Every early return in `extract()` (`src/core/VideoAudioExtract.cpp:257-283`) is an error text or the one
   success return: `:262`, `:264`, `:267`, `:268`, `:270`, `:271`, `:274` (`decodeFailureText`), `:278`,
   `:280` all return a non-empty `QObject::tr(...)` string; only `:282` returns `QString()`, after
   `sink.commit()` has published the WAV and `*out` is set (`:280-282`). The no-FFmpeg overload
   (`:296-301`) sets `VideoDecoder::unavailableReason()` (`src/core/VideoDecoder.cpp:225-229`, a fixed
   non-empty string) and returns false.
4. **The contract says the same** (`include/VideoAudioExtract.h:54-64`): "False, with @a error, when the
   video has no audio, the file cannot be written, nothing decodes, or the build has no FFmpeg; a failed or
   cancelled run leaves @a wav unchanged".
5. **Cancellation is already a failure with a reason.** `decodeFailureText`
   (`src/core/VideoAudioExtract.cpp:249-254`) turns a cancelled decode into
   "the extraction was cancelled", never an empty string, so a cancelled background run reaches
   `landExtracted` with a non-empty `why` and finishes as `TaskState::Cancelled`
   (`src/core/ControlCommandsVideo.cpp:278`). The finding's "including cancellation" is therefore the
   behaviour that exists.
6. **In a build without FFmpeg the background branch is unreachable anyway**: `extractAudio` answers
   `requires` at `src/core/ControlCommandsVideo.cpp:323` (before the `background` branch at `:337`), so the
   `#else` overload above is never reached from `video.extract_audio`.

The synchronous path's check (`src/core/ControlCommandsVideo.cpp:341`) and the background path's
`why.isEmpty()` test the same value, so a failed decode cannot reach `landAudio` on either path.

**Why there is no regression test.** A test in this area must observe a difference between "the bool" and
"`why` is empty". They are the same value (`src/core/VideoAudioExtract.cpp:291`), so any such test would
pass on the unmodified code: the "fix" the finding proposes — capture the bool and hand it to
`landExtracted` — is behaviour-preserving, and a test that passes without the fix is a wrong test. I did not
weaken any test, and I changed no product code. The behaviour that does exist is already pinned by tests I
rebuilt and ran unchanged in this session (below): `VideoTrackTest::aCancelledBackgroundExtractionAddsNothing`
(`tests/src/core/VideoTrackTestParts2.h:27-48`) checks that a background extraction that did not complete
adds no track and leaves no WAV, and `extractAudioInTheBackgroundLandsWhenItCompletes`
(`tests/src/core/VideoTrackTestParts1.h:399-422`) checks that a completed one lands its track and answers
`Done`. The failure ⇒ non-empty-reason half is asserted at the callee:
`tests/src/core/VideoAudioNameTest.cpp:144-146`, `tests/src/core/VideoTrackTestParts1.h:365-366` (partial
WAV write), `:385-386` (cancelled decode), `tests/src/core/VideoTrackTestParts2.h:62-63` (resampler error).

## Test matrix (what a fix here would have to cover)

| Path | State | Verdict for this finding |
| --- | --- | --- |
| normal | decode succeeds, track lands at the clip's offset, task `Done`, one undo step | unchanged; `extractAudioInTheBackgroundLandsWhenItCompletes` passes |
| failure | decode returns false: no track, task `Failed` (or `Cancelled`) with the decoder's text | unreachable with an empty text (`VideoAudioExtract.cpp:291`); asserted at the callee |
| cancellation | `task.cancel` sets `control->cancel`, decode stops, no WAV, no track | `aCancelledBackgroundExtractionAddsNothing` passes |
| exhaustion | default WAV name search up to `MaxAudioNames` (`ControlCommandsVideo.cpp:196-200`) | untouched by this finding; `VideoAudioNameTest` passes |
| reconfiguration | project's video changed while the WAV was written → task `Failed`, WAV kept (`:281-287`) | untouched; no code change |
| audio thread | no product change; the landing is a queued main-thread call (`:311-315`), the decode runs on `QThreadPool::globalInstance()` | nothing added |
| platforms | no code change; the `#else` overload of `extractVideoAudio` keeps its non-empty reason | nothing added |

## Commands and results

No product code was changed, so there is no RED/GREEN pair: the evidence is the code above (the
`FALSE-POSITIVE` artifact is the `code-reference` in the proof manifest). Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-61.r1/logs/`.

| # | Exact command | EXIT | Observed |
| --- | --- | ---: | --- |
| 1 | `cmake --build build --target VideoTrackTest VideoAudioNameTest -j4 > .../logs/build-1.log 2>&1; echo BUILD_EXIT=$?` | 0 | `[100%] Built target VideoAudioNameTest`, `BUILD_EXIT=0` (`build-1.log`) |
| 2 | from `build/tests`: `ctest -R "VideoTrackTest\|VideoAudioNameTest" --output-on-failure > .../logs/test-1.log 2>&1; echo TEST_EXIT=$?` | 0 | `1/2 Test #441: VideoTrackTest … Passed`, `2/2 Test #447: VideoAudioNameTest … Passed`, `100% tests passed out of 2`, `TEST_EXIT=0` (`test-1.log`) |
| 3 | from `build/tests`: `ctest -R VideoTrackTest -V > .../logs/test-2.log 2>&1; echo TEST_EXIT=$?` | 0 | `Totals: 34 passed, 0 failed, 1 skipped`; the skip is the by-design no-FFmpeg case (`withoutFfmpegEveryCommandIsUnavailable … this build has FFmpeg`), so this build has FFmpeg and the extraction cases really ran (`test-2.log`) |
| 4 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo GATES_EXIT=$?` | 0 | all eight gate rows `PASS`, `RESULT: PASS`, `GATES_EXIT=0` (`gates-1.log`) |

The tests that pin this area pass unchanged, including
`VideoTrackTest::aPartialWavWriteFailsAndRemovesTheFile`,
`cancelledDirectExtractionPreservesExistingDestination`,
`extractAudioInTheBackgroundLandsWhenItCompletes`,
`completedBackgroundExtractionDisconnectsItsShutdownHook`,
`aCancelledBackgroundExtractionAddsNothing` and
`aResamplerErrorFailsTheExtractionAndPublishesNoWav` (see `test-2.log`).

## Self-check

- **Regression test fails with the product change reverted and passes with it.** Not applicable: the verdict
  is `FALSE-POSITIVE` and no product hunk exists to revert (command 1-3 above rebuild and rerun the existing
  video tests unchanged, exit 0). The reason a discriminating test cannot exist is in "Why there is no
  regression test" — `extractVideoAudio` returns `error->isEmpty()` (`src/core/VideoAudioExtract.cpp:291`),
  so the return value and the background path's `why.isEmpty()` are one value.
- **The test is deterministic (no wall clock, sleep or race).** No test was added. The existing background
  tests synchronise on `TaskCenter` state with `QTRY_VERIFY_WITH_TIMEOUT`, not on sleeps; they were run
  unchanged (command 3).
- **The fix is at the cause and complete: every caller and sibling checked.** No fix was made. Both callers of
  `extractVideoAudio` were checked: the synchronous one (`src/core/ControlCommandsVideo.cpp:341`, which tests
  the bool and then forwards `why`) and the background one (`:307-316`, which forwards `why` and lets
  `landExtracted` decide at `:276`). Both receive the same two values from the same function, and both
  overloads (`:287-292` with FFmpeg, `:296-301` without) make false imply a non-empty reason.
- **No collateral damage.** No product, header, test or list file was touched by this report. Old projects,
  saved data and the `ControlCommandsSnapshot` canary are unaffected; no command was added; no undo step
  changed; nothing new runs on the audio thread.
- **FALSE-POSITIVE evidence.** `src/core/VideoAudioExtract.cpp:291` (`return error->isEmpty();`),
  `src/core/ControlCommandsVideo.cpp:276-289` (`landExtracted` fails on a non-empty `why` and lands only
  without one), `include/VideoAudioExtract.h:54-64` (the documented contract), plus the existing tests listed
  above that assert `!extracted ⟹ !error.isEmpty()`.

## Other findings

- `landExtracted` reports `TaskState::Cancelled` rather than `Failed` when a real write failure coincides
  with a requested cancel (`src/core/ControlCommandsVideo.cpp:278`); the message still carries the write
  error. Cosmetic, pre-existing, outside this finding — not changed.
- The existing video tests skip when the FFmpeg test clip cannot be made
  (e.g. `tests/src/core/VideoTrackTestParts1.h:349`). Pre-existing and untouched; this build has FFmpeg, so
  the extraction cases ran (command 3).
