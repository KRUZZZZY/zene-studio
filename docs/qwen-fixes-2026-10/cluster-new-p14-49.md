FIXED

# Cluster new-p14-49: a queued bounce refused a track that changed, but not the mixer channel it was rendered through

**Verdict:** FIXED. The finding is REAL. A queued `render.queue_bounce` job re-checks the project identity,
each target track's XML and the tempo before it lands its audio, but none of those carry the state of the
mixer channels the child render runs the audio through. Rendering is a child process reading a serialised
copy of the session (`src/core/BounceInPlace.cpp:207` writes the copy, `:498` renders it), so a channel's
devices and fader are baked into the file. Until this fix an edit to such a channel while the job rendered
left every check green, and audio rendered through the old channel state was landed in the changed project.

## Evidence

| # | Claim | Source | What it shows |
|---|---|---|---|
| E1 | The stale check compares the document, the target tracks and the tempo only | `src/core/ControlCommandsRenderBounce.cpp:170-190` (before the fix) | `targetStillMatches()` = document identity, `trackFingerprint()` per target, then `rangeStillMatches()` and `tempoStillMatches()`. No mixer term. |
| E2 | A track's fingerprint is its own XML | `src/core/ControlCommandsRenderBounce.cpp:93-98` | `trackFingerprint()` hashes `captureTrackXml(track, ...)`. |
| E3 | That XML carries the route, not the channel | `src/core/Track.cpp:726-729` | `saveTrack()` writes the linked channel's **id** as the `mixlink` attribute and nothing of the channel itself. So a channel edit changes no track fingerprint. |
| E4 | The channel's state is what the render reads back | `src/core/Mixer.cpp:2686-2790` | `Mixer::saveSettings()` writes one `<mixerchannel>` per channel: its effect chain (`m_fxChain.saveState`), rack, post-fader inserts, hardware I/O, surround format, volume, pan, mute, solo, strip, frozen take, and every `<send>`. The child render loads exactly this document. |
| E5 | The render really is that copy | `src/core/BounceInPlace.cpp:203-213`, `:498` | `serialiseWithOnlyTracks()` calls `Engine::getSong()->saveProjectFile()` (207), muting the other tracks in the copy only; `runCliRender()` (498) renders that file. |
| E6 | Reproduced: the job lands instead of refusing | `logs/test-4-red-without-fix.log` | With the fix reverted, `aRoutedChannelChangeDuringBounceRefusesStaleAudio` gets `state = "done"` where it expects `"failed"`: the track was frozen with audio rendered through the old channel. |
| E7 | Fixed: the same run refuses | `logs/test-5-green-with-fix.log`, `logs/test-8-final-green.log` | Same test, `state = "failed"`, error names the mixer channel, and the track is not frozen. |
| E8 | Validation runs on the UI thread, not the audio thread | `src/core/RenderQueueBounce.cpp:211-216`, `:255` | The render finishes on the pool, and `finishBounce()` (which calls `applyFinishedBounce()` → `validateBounceTarget()`, 255) is invoked with `Qt::QueuedConnection` back to the queue object. `captureRenderMixer()` runs inside the control command. Neither touches the audio thread, so the realtime rules are not engaged at all: no new work per period. |

## The fix

* `include/ControlBounceSupport.h:70-88` — `RenderMixerState` (the stable ids of the channels on the render's
  path, and one fingerprint of their state) plus `captureRenderMixer()` / `renderMixerChanged()`.
* `src/core/ControlBounceSupport.cpp:150-236` — the mixer dependencies of a render:
  * `addChannelAndReceivers()` (154) walks the master (0), each track's own `mixerChannelModel()` channel, and
    every channel those send into, transitively, cutting a send loop at the first revisit — the same graph walk
    `ControlCommandsLowLatency.cpp:91-98` already does for its scope.
  * `mixerState()` (179) takes **one** `Mixer::saveSettings()` pass (186) — the product's own serialisation, so
    it cannot drift from what the render loads — drops the `<mixerchannel>` elements whose stable id is not on
    the render's path, removes `name`/`color`/`num` from the ones that stay (and `name` from `<vcagroup>`, 205),
    because a label or a position is not audio, and hashes the rest.
