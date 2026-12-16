FIXED

# cluster new-p9-68 - BUG 10: a background extraction could land in the wrong project

Branch `bugs/qwen-new-p9-68`, base `8e48d6bd35` (`050/m0-train-62`).

## Verdict and evidence

**FIXED.** The finding is real on this branch: an extraction's landing checked only the video clip it started from, and
a clip is not a project.

The pre-fix code path (`src/core/ControlCommandsVideo.cpp`, finding line 191):

- `landExtracted` (pre-fix `:270-290`) tested `VideoReference::instance().clip(video.id)` and `*still == video`, then
  called `landAudio(video, wav)`. `VideoReference` is one process-wide `ProjectSection`
  (`include/VideoReference.h:65-107`, `src/core/VideoReference.cpp:40-46`) that `Song::clearProject()` empties
  (`ProjectSection::clearAll`, `include/ProjectSection.h:60-64`), so the same attachment re-establishes in the next
  document with the **same** clip id: ids restart per document at `video1`
  (`src/core/VideoReference.cpp:80-95`, `highestClipNumber` at `:54`). The finding's precondition - "another project
  with the same video attachment" - therefore satisfies the old check field for field (`VideoAttachment::operator==`
  is defaulted, `include/VideoReference.h:54`), and
- `landAudio` (`src/core/ControlCommandsVideo.cpp:261-268`) builds the track on `Engine::getSong()` and
  `recordCreatedTrack` records its undo step in that song's journal: the track - and the undo step - went to whatever
  project was active when the decode finished.

The identity the finding asks for already exists and is the established guard for every other asynchronous landing on
this tree:

- `include/Song.h:533-534` - `documentIdentity()`: "Identity of this loaded document; changes whenever clearProject()
  replaces its contents."
- `src/core/Song.cpp:1768` - `clearProject()` bumps it (`m_documentIdentity = nextDocumentIdentity()`), and
  `Song::loadProject()` calls `clearProject()` (`src/core/Song.cpp:2167`), so a project switch or a reload of the same
  file changes it.
- `src/core/ControlCommandsRenderBounce.cpp:163-170` (captured at `:491`) and `src/core/BatchFreeze.cpp:84-86`
  (captured at `src/core/ControlCommandsFreezeBatch.cpp:109`) refuse their landing on exactly this comparison. The
  video extraction was the one background landing without it.

Reproduced before any product change: the new case fails on the unmodified tree, and the failure is the bug - the task
ends `Done` (2) instead of `Failed` (3), i.e. the track landed in the project the test switched to:

```
FAIL!  : VideoTrackTest::backgroundExtractionDoesNotLandInAnotherProject() Compared values are not the same
   Actual   (static_cast<int>(stateOf()))        : 2
   Expected (static_cast<int>(TaskState::Failed)): 3
   Loc: [../../tests/src/core/VideoTrackTestParts2.h(261)]
```

## Fix (at the cause: capture the document, verify it before landing)

- `src/core/ControlCommandsVideo.cpp:308` - `extractInBackground` captures `Engine::getSong()->documentIdentity()`
  when the request arrives, next to the WAV and the clip it already captured.
- `src/core/ControlCommandsVideo.cpp:319` and `:323` - the identity travels with the worker and with the completion
  that the worker posts (`Qt::QueuedConnection`).
- `src/core/ControlCommandsVideo.cpp:276` and `:284-290` - `landExtracted` takes it and refuses when
  `song == nullptr || song->documentIdentity() != documentIdentity`: the task ends `Failed` with "the project was
  replaced or reloaded while its audio was extracted; the WAV is kept at %1" and nothing is added. That is the
  wording of the two sibling guards (`ControlCommandsRenderBounce.cpp:167`, `BatchFreeze.cpp:86`), and the WAV stays
  on disk as the existing clip-changed refusal already documents.
