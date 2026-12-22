FIXED

# Cluster new-p14-49: a queued bounce now refuses a mixer channel that changed while it rendered

**Verdict:** FIXED (REAL). A bounce renders a serialised copy of the session in a child process
(`src/core/BounceInPlace.cpp:207`, `:498`), so the devices and fader of the channels its tracks play through -
and the alignment they impose - are baked into the audio it lands. The stale-job check re-checked the document,
each target track's XML (which carries only the route, `Track.cpp:726-729`) and the tempo
(`ControlCommandsRenderBounce.cpp:170-190` before this cluster), so an edit to a channel the render ran through
left every check green and audio rendered through the old channel state was landed.

Round 1 and round 2 were sent back. Round 3 (below, "Round 3") makes the fingerprint independent of strip order
and splits `keepPathVcaGroups`; the earlier points are answered in "What the review changed".

## Evidence

| # | Claim | Source | What it shows |
|---|---|---|---|
| E1 | The stale check compared the document, the tracks and the tempo only | `src/core/ControlCommandsRenderBounce.cpp:170-190` (before) | `targetStillMatches()` = document identity, `trackFingerprint()` per target, `rangeStillMatches()`, `tempoStillMatches()`. No mixer term. |
| E2 | A track's fingerprint is its own XML | `src/core/ControlCommandsRenderBounce.cpp:93-98` | `trackFingerprint()` hashes `captureTrackXml(track, ...)`. |
| E3 | That XML carries the route, not the channel | `src/core/Track.cpp:726-729` | `saveTrack()` writes the linked channel's id as `mixlink` and nothing of the channel. |
| E4 | The channel's state is what the render reads back | `src/core/Mixer.cpp:2686-2800` | `Mixer::saveSettings()` writes devices, rack, post-fader inserts, hardware I/O, surround, volume, pan, mute, solo, strip, frozen take and every `<send>`; the child render loads exactly this. |
| E5 | The render really is that copy | `src/core/BounceInPlace.cpp:203-213`, `:498` | `serialiseWithOnlyTracks()` → `saveProjectFile()` (207); `runCliRender()` (498) renders that file. |
| E6 | Reproduced: the job lands instead of refusing | `logs/test-6-red-without-fix.log` | With the product change reverted, `aRoutedEffectEditDuringRangeBounceRefusesStaleAudio` gets `state = "done"` where it expects `"failed"`. |
| E7 | Fixed: the same run refuses | `logs/test-7-green-with-fix.log`, `logs/test-12-restored.log` | `state = "failed"`, the error names the mixer channel, `trackCount()` is unchanged and the destination does not exist. |
| E8 | Validation runs on the UI thread, not the audio thread | `src/core/RenderQueueBounce.cpp:211-216`, `:255` | The render finishes on the pool and `finishBounce()` (→ `validateBounceTarget()`, 255) is invoked with `Qt::QueuedConnection` back to the queue object; `captureRenderMixer()` runs inside the control command. Nothing per period changed: no new allocation, lock, wait or log on a render path. |
| E9 | Inbound channels are alignment dependencies | `src/core/Mixer.cpp:2260-2298` | `resolveLatency()` raises a channel's input point from every enabled, non-feedback incoming send and every non-deferred sidechain receive, and adds the sender chain's own latency; a switched-off route is skipped (2267-2272), a feedback edge (2276-2284) and a deferred sidechain (2279-2285) too. |
| E10 | A hosted instrument's extra buses are separate destinations | `include/InstrumentOutputBuses.h:47-58`; `src/core/InstrumentOutputBuses.cpp:211-223` | A routed bus bypasses the track's own channel and plays into the channel its route names (a stable `ch-<n>` id), so that channel is on the render's path without being the track's route. |
| E11 | Strip display state is not audio | `src/core/MixerStrip.cpp:349-353`, `:378-379`; `src/core/Mixer.cpp:2713-2714` | `note` (tooltip), `metermode` and `name`/`color`/`num` are labels, meter choice and position; `offset` (channel delay) is audio and stays in the hash. |
| E12 | VCA groups scale only their members | `src/core/Mixer.cpp:2804-2841`; `src/core/Mixer.h` `vcaGroupForChannel`/`m_vcaGain` | A group's `vca`/`muted`/`soloed` reach a channel only through membership, so only groups with a member on the path (and the groups they are nested in) are hashed. |
| E13 | Route references are written as positions | `src/core/Mixer.cpp:2760-2765` (`<send channel="N">`), `:2799-2803` (`<bus sources>`), `:2837-2841` (`<member channel="N">`); `:1586-1600` (`moveChannelLeft/Right` swaps positions) | Hashing them as written made a strip's position part of the fingerprint; they are rewritten to stable ids before hashing. |