* `src/core/ControlCommandsRenderBounce.cpp:82` captures the state with the job (`:486`) and `:184-188` refuses
  the landing when it changed, between the track checks and the tempo check. One message, no new journal step,
  no new command.

Every caller is covered: `render.queue_bounce` and `render.queue_add`'s output-only bounce both enter
`queueBounceImpl()` → `prepareBounceJob()`, so all five operations (freeze_track, freeze_region, bounce_land,
flatten, range_bounce) validate their mixer dependencies.

Deliberate limits, so the check does not reject work it should accept: a channel the render does not run
through is excluded by id (its devices are not in the file), and renaming, recolouring or re-ordering a channel
does not fail a running bounce.

## Commands and exit codes (this session, unpiped)

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target ControlBounceSupportTest -j4` | 0 | `logs/build-1.log` |
| 2 | `ctest -R "^ControlBounceSupportTest$" --output-on-failure` (from `build/tests`, test first written) | 8 | `logs/test-1-red.log` |
| 3 | `cmake --build build --target ControlBounceSupportTest -j4` (product fix) | 0 | `logs/build-2.log` |
| 4 | `git diff -- include/ControlBounceSupport.h src/core/ControlBounceSupport.cpp src/core/ControlCommandsRenderBounce.cpp > logs/fix.patch` | 0 | 190-line patch |
| 5 | `git apply -R logs/fix.patch` | 0 | fix removed |
| 6 | `cmake --build build --target ControlBounceSupportTest -j4` | 0 | `logs/build-5-without-fix.log` |
| 7 | `ctest -R "^ControlBounceSupportTest$" --output-on-failure` — **must fail** | **8** | `logs/test-4-red-without-fix.log` |
| 8 | `git apply logs/fix.patch` | 0 | fix restored |
| 9 | `cmake --build build --target zene ControlBounceSupportTest -j4` | 0 | `logs/build-6-with-fix.log` |
| 10 | `ctest -R "^ControlBounceSupportTest$" --output-on-failure` — **must pass** | **0** | `logs/test-5-green-with-fix.log` |
| 11 | `ctest -R "ControlBounceSupportTest\|ControlRenderJobTest\|ControlBounceRenderTest\|BatchFreezeTest\|BounceInPlaceTest\|MixerBusFreezeTest\|ControlCommandsSnapshot\|ControlMixer\|MixerStripTest\|RenderJobQueueTest"` | 8 (two "Not Run": unbuilt binaries) | `logs/test-6-family-final.log` |
| 12 | `cmake --build build --target RenderJobQueueTest MixerStripTest -j4` then `ctest -R "RenderJobQueueTest\|MixerStripTest"` | 0 / 0 | `logs/build-7-more.log`, `logs/test-7-more.log` |
| 13 | `cmake --build build --target zene -j4` (product app) | 0 | `logs/build-3-zene.log` |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `logs/gates-1.log` |
| 15 | `ctest -R "^ControlBounceSupportTest$"` (final state) | 0 | `logs/test-8-final-green.log` |

Rows 1-4 are the first draft of the test: its track routing did not take (`InstrumentTrack`'s
`m_mixerChannelModel` range is sized at construction, when the mixer still has only the master, so `setValue()`
clamped to master and the mutated channel was not on the render's path). The test now widens that range and
asserts the route took (`QCOMPARE(source->mixerChannelModel()->value(), index)`). The authoritative RED/GREEN
are rows 6-10, run with the corrected test.

Run 11's exit is 8 because `RenderJobQueueTest` and `MixerStripTest` had no binary yet in this worktree
("Not Run"); both were built and run in 12 and passed. The seven tests that did run in 11 all passed,
including `ControlCommandsSnapshot` (no command was added) and `ControlRenderJobTest`'s
`savingQueuedBounceOutputAsProjectRefusesInstall` (the new check does not pre-empt its install-path refusal).

Gate table (`logs/gates-1.log`, unpiped EXIT 0):

```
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

## Test matrix

The regression test is `aRoutedChannelChangeDuringBounceRefusesStaleAudio` in
`tests/src/core/ControlBounceSupportTest.cpp:218` (with `anUnrelatedChannelChangeDuringBounceStillLands` at
:254 as the precision guard). The file already owned the bounce-support helpers and is registered; the case
could not go into `ControlRenderJobTest.cpp`, which is at the gate-7 limit (497 code lines before this change).