- The clip check below (`:291-297`) is unchanged: a clip edited or removed in the *same* project is still refused.
- `src/core/ControlCommandsVideo.cpp:273-275` and `:301-303` - the two comments state the contract (document + clip).

No command, schema, description or undo step was added: `git diff --stat` is three files, and none of them is a
reversibility table or a command registration. The `ControlCommandsSnapshot` canary cannot move.

## Regression test

`tests/src/core/VideoTrackTest.cpp:399-402` (declaration) and `tests/src/core/VideoTrackTestParts2.h:238-270`
(definition), in the existing file for this area, already registered (`tests/fork-sources.txt:845`, `:3177`;
`tests/CMakeLists.txt:1304`). One case, `backgroundExtractionDoesNotLandInAnotherProject`:

1. clear the project, `video.attach` the fixture's real clip at tick 192, remember `documentIdentity()`;
2. `video.extract_audio {out, background:true}` and take the task id;
3. **switch project before the landing can run**: `song->clearProject()` (identity check asserted) and put the *same*
   `VideoAttachment` - same path, offset, fps, duration, size, audio flag and clip id - on the video track
   (`VideoReference::instance().set(attached)`, asserted equal). That is the finding's "another project with the same
   video attachment";
4. pump events (`QTRY_VERIFY_WITH_TIMEOUT(stateOf() != Running, 20000)`) and assert the task ended `Failed`, its status
   names the project, `song->tracks().size() == 0`, and the WAV was kept.

Why it is deterministic, not a race: `ControlRegistry::runOnUiThread` runs a command inline when it is called on the
application thread (`src/core/ControlRegistry.cpp:219-225`), and the completion is posted to `TaskCenter` with
`Qt::QueuedConnection` (`ControlCommandsVideo.cpp:323`). Queued work on this thread runs only when an event loop is
pumped, so the switch in step 3 is strictly before the landing - the test injects the interleaving instead of hoping
for it. No wall-clock value, sleep or thread takes part; the two document identities are compared directly.

Test matrix:

| path | case |
| --- | --- |
| normal | an uninterrupted background extraction still lands one track, one undo step: existing `extractAudioInTheBackgroundLandsWhenItCompletes` (passes in the family run) |
| failure | a failed/cancelled decode still ends `Failed`/`Cancelled` before the new check: existing `aCancelledBackgroundExtractionAddsNothing`, `extractAudioRefusesItsOwnSource*` (pass) |
| exhaustion | no new limit, name range and `MaxAudioNames` untouched; `VideoAudioNameTest` passes |
| reconfiguration | **the bug**: project switched, same attachment -> `Failed`, no track, WAV kept (new case) |
| audio thread | nothing on the audio thread: `landExtracted` runs on the interface thread, the worker only decodes, no new lock, allocation or log in process/render code |
| platforms | `quint64` from `Song`, no Qt-6-only API, no FFmpeg API in the change. The case needs FFmpeg to attach/extract, so its body is compiled under `ZENE_HAVE_FFMPEG`; a no-FFmpeg build asserts `!VideoDecoder::available()` and its `video.*` refusal is covered by `withoutFfmpegEveryCommandIsUnavailable` |

Case length is one function with no helper decisions beyond the asserts (CCN within the gate); the gate table below
reports no new complexity or file-length item.

## Commands run (EXIT codes as seen)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-68.r1/logs/`.