## What the review changed

| Review point | Change | Evidence |
|---|---|---|
| The required agent-path reproduction was missing (freeze + fader, no range bounce, no effect, nothing about the destination) | The case is now a queued **`range_bounce`** whose routed channel gets an **effect through `plugin.load`**, asserting `failed`, `trackCount()` unchanged and **no output file** | `tests/src/core/ControlBounceSupportTest.cpp:299-325`; E7 |
| The pid file only signalled startup; a late parent could lose the race | The child now waits for a **release file** before writing anything: `ZENE_FAKE_RENDER_RELEASE_PATH`. The parent releases it *after* the edit, so completion cannot precede the edit - no sleep, no window | `tests/src/core/ControlBounceSupportTest.cpp:133-145` (child), `:319` (release) |
| Routed instrument auxiliary outputs were missed | `captureRenderMixer()` adds every routed output bus of a target track through `InstrumentOutputBuses::routeOf()` | `src/core/ControlBounceSupport.cpp:384-392`; E10; case `aRoutedOutputBusIsOnTheRenderPath` |
| Inbound latency dependencies were missed | A second walk adds every channel that reaches the path through an enabled, non-feedback send or a non-deferred sidechain, transitively; their own latency and their outgoing edges (with pre-fader/deferred flags) are hashed | `src/core/ControlBounceSupport.cpp:221-262`, `:264-286`; E9; case `anIncomingSenderIsDependencyForLatencyOnly` |
| A routed strip's tooltip note failed a valid bounce | `note`, `name`, `color`, `metermode` and `num` are removed before hashing | `src/core/ControlBounceSupport.cpp:198-219`; E11; case `stripMetadataAndPositionAreNotAudio` |
| An independent VCA group's gain failed a valid bounce | Only groups with a member on the path (and their ancestors) are kept | `src/core/ControlBounceSupport.cpp:289-336`; E12; case `anIndependentVcaGroupIsNotADependency` |
| Swapping a downstream receiver changed the hash through its position | Every route reference is rewritten to stable channel ids, and `num` is dropped | `src/core/ControlBounceSupport.cpp:171-219`; E13; case `stripMetadataAndPositionAreNotAudio` |
| A receiver reachable only by a switched-off send failed a valid bounce | The audio walk skips `!send->enabled()` and the latency walk skips switched-off sends, feedback edges and deferred sidechains, exactly as `resolveLatency` does | `src/core/ControlBounceSupport.cpp:221-236`, `:241-262`; E9; case `aSwitchedOffSendIsNotADependency` |

## The fix

* `include/ControlBounceSupport.h:70-92` - `RenderMixerState` (the stable ids of the channels the audio runs
  through, and one fingerprint) plus `captureRenderMixer()` / `renderMixerChanged()`.
* `src/core/ControlBounceSupport.cpp:160-404`:
  * `channelIdsByIndex()` / `indexOfChannelId()` (160, 171) map positions to stable ids;
  * `stableIdReferences()` (179) and `normalizeChannel()` (198) rewrite `<send>`, `<sidechain-send>` and
    `<bus sources>` to ids and drop the label/position attributes;
  * `addAudioChannels()` (221) walks the path forward over enabled sends from the master, each track's own
    channel and its routed output buses (384-392);
  * `addLatencyChannels()` (241) and `latencyText()` (264) add the inbound alignment dependencies;
  * `collectPathVcaGroups()`, `addParentVcaGroups()` and `normalizeKeptVcaGroups()` keep only the groups the path hears (round 3: the former `keepPathVcaGroups`, split);
  * `mixerState()` (340) takes ONE `Mixer::saveSettings()` pass - the product's own serialisation, so it cannot
    drift from what the render reads - normalises it, and hashes it with the alignment lines, sorted by stable
    id so a strip's position cannot reorder them.
* `src/core/ControlCommandsRenderBounce.cpp:82` (context), `:184-188` (check) and `:486` (capture), unchanged
  from round 1: the refusal sits between the track checks and the tempo check, one message, no new journal step,
  no new command.