| Case | How | Result |
|---|---|---|
| Normal path (job lands) | `anUnrelatedChannelChangeDuringBounceStillLands`: a bounce of a track routed to `ch-a` completes `done` while an unrelated `ch-b` fader moves | passes with and without the fix (`logs/test-8-final-green.log`) — it is the guard that the new check is not over-broad |
| Failure (stale channel) | `aRoutedChannelChangeDuringBounceRefusesStaleAudio`: routed channel fader moved through `mixer.set_volume` while the child render runs (pid handshake + `ZENE_FAKE_RENDER_DELAY_MS`) | fails without the fix (`EXIT 8`, `logs/test-4-red-without-fix.log`), passes with it (`EXIT 0`) |
| Exhaustion / capacity | untouched: the mixer walk is bounded by `numChannels()`, the send walk by a visited set (a feedback loop is cut), and the fingerprint is one mixer serialisation per capture and per validation — no per-channel recursion depth beyond the channel count | `ControlRenderJobTest` capacity case passes (`logs/test-6-family-final.log`) |
| Reconfiguration | job of a deleted dependency channel: the id is absent from the fresh serialisation, so the hashes differ and the job refuses; a channel that is added or edited off the render's path does not | covered by construction; the positive half is the "unrelated channel" case above |
| Audio-thread constraints | nothing on the audio thread changed: capture runs in the control command, validation on the UI thread (E8). No new allocation, lock, wait or log on a render path | by inspection of E8 and the diff |
| Supported platforms | no platform-specific API: `QDomDocument`/`QCryptographicHash`/`QSet` are Qt, already used by the file it joins; no `#ifdef` added | builds here (Linux, GCC 16) |
| Timing | no sleep in the test: the child signals it started through `ZENE_FAKE_RENDER_PID_PATH` and the test waits for that file; the mutation happens in that window, and the job's own completion is polled | `logs/test-4-red-without-fix.log`, `logs/test-8-final-green.log` |

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R logs/fix.patch` (EXIT 0) → `cmake --build build --target ControlBounceSupportTest -j4`
  (EXIT 0) → `ctest -R "^ControlBounceSupportTest$"` **EXIT 8**, `aRoutedChannelChangeDuringBounceRefusesStaleAudio`
  reports `Actual "done"` / `Expected "failed"` (`logs/test-4-red-without-fix.log`). Restored:
  `git apply logs/fix.patch` (EXIT 0) → rebuild (EXIT 0) → same ctest command **EXIT 0**, "1/1 … Passed"
  (`logs/test-5-green-with-fix.log`), and again in the final state (`logs/test-8-final-green.log`, EXIT 0).
* **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values).**
  The seam is the render-queue test stand-in already used by this suite: the child writes
  `ZENE_FAKE_RENDER_PID_PATH` and then waits out `ZENE_FAKE_RENDER_DELAY_MS`
  (`tests/src/core/ControlBounceSupportTest.cpp:106-126`). The test does not sleep: it waits for the pid file
  (`QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pidPath), 5000)`), performs the mixer edit, and then polls
  `render.queue_report` until the job settles. The ordering the assertion depends on (edit before validation) is
  established by the pid handshake; the delay only bounds the window, so no result depends on a measured duration.
  Ordinals are not compared: the assertion is on the job's state and error text and on the track not being frozen.
* **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** Cause: `targetStillMatches()` never looked at the mixer (E1-E5). Callers: both
  `render.queue_bounce` (`ControlCommandsRenderBounce.cpp:536`) and `render.queue_add`'s output-only bounce
  (`:540`) enter `queueBounceImpl()` → `prepareBounceJob()`, so all five operations are covered. Siblings
  checked: `BatchFreeze` (its own check at `src/core/BatchFreeze.cpp:88-96`) has the same gap and is listed
  under Other findings — it is a separate subsystem and not a caller of the function I changed;
  `ControlCommandsTrackFlatten.cpp`, `ControlCommandsBounceLand.cpp` and `ControlCommandsFreeze.cpp` only call
  the shared helpers, whose signatures are unchanged apart from the new declarations; the header's other users
  (`ControlCommandsRangeBounce.cpp`, `ControlCommandsFreeze.cpp`, `ControlCommandsBusFreeze.cpp`,
  `ControlCommandsSubprocesses`-side users, and the test) were rebuilt by build-2/build-6 and pass.
* **No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it.** Nothing on the load or save path changed: the fix
  only *reads* the mixer through the product's own `Mixer::saveSettings()`, and the `ProjectIds::observe()` it
  performs on ids that are already live is a no-op (the ids were allocated through the same counter, and a
  bounce already serialises the project before queueing). The new refusal is limited to the channels the render
  actually runs through, by stable id; renaming, recolouring or re-ordering a channel is normalised away, and
  `anUnrelatedChannelChangeDuringBounceStillLands` shows a channel off the path can be edited while the job
  finishes. The whole bounce family (`BounceInPlaceTest`, `ControlBounceRenderTest`, `ControlRenderJobTest`,
  `BatchFreezeTest`, `MixerBusFreezeTest`, `MixerStripTest`, `RenderJobQueueTest`) passes
  (`logs/test-6-family-final.log`, `logs/test-7-more.log`), including the save-during-render case whose refusal
  comes from the install step, not from this check.
* **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** Not applicable: the verdict is FIXED (REAL), evidenced by E1-E7.
* **Sibling commands in the command files you changed — confirm each is consistent with your fix (or say why it
  is not affected).** The only command file I changed is `src/core/ControlCommandsRenderBounce.cpp`, which
  registers `render.queue_bounce` (and is reached by `render.queue_add`'s output-only bounce): both now validate
  the mixer dependency before landing, which is the same contract for either entry point — a job that would land
  audio rendered from a mixer state the project no longer has refuses with
  `a mixer channel the render runs through changed while the render was running; no edit was applied` and leaves
  the destination and the session untouched. The `app.*`, `arrangement.*` commands the check lists come from
  other files in this branch's diff, none of which this commit touches (`git show --stat ab029dcd` names four
  files plus this report); they are not affected.
* **Does the new check reject a legitimate caller?** No: `anUnrelatedChannelChangeDuringBounceStillLands`
  proves a channel off the render's path is ignored, and label/position attributes are removed before hashing.
* **Undo.** Unchanged: the refusal path returns before `installPreparedOutput()` and before the journal edit
  opens, so a refused job adds no undo step (the test asserts the affected track is untouched; the fader move
  is the user's own single step).
* **Control commands.** None added; `ControlCommandsSnapshot` passes.
* **Registration.** No new files: the four files changed are already in `tests/fork-sources.txt`
  (`include/ControlBounceSupport.h`, `src/core/ControlBounceSupport.cpp`, `src/core/ControlCommandsRenderBounce.cpp`,
  `tests/src/core/ControlBounceSupportTest.cpp`), so neither list file changed and no newline rule is at stake.
* **Gate 7 headroom.** `src/core/ControlCommandsRenderBounce.cpp` is 485 code lines after the change (limit 500);
  `src/core/ControlBounceSupport.cpp` 166, `include/ControlBounceSupport.h` 34,
  `tests/src/core/ControlBounceSupportTest.cpp` 216.
* **Not verified.** Local TSan does not run on this box, so the concurrency claim rests on the thread walk in E8
  and the diff, not on a sanitizer run. The mixer serialisation is taken with the same code a project save uses;
  I did not exercise a project carrying a third-party effect that writes volatile state into its saved element —
  if one existed, a bounce of it would refuse rather than land stale audio (the conservative direction).

## Other findings

* `src/core/BatchFreeze.cpp:88-96` (with its own `trackFingerprint()` at `:195-200`) has the same gap for
  `freeze.tracks`: it compares the targets' XML and the tempo, but not the mixer channels those renders run
  through. Not fixed here — it is a second async subsystem, outside this finding's scope.
* `mixerState()` keeps the `<send channel="N">` and `<vcagroup><member channel="N">` indices as the product
  writes them, so deleting or re-ordering an *unrelated* channel mid-render changes those indices and refuses a
  bounce it did not have to. Conservative, not a correctness hole; rewriting the indices to stable ids would be
  a separate change.
* The mixer's global sections (VCA groups, cue masters, downmix options) are inside the fingerprint, but the
  *track* side of a bounce still does not fingerprint an instrument's automation state beyond its XML; that is
  the same class as this bug and would need its own finding.