| step | command (cwd = worktree unless noted) | log | EXIT |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target VideoTrackTest -j4` | `build-1.log` | 0 |
| **RED run** (no product change) | `cd build/tests && ./VideoTrackTest backgroundExtractionDoesNotLandInAnotherProject` | `test-red-1.log` | **1** |
| **RED run, ctest family** | `cd build/tests && ctest -R VideoTrackTest --output-on-failure` | `test-red-2.log` | **8** (`Totals: 35 passed, 1 failed`) |
| GREEN build | `cmake --build build --target VideoTrackTest zene -j4` | `build-2.log` | 0 |
| **GREEN run** | `cd build/tests && ./VideoTrackTest backgroundExtractionDoesNotLandInAnotherProject` | `test-green-1.log` | **0** |
| family run 1 | `cd build/tests && ctest -R Video --output-on-failure` | `test-green-2.log` | **8** (7 of 11 "Not Run": their binaries were not built in this tree; `NoFfmpegVideoClipsCompileCheck` failed on a missing generated `VideoClipsGuiTest.moc`) |
| sibling build 1 | `cmake --build build --target VideoClipsTest VideoAudioNameTest VideoFfmpegTest -j4` | `build-3.log` | 0 |
| sibling run 1 | `cd build/tests && ctest -R "VideoTrackTest\|VideoClipsTest\|VideoAudioNameTest\|VideoFfmpegTest\|NoFfmpegVideoClipsCompileCheck" --output-on-failure` | `test-green-3.log` | **8** (4 pass; the compile check then failed on a missing `VideoClipsGuiTest.moc`) |
| sibling build 2 | `cmake --build build --target VideoClipsGuiTest -j4` | `build-4.log` | 0 |
| compile check | `cd build/tests && ctest -R NoFfmpegVideoClipsCompileCheck --output-on-failure` | `test-green-4.log` | **0** (it passes once the GUI target's moc exists: the earlier failure was a build-tree artifact, not this change) |
| sibling build 3 | `cmake --build build --target VideoTestClipTest VideoTestClipPortabilityTest ArrangerOverlaysVideoLaneTest -j4` | `build-5-family.log` | 0 |
| **final family run** | `cd build/tests && ctest -R Video --output-on-failure` | `test-green-5-family.log` | **0** (11 of 11 passed) |
| 4b save patch | `git diff -- src/core/ControlCommandsVideo.cpp > .../logs/fix.patch` | - | 0 |
| 4b revert | `git apply -R .../logs/fix.patch` | - | 0 |
| 4b reverted build | `cmake --build build --target VideoTrackTest -j4` | `4b-build-without-fix.log` | 0 |
| **4b reverted run** | `cd build/tests && ./VideoTrackTest backgroundExtractionDoesNotLandInAnotherProject` | `4b-test-without-fix.log` | **1** (`Actual: 2`, `Expected: 3`) |
| 4b restore | `git apply .../logs/fix.patch` | - | 0 |
| 4b restored build | `cmake --build build --target VideoTrackTest zene -j4` | `4b-build-with-fix.log` | 0 |
| **4b restored run** | `cd build/tests && ./VideoTrackTest backgroundExtractionDoesNotLandInAnotherProject` | `4b-test-with-fix.log` | **0** (`Totals: 3 passed, 0 failed`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | **0** |
| completion check 1 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-68` | `submit-1.log` | **1** (before the commit: no commit, dirty tree, report and self-check missing, tests uncommitted) |
| completion check 2 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-68` | `submit-2.log` | **0** (`RESULT: PASS - submit`) |

Gate table (`gate-1.log`):

```
feature-check kads-new-p9-68 (base 8e48d6bd3, 3 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Reverted-state output (`4b-test-without-fix.log`):

```
FAIL!  : VideoTrackTest::backgroundExtractionDoesNotLandInAnotherProject() Compared values are not the same
   Actual   (static_cast<int>(stateOf()))        : 2
   Expected (static_cast<int>(TaskState::Failed)): 3
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 712ms
```

Restored-state output (`4b-test-with-fix.log`):

```
PASS   : VideoTrackTest::backgroundExtractionDoesNotLandInAnotherProject()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 993ms
```

## Files changed

`src/core/ControlCommandsVideo.cpp`, `tests/src/core/VideoTrackTest.cpp`,
`tests/src/core/VideoTrackTestParts2.h`, this report. All three source/test files are already listed in
`tests/fork-sources.txt` (`:2004`, `:3177`, `:845`), so no registration list changed and none was added to
`tests/upstream-modifications.txt` (no inherited file was touched).

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Both directions
   were run this session on the same tree. Reverted (`git apply -R fix.patch`, EXIT 0; rebuild
   `4b-build-without-fix.log` EXIT 0): `4b-test-without-fix.log` **EXIT 1**, `Actual: 2` / `Expected: 3`. Restored
   (`git apply fix.patch`, EXIT 0; rebuild `4b-build-with-fix.log` EXIT 0): `4b-test-with-fix.log` **EXIT 0**,
   `Totals: 3 passed, 0 failed`. The RED state was also recorded before the first product edit: `test-red-1.log`
   EXIT 1 and the family run `test-red-2.log` EXIT 8.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."**
   No clock, no sleep, no thread is started by the test. The seam is Qt's own ordering plus the product's threading
   contract: `ControlRegistry::runOnUiThread` runs the handler inline on the application thread
   (`src/core/ControlRegistry.cpp:219-225`), the worker posts its completion with `Qt::QueuedConnection`
   (`src/core/ControlCommandsVideo.cpp:323`), and queued work on this thread cannot run while the test is between
   statements. The test therefore performs the project switch *before* any event loop is pumped, then pumps it with
   one bounded `QTRY_VERIFY_WITH_TIMEOUT(... != Running, 20000)` - a wait on the task's observable state, with the
   20 s only a safety bound (the passing run takes under a second). The injected values are the document identity
   (`documentIdentity()` compared before/after the switch) and the attachment (asserted equal to the original).
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
   consistent."** `landExtracted` has one caller, the completion lambda at `ControlCommandsVideo.cpp:323-327`;
   `extractInBackground` has one caller, `extractAudio:349`. The synchronous path (`:353-354`) lands in the same
   `video.extract_audio` call and needs no identity. Siblings were checked: `video.attach`, `video.clip_add`,
   `video.clip_remove`, `video.detach`, `video.get_state`, `video.set_offset`, `video.render_frames` and
   `video.window_show` (`ControlCommandsVideo.cpp:368-402`) are all synchronous project edits;
   `ControlCommandsVideoRender.cpp` starts no worker (`QThreadPool`/`TaskCenter`/`invokeMethod`: no match). The other
   asynchronous track landings already carry the same guard: `ControlCommandsRenderBounce.cpp:163-170`, `:491` and
   `BatchFreeze.cpp:84-86`, `ControlCommandsFreezeBatch.cpp:109`. Landings that are synchronous were checked and left
   alone: `ControlCommandsSubprojects.cpp:201` (`addSubproject` renders and lands in one call),
   `ControlCommandsRecorder.cpp:101-128`, `ControlCommandsAudioAnalysis.cpp:118`, `ControlCommandsAudioSlice.cpp:270`.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does
   not hit other callers that legitimately exceed it."** No format, attribute, command, schema or description
   changed: the three changed files are the two video-extraction functions and comments plus the test. Nothing here
   is read at load or written at save, so saved projects round-trip byte for byte and `documentIdentity()` is not
   persisted. The check adds no limit: it is a captured value compared with the live one, and it is only read on the
   background completion path. A same-project extraction that is not interrupted still lands (existing
   `extractAudioInTheBackgroundLandsWhenItCompletes` passes in `test-green-5-family.log`), a clip edited in the same
   project is still refused by the untouched clip check, and a failed or cancelled decode still reports
   `Failed`/`Cancelled` before the new guard (existing cases pass). The 11-test family run includes the two
   no-FFmpeg checks and passed 11 of 11 (`test-green-5-family.log`, EXIT 0).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
   it."** Not applicable: the verdict is FIXED, and the RED runs above are the proof that the defect was present on
   this branch (`test-red-1.log`, `4b-test-without-fix.log`).

6. **"Sibling commands in the command files you changed - confirm each is consistent with your fix (or say why
   it is not affected): video.attach, video.clip_add, video.clip_remove, video.detach, video.extract_audio,
   video.get_state, video.render_frames, video.set_offset, video.window_show."** All nine are registered from
   `registerVideoCommands` (`src/core/ControlCommandsVideo.cpp:368-402`) except `video.render_frames`
   (`src/core/ControlCommandsVideoRender.cpp`) and `video.window_show` (`src/gui/VideoWindow.cpp`); only
   `video.extract_audio` starts a worker, and its schema, description and undo behaviour are unchanged.

   | command | why it is consistent / not affected |
   | --- | --- |
   | `video.attach` | synchronous: probe + `recordClips`, one undo step; no worker, no landing |
   | `video.clip_add` | synchronous: append + `recordClips`; no worker, no landing |
   | `video.clip_remove` | synchronous: erase + `recordClips`; no worker, no landing |
   | `video.detach` | synchronous: `recordClips({})`; no worker, no landing |
   | `video.extract_audio` | the changed command: the synchronous form still decodes and lands in one call (no window); the background form captures `documentIdentity()` and refuses to land in another document, adding nothing and keeping the WAV |
   | `video.get_state` | read-only (`stateJson`), no edit, no landing |
   | `video.render_frames` | synchronous: `ControlCommandsVideoRender.cpp` contains no `QThreadPool`, `TaskCenter` or `invokeMethod` (searched); it writes images to the path the caller names and does not touch the project |
   | `video.set_offset` | synchronous: rewrite one clip + `recordClips`; no worker, no landing |
   | `video.window_show` | shows the video window (`src/gui/VideoWindow.cpp`), no project state and no landing |

   No sibling gained or lost a command, a schema field or an undo step; the `ControlCommandsSnapshot` canary is
   unmoved.