Both entry points (`render.queue_bounce` and `render.queue_add`'s output-only bounce) go through
`queueBounceImpl()` → `prepareBounceJob()`, so all five operations validate the same way.

## Commands and exit codes (this session, unpiped; logs in `new-p14-49.r2/logs`)

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target ControlBounceSupportTest -j4` | 0 | `build-1.log` |
| 2 | `ctest -R "^ControlBounceSupportTest$" --output-on-failure` (first draft of the new cases) | 8 | `test-1-first.log` |
| 3 | `cmake --build build --target ControlBounceSupportTest -j4` | 0 | `build-3.log` |
| 4 | `ctest -R "^ControlBounceSupportTest$" --output-on-failure` | 8 | `test-2.log` |
| 5 | `cmake --build build --target ControlBounceSupportTest -j4` (after `ENABLE_EXPORTS ON`) | 0 | `build-4.log` |
| 6 | `ctest -R "^ControlBounceSupportTest$" --output-on-failure` | 0 | `test-3.log` |
| 7 | `cmake --build build --target ControlBounceSupportTest BounceMixerDependencyTest -j4` | 2, then 0 for the single target | `build-5.log`, `build-6.log` |
| 8 | `ctest -R "ControlBounceSupportTest\|BounceMixerDependencyTest"` | 0 | `test-5.log` |
| 9 | `git diff 21c2f3ee2e -- include/ControlBounceSupport.h src/core/ControlBounceSupport.cpp src/core/ControlCommandsRenderBounce.cpp > logs/fix.patch` | 0 | 365 lines |
| 10 | `git apply -R logs/fix.patch` | 0 | product change removed |
| 11 | `cmake --build build --target ControlBounceSupportTest -j4` | 0 | `build-7-without-fix.log` |
| 12 | `ctest -R "^ControlBounceSupportTest$"` - **must fail** | **8** | `test-6-red-without-fix.log` |
| 13 | `cmake --build build --target BounceMixerDependencyTest -j4` (without the product change) | **2** | `build-8-dependency-set-without-fix.log` |
| 14 | `git apply logs/fix.patch` | 0 | product change restored |
| 15 | `cmake --build build --target zene ControlBounceSupportTest BounceMixerDependencyTest -j4` | 0 | `build-9-with-fix.log` |
| 16 | `ctest -R "ControlBounceSupportTest\|BounceMixerDependencyTest"` - **must pass** | **0** | `test-7-green-with-fix.log` |
| 17 | negative control: the path's output-bus walk, the inbound-alignment walk and the metadata stripping disabled by hand | build 0, test **4** | `build-13-negative-control.log`, `test-11-negative-control.log` |
| 18 | restored the file from `logs/negative-control-original.cpp`, rebuilt, `ctest -R "ControlBounceSupportTest\|BounceMixerDependencyTest\|ControlPluginBusesTest"` | 0 / 0 | `build-14-restored.log`, `test-12-restored.log` |
| 19 | `cmake --build build --target zene BounceInPlaceTest ControlBounceRenderTest ControlRenderJobTest BatchFreezeTest MixerBusFreezeTest MixerStripTest RenderJobQueueTest MixerToolsTest -j4` | 0 | `build-15-family.log` |
| 20 | `ctest -R` the twelve-test bounce/render/mixer family | 0 | `test-13-family.log` |
| 21 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |
| 22 | `bash tests/fork-sources-gate.sh` (after the `upstream-modifications.txt` entry) | 0 | `gate-fork-sources.log` |

Run 13 is expected: the dependency-set cases pin the API this cluster adds, so without the product change that
binary does not compile (`error: 'RenderMixerState' in namespace 'lmms::control' does not name a type`). Run 12
is the finding's own regression and is the red/green proof in the proof manifest.

Run 17 is the control that shows the dependency-set cases are load-bearing rather than tautological: with the
output-bus walk, the inbound-alignment walk and the metadata stripping removed (the round-1 shape), four of the
five cases fail - `aRoutedOutputBusIsOnTheRenderPath`, `anIncomingSenderIsDependencyForLatencyOnly`,
`aSwitchedOffSendIsNotADependency` and `stripMetadataAndPositionAreNotAudio` - and they pass again once the file
is restored.

Gate table (`gates-1.log`, unpiped EXIT 0):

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

| Case | Kind | Result |
|---|---|---|
| `aRoutedEffectEditDuringRangeBounceRefusesStaleAudio` (`ControlBounceSupportTest.cpp:299`) - the finding's path: queued range bounce, `plugin.load` effect on the routed channel, release, `failed`, no output file, no new track | agent path, child render | fails without the product change (`EXIT 8`), passes with it (`EXIT 0`) |
| `anUnrelatedChannelEditDuringBounceStillLands` (`:330`) - a disconnected channel's fader and the routed strip's tooltip edited mid-render | agent path, positive | passes with and without (the guard that the check is not over-broad) |
| `aRoutedOutputBusIsOnTheRenderPath` (`BounceMixerDependencyTest.cpp:136`) | dependency set | fails under the negative control, passes with the fix |
| `anIncomingSenderIsDependencyForLatencyOnly` (`:158`) | dependency set | fails under the negative control, passes with the fix |
| `aSwitchedOffSendIsNotADependency` (`:178`) | dependency set | fails under the negative control, passes with the fix |
| `stripMetadataAndPositionAreNotAudio` (`:202`) | dependency set | fails under the negative control, passes with the fix |
| `anIndependentVcaGroupIsNotADependency` (`:227`) | dependency set | passes; fails if every group's gain is hashed (the round-1 shape is covered by the review item, not by the control run) |
| Normal path of the whole family: `BounceInPlaceTest`, `ControlBounceRenderTest`, `ControlRenderJobTest`, `BatchFreezeTest`, `MixerBusFreezeTest`, `MixerStripTest`, `RenderJobQueueTest`, `MixerToolsTest`, `ControlPluginBusesTest`, `ControlCommandsSnapshot` | regression | all pass (`test-13-family.log`) |
| Exhaustion | the walks are bounded by `numChannels()`, a visited set cuts a feedback loop and a group-nesting cycle; the fingerprint is one mixer serialisation per capture and per validation | by construction; the capacity case in `ControlRenderJobTest` passes |
| Audio thread | nothing per period changed; capture in the control command, validation on the UI thread (E8) | by inspection of the diff and E8 |
| Platforms | `QDomDocument`, `QCryptographicHash`, `QSet`, `QMap` only; no `#ifdef` added. The two fixture modules are built for every platform by `BUILD_PLUGIN`, and `ENABLE_EXPORTS` is the same wiring `ControlPluginBusesTest` already needs | builds here (Linux, GCC 16) |

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R logs/fix.patch` (EXIT 0) → `cmake --build … ControlBounceSupportTest` (EXIT 0) →
  `ctest -R "^ControlBounceSupportTest$"` **EXIT 8** with `Actual "done"` / `Expected "failed"`
  (`test-6-red-without-fix.log`). Restored: `git apply logs/fix.patch` (EXIT 0) → rebuild (EXIT 0) → same ctest
  command **EXIT 0** (`test-7-green-with-fix.log`), and again after the negative control was reverted
  (`test-12-restored.log`, EXIT 0).
* **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values).**
  The seam is `ZENE_FAKE_RENDER_RELEASE_PATH`: the child signals its pid, then blocks until the test creates the
  release file, and the test creates it only after `plugin.load` returned. Nothing in the case depends on how
  long the parent took; there is no sleep in the test (the child's 5 ms poll is on the render side, bounded at
  30 s, and its expiry is a hard error, never a silent pass). The assertions are on the job's state, its error
  text, the track count and the destination file - no ordinals, no measured durations.
* **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** Cause: `targetStillMatches()` never looked at the mixer (E1-E5). Callers: `render.queue_bounce`
  (`ControlCommandsRenderBounce.cpp:544`) and `render.queue_add` (`:549`) both enter `queueBounceImpl()` →
  `prepareBounceJob()`. Siblings checked: `BatchFreeze` keeps its own check (`src/core/BatchFreeze.cpp:88-96`)
  and has the same gap - see Other findings, it is a separate subsystem and not a caller of what I changed;
  `ControlCommandsTrackFlatten.cpp`, `ControlCommandsBounceLand.cpp` and `ControlCommandsFreeze.cpp` only call
  the shared helpers, whose existing signatures are unchanged; every target that includes the header was
  rebuilt (`build-2.log` lists `ControlCommandsRangeBounce.cpp`, `ControlCommandsBounceLand.cpp`,
  `ControlCommandsFreeze.cpp`, `ControlCommandsBusFreeze.cpp`, `ControlCommandsRenderBounce.cpp`,
  `ControlCommandsTrackFlatten.cpp`, `ControlCommandsFreezeBatch.cpp`, `ControlCommandsSubprojects.cpp`) and the
  family above passes.
* **No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it.** The load and save paths are untouched: the fix only
  *reads* the mixer through the product's own `Mixer::saveSettings()`, and its `ProjectIds::observe()` calls are
  no-ops for ids that are already live (a bounce already serialises the project before queueing). The new
  refusal is limited to the channels the audio runs through, found by stable id, with label/position state
  normalised away; `anUnrelatedChannelEditDuringBounceStillLands`, `stripMetadataAndPositionAreNotAudio`,
  `anIncomingSenderIsDependencyForLatencyOnly`, `aSwitchedOffSendIsNotADependency` and
  `anIndependentVcaGroupIsNotADependency` are the cases that pin it. `ControlRenderJobTest`'s
  save-during-render case still gets its install-path refusal, unchanged.
* **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** Not applicable: the verdict is FIXED (REAL), with E1-E7.
* **Sibling commands in the command files you changed - confirm each is consistent with your fix (or say why it
  is not affected).** The only command file this cluster changes is
  `src/core/ControlCommandsRenderBounce.cpp`, which registers `render.queue_bounce` (reached by
  `render.queue_add`'s output-only bounce too). Both now refuse with
  `a mixer channel the render runs through changed while the render was running; no edit was applied` and leave
  the destination and the session untouched - the same contract on either path. The `app.*` and `arrangement.*`
  commands named by the check come from other files in this branch's diff, none of which this commit touches
  (`git show --stat` names the product files, the two test files, the three registration files and this report);
  they are not affected. `mixer.set_strip`, `mixer.set_volume`, `mixer.send_enable`, `mixer.route_to` and
  `plugin.load` are only *used* by the tests, not changed.
* **Undo.** Unchanged: the refusal returns before `installPreparedOutput()` and before the journal edit opens
  (`RenderQueueBounce.cpp:255-262`), so a refused job adds no undo step; the tests' own edits are the user's
  single steps.
* **Control commands.** None added; `ControlCommandsSnapshot` passes (`test-13-family.log`).
* **Registration.** New file `tests/src/core/BounceMixerDependencyTest.cpp` is in `tests/fork-sources.txt`,
  `tests/all-sources.txt` and `tests/CMakeLists.txt` (all three end with a newline); the inherited
  `tests/CMakeLists.txt` change has a reason in `tests/upstream-modifications.txt`, and the fork-sources gate
  passes (`gate-fork-sources.log`).
* **Gate 7 headroom.** `src/core/ControlCommandsRenderBounce.cpp` 485 code lines (limit 500),
  `src/core/ControlBounceSupport.cpp` 313, `include/ControlBounceSupport.h` 34,
  `tests/src/core/ControlBounceSupportTest.cpp` 270, `tests/src/core/BounceMixerDependencyTest.cpp` 165.
* **Not verified.** Local TSan does not run on this box, so the threading claim rests on E8 and the diff. The
  fingerprint is taken with the same code a project save uses; I did not exercise a third-party effect that
  writes volatile state into its saved element - if one existed, a bounce of it would refuse rather than land
  stale audio (the conservative direction). `anIndependentVcaGroupIsNotADependency` is the one dependency-set
  case the negative control does not flip (the control kept the group walk intact); its failure mode is covered
  by the review item that named it, not by a run of mine.

## Other findings

* `src/core/BatchFreeze.cpp:88-96` (its own `trackFingerprint()` at `:195-200`) has the same gap for
  `freeze.tracks`: it compares the targets' XML and the tempo, but not the mixer channels those renders run
  through. Not fixed here - a second async subsystem, outside this finding's scope.
* The fingerprint keeps the mixer's `<hardwareio>`/`<surround>` global sections whole. They are audio, so this
  is right, but a channel-position reference inside a future hardware-I/O field would need the same id rewrite
  `normalizeChannel()` does for sends.
* A change to an *instrument's* own reported latency (`Instrument::reportLatency`) is runtime state and is in
  neither a track's XML nor the mixer document, so a plug-in that changes it mid-render is not detected.

## Round 3: the fingerprint no longer depends on strip order

Review findings: (1) swapping two render-path strips changed the serialized channel order and so the fingerprint,
with routing and audio state unchanged (`Mixer::moveChannelRight` swaps `m_mixerChannels`, `Mixer.cpp:1591`;
`Mixer::saveSettings` writes them in position order, `:2689`); bus `sources` and VCA members had the same problem;
(2) `keepPathVcaGroups` was a new function at CCN 14.

Change, all in `src/core/ControlBounceSupport.cpp`:
* `takeKeyedElements()` takes every `<mixerchannel>` / `<vcagroup>` out of the snapshot root, normalizes the kept
  ones and serializes each on its own into a `QMap` keyed by stable channel id / group id (`normalizePathChannels()`,
  `normalizeKeptVcaGroups()`). `mixerState()` hashes the remaining root, then the channels by id, then the groups by
  id, then the already id-keyed latency lines - a fixed order.
* `stableIdReferences()` now sorts the ids numerically (bus `sources`, VCA `<member channel>`);
  `sortRouteChildren()` sorts a channel's `<send>` / `<sidechain-send>` children by (tag, receiver id, text);
  `normalizeVcaGroup()` sorts a group's `<member>` elements by id.
* `keepPathVcaGroups` (CCN 14) is split into `collectPathVcaGroups()`, `addParentVcaGroups()` and
  `normalizeKeptVcaGroups()`; no check was removed or relaxed (`feature_check.py` complexity: no new item).
* New case `swappingTwoPathStripsDoesNotRefuseTheBounce` (`tests/src/core/BounceMixerDependencyTest.cpp`): the
  track's channel sends to buses A (a bus) and B, both members of one VCA group; A and B trade places via
  `moveChannelRight`; the bounce must not be refused, and a fader change on a path strip afterwards still is.
  Swapping the *target track's own* channel is still refused by the track fingerprint (its `mixch` slot number
  changes); that is pre-existing behaviour and unchanged.

Round 3 commands (unpiped; logs in `new-p14-49.r3/logs`), all run by the delegated assistant and re-checked by me
against the log files:

| # | Command | EXIT | Log |
|---|---|---|---|
| R1 | `git diff -- src/core/ControlBounceSupport.cpp > fix.patch; git apply -R fix.patch` (round-3 product change reversed) | 0 / 0 | `fix.patch` |
| R2 | `cmake --build build --target BounceMixerDependencyTest -j4` | 0 | `build-r3-red.log` |
| R3 | `ctest -R BounceMixerDependencyTest --output-on-failure` - **fails**: `swappingTwoPathStripsDoesNotRefuseTheBounce`, `renderMixerChanged(captured).isEmpty()` returned FALSE (line 265); the other 7 pass | **8** | `test-r3-red.log` |
| R4 | `git apply fix.patch`; `cmake --build build --target BounceMixerDependencyTest ControlBounceSupportTest -j4` | 0 / 0 | `build-r3-green.log` |
| R5 | `ctest -R "BounceMixerDependency\|ControlBounceSupport"` - both pass | **0** | `test-r3-green.log` |
| R6 | `python3 feature_check.py <worktree>` (all PASS, complexity: no new item) | 0 | `gates-r3-1.log` |
| R7 | whole product change reversed: `git diff 21c2f3ee2e HEAD -- include/ControlBounceSupport.h src/core/ControlBounceSupport.cpp src/core/ControlCommandsRenderBounce.cpp > fix-whole.patch` (449 lines); `git apply -R`; `cmake --build build --target ControlBounceSupportTest -j4` | 0 / 0 / 0 | `fix-whole.patch`, `build-r3-whole-red.log` |
| R8 | `ctest -R "^ControlBounceSupportTest$" --output-on-failure` - **fails**: `aRoutedEffectEditDuringRangeBounceRefusesStaleAudio` `Actual "done"` / `Expected "failed"` (line 321) | **8** | `test-r3-whole-red.log` |
| R9 | `git apply fix-whole.patch` (`git status --short` empty); `cmake --build build --target zene ControlBounceSupportTest BounceMixerDependencyTest -j4` | 0 / 0 | `build-r3-whole-green.log` |
| R10 | `ctest -R "ControlBounceSupportTest\|BounceMixerDependencyTest"` - both pass | **0** | `test-r3-whole-green.log` |

R3 is the red/green for the round-3 case (the build compiles because the test uses only `captureRenderMixer` /
`renderMixerChanged`, which exist at HEAD~1). R8 is the finding's own range-bounce regression with the whole
product change reversed. The negative-control run and earlier logs in the sections above are from round 2.

Round-3 self-check: the audio thread is untouched (capture and validation are on the control / UI thread, E8);
no command was added; the registration files are unchanged this round (no new file); not verified here: the
`sources` list ordering is covered by sorting, but `swappingTwoPathStripsDoesNotRefuseTheBounce` only builds a
one-source bus, so the numeric sort of a multi-source list is by construction, not by a run.

Delegation: Haiku ran the red/green build-and-test sequences (R1-R5, R7-R10) and reported exit codes and failing
test names; I checked the logs and the working tree myself. The design, the code, the test and this report are mine.