Additional checks for this unit's rules:

- **No new control command, no canary move.** `git diff --stat` names `src/core/ControlCommandsVideo.cpp` only among
  product files; no registration, reversibility row or description string is touched, and
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` is unchanged.
- **Undo stays one honest step.** The successful landing still calls `landAudio` -> `recordCreatedTrack` exactly once;
  the refused landing adds nothing at all, so an interrupted extraction leaves no undo step in either project.
- **Realtime.** No process/render/play-handle code changed; `landExtracted` runs on the interface thread and the
  worker only calls `extractVideoAudio`. The change adds no allocation, lock, wait or log to any audio-thread path.
- **No test skip added.** The new case contains no `QSKIP`/`QEXPECT_FAIL`/`xfail`. Its body is compiled under
  `ZENE_HAVE_FFMPEG` because attaching and decoding a video needs FFmpeg; the `#else` branch asserts
  `!VideoDecoder::available()`, and the no-FFmpeg refusal contract is the existing `withoutFfmpegEveryCommandIsUnavailable`
  case. On the macOS CI configuration (no FFmpeg) this case therefore checks the availability invariant only - said
  here rather than hidden behind a skip.

## Other findings

- **Same pattern, no shared guard.** `ControlCommandsRenderBounce.cpp`, `BatchFreeze.cpp`/`ControlCommandsFreezeBatch.cpp`
  and now this file each capture `Song::documentIdentity()` by hand. A small `control::projectStillCurrent(quint64)`
  helper (one function, one message prefix) would make a future asynchronous landing impossible to write without the
  check. Narrowly scoped; not done here because it would touch three command files this unit does not need.
- **`landAudio` still reads `Engine::getSong()` itself** (`ControlCommandsVideo.cpp:261-268`). `landExtracted` now
  proves the pointer is not null immediately before the call, and the synchronous path runs inside a
  `requiresEngine` handler, so no null path is left on either caller; passing the checked `Song*` into `landAudio`
  would be a refactor of a shared helper, out of scope for this bug.
- **`video.extract_audio`'s description** still says the track "lands when the decode completes". It now also requires
  the same document; the sentence remains true but could name the refusal. Changing it would move the description
  canary, so it is left for a documentation unit.
