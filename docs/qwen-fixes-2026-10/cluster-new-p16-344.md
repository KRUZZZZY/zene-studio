FALSE-POSITIVE

# Cluster new-p16-344: a failed automation clip creation can leave an orphan track

The finding points at `src/core/ControlAutomationSupport.cpp:317` (historical line; the same guard is
`src/core/ControlAutomationSupport.cpp:363-368` on this branch). It claims that track creation can succeed
while `createClip` answers null or a non-automation clip, so the refusal would leave the new track behind.

That precondition cannot occur. `control::automationClipForModel` only ever creates a
`Track::Type::Automation` track (`:359`), and `AutomationTrack::createClip()` unconditionally returns
`new AutomationClip(this)` (`src/tracks/AutomationTrack.cpp:59-64`) - it has no failure return, and `new`
throws rather than answering null. So at `:363` `clip == nullptr` is equivalent to `track == nullptr`,
which is the other half of the very same expression (`:359-362`): the refusal is reachable only when
`Engine::getSong()` is null (`include/Engine.h:71-74` returns the `s_song` pointer), and in that case
no track was created, so there is nothing to remove. No product code was changed.

## Evidence (file:line)

| Where | What it shows |
|---|---|
| `src/core/ControlAutomationSupport.cpp:359` | `Track* track = song == nullptr ? nullptr : Track::create(Track::Type::Automation, song);` - the only track creation in the function, and it always asks for `Type::Automation` |
| `src/core/ControlAutomationSupport.cpp:360-362` | `clip = track == nullptr ? nullptr : dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));` - the clip is a function of the track, not an independent failure |
| `src/core/ControlAutomationSupport.cpp:363-368` | the refusal: `ErrorKind::Refused`, "the engine could not create an automation track for this parameter", `return nullptr` |
| `src/tracks/AutomationTrack.cpp:59-64` | `AutomationTrack::createClip` = `auto p = new AutomationClip(this); p->movePosition(pos); return p;` - always a live `AutomationClip`; no null return exists |
| `src/core/Track.cpp:531-572` | `Track::create(Type, TrackContainer*)`: `:546` `case Type::Automation: t = new class AutomationTrack( tc )` - never null for this type; `:556` `default: break;` leaves null only for a type with no class, which `Type::Automation` is not |
| `src/core/Track.cpp:559-569` | a fault while the new track is being finished (the `LMMS_TESTING` probe at `:514` is the only way to raise one) `delete`s the track (its destructor unlinks it) and rethrows, so even that path leaves no half-made row |
| `src/core/TrackContainer.cpp:319-331` | `addTrack` only skips `HiddenAutomation`; it never refuses, and never deletes, a regular `Automation` track - the track the constructor adds stays in the container |
| `src/tracks/TrackFolder.cpp:210-213`, `include/NeutralTrack.h:76-77` | the only `createClip` implementations that answer null are the tracks that hold no clips; `Track::create(Type::Automation)` cannot produce either |
| `include/ControlAutomationSupport.h:130-149` | the intended contract: "The clip that automates `model`, or a fresh one on a new AutomationTrack" - the header documents no failure mode at all |
| `include/Engine.h:71-74` | `Engine::getSong()` returns `s_song`, which is null only before any `Song` exists |

History: `git log -S 'the engine could not create an automation track' --oneline -- src/core/ControlAutomationSupport.cpp`
(EXIT=0) and `git log -S 'dynamic_cast<AutomationClip*>(track->createClip' ...` (EXIT=0) both list only
`dfc3ba13e9` (the commit that introduced the command group) - the guard has never had a different shape, so
this is a false premise, not a fix that landed after the patrol. `git log -S 'new AutomationClip(this)'
--oneline -- src/tracks/AutomationTrack.cpp` (EXIT=0) lists `55d361fb65` (an upstream rename): the
null-less `createClip` is inherited, not local.

## Reproduction attempt

I tried to reach the finding's precondition directly, in a temporary case added to the existing
`tests/src/tracks/AutomationTrackTest.cpp` (`testProbeCreateClipAlwaysAnswersAnAutomationClip`; reverted
afterwards, `git status` is clean). It created an Automation track five times and asserted that each is a
`Track::Type::Automation` track whose `createClip(TimePos(0))` is a non-null `AutomationClip`, then called
`control::automationClipForModel()` on a `FloatModel` and asserted it answers a clip with `created == true`,
`error.ok`, exactly one new track in `song->tracks()`, and that the returned clip lives on that track.
It passed: `test-probe-2.log`, `PASS : AutomationTrackTest::testProbeCreateClipAlwaysAnswersAnAutomationClip()`,
EXIT=0. The case is deliberately not kept: with no product change it passes with and without the
"fix", so it would be a test that proves nothing in a red/green pair.

The other half of the condition - `Engine::getSong() == nullptr` - is reachable only with no `Song` object
at all, where `Track::create` is not called (`:359` chooses `nullptr`), so the refusal is correct there and
there is no track to remove.

## Test matrix

| Path | Behaviour on this branch | Evidence |
|---|---|---|
| normal path | one track + one clip, `created == true`, the clip's track is in `song->tracks()` | probe, `test-probe-2.log`, EXIT=0 |
| normal path, command level | `automation.add_point` creates the track through `automationClipForModel` -> `automationClipForEdit`; its undo removes that track again | `AutomationWriteToEndTest`, `test-family-1.log`, 2/2 EXIT=0 |
| failure (the finding's trigger) | impossible: `AutomationTrack::createClip` has no null/non-automation return (`src/tracks/AutomationTrack.cpp:59-64`); the refusal needs `track == nullptr` | probe, EXIT=0; code above |
| exhaustion (allocation) | `new AutomationClip` / `new AutomationTrack` throw; `Track::create` deletes the track and rethrows (`src/core/Track.cpp:559-569`), so no orphan either | code; no count limit exists on this path (`src/core/TrackContainer.cpp:319-331`, an unbounded vector) |
| reconfiguration | the hidden-global-clip migration (`:369-375` `copyClipState`) is untouched and covered by the existing cases in `AutomationWriteToEndTest` | `test-family-1.log`, EXIT=0 |
| audio thread | nothing here runs on the audio thread; `automationClipForModel` is control-thread only and no product line changed | n/a (no change) |
| platforms | no code change; no new API, no Qt-6-only call, no POSIX path (the probe baseline test is `QTEST_GUILESS_MAIN`) | n/a (no change) |

Prerequisites exist: `tests/src/tracks/AutomationTrackTest.cpp` and `tests/src/core/AutomationWriteToEndTest.cpp`
are registered in `tests/CMakeLists.txt` (`:1781`, `:1043`) and both binaries build in this tree
(`build-family-1.log`, EXIT=0).

## Commands and EXIT codes

All commands ran in the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-344`; logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-344.r1/logs`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| probe build (first attempt) | `cmake --build build --target AutomationTrackTest -j4` | 2 (my probe used `std::vector::contains`; the product code was not involved) | build-probe-1.log |
| probe build | `cmake --build build --target AutomationTrackTest -j4` | 0 | build-probe-2.log / build-probe-2.exit |
| probe run (family) | `ctest -R '^AutomationTrackTest$' --output-on-failure` in `build/tests` | 0 | test-probe-1.log |
| probe run (single case) | `./AutomationTrackTest testProbeCreateClipAlwaysAnswersAnAutomationClip` in `build/tests` | 0 (`PASS`) | test-probe-2.log |
| family build | `cmake --build build --target tripleoscillator AutomationWriteToEndTest -j4` | 0 | build-family-1.log / build-family-1.exit |
| family run | `ctest -R '^(AutomationTrackTest\|AutomationWriteToEndTest)$' --output-on-failure` in `build/tests` | 0 (2/2) | test-family-1.log |
| probe reverted | `git checkout -- tests/src/tracks/AutomationTrackTest.cpp`, then `git status --short` | 0, no output | - |
| rebuild after revert | `cmake --build build --target AutomationTrackTest -j4` | 0 | build-probe-3-reverted.log / .exit |
| run after revert | `ctest -R '^AutomationTrackTest$' --output-on-failure` in `build/tests` | 0 | test-family-2.log |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` (0 changed files) | gates-1.log |

## Other findings

- `src/core/ControlCommandsAutomationLanes.cpp:69-86` (`createLane`) and `:97-111` (`addLane`) dereference
  the results of `Track::create` and `createClip` without checking them; that is safe for the same reason as
  above (an `AutomationTrack`'s `createClip` cannot answer null), but it would crash rather than refuse if
  that invariant ever changed. Not a defect today, so not touched here.
- The refusal message at `src/core/ControlAutomationSupport.cpp:365-366` names a failure ("could not create
  an automation track") that can only be reached with no song at all. Rewording it would be an unrequested
  behaviour change, so it is left as it is.

## Self-check

1. **Regression test fails with the product change reverted, passes with it.** Not applicable: the verdict
   is FALSE-POSITIVE and no product file changed (`feature_check.py`: "0 changed files", `gates-1.log`,
   EXIT=0). The temporary probe that tested the finding's precondition passed and was reverted
   (`test-probe-2.log`, EXIT=0); keeping it would have been a test that passes without any fix.
2. **Deterministic.** The probe used no clock, sleep, thread or random input: five loop iterations, the fixed
   position `TimePos(0)`, one `FloatModel`, and assertions on counts and pointers only. Nothing in the
   product changed, so nothing time-dependent was introduced.
3. **Fix at the cause and complete.** There is no fix. All callers were still walked and are consistent:
   `automationClipForModel` is called only by `automationClipForEdit`
   (`src/core/ControlAutomationSupport.cpp:477`), whose callers are `automation.add_point`
   (`src/core/ControlCommandsAutomationEdit.cpp:86`), `draw_shape` / `transform` / `thin` / `set_curve`
   (`src/core/ControlCommandsAutomationLanes.cpp:119`), `automation.write_to_end` / `move_point` /
   `automation tools` (`src/core/ControlCommandsAutomationTools.cpp:255`) and controller convert
   (`src/core/ControlCommandsControllerConvert.cpp:278`). Every one of them refuses before the clip is
   created (see the comment at `ControlCommandsAutomationLanes.cpp:150-151` and `planNodes` at
   `ControlCommandsControllerConvert.cpp:257-270`, which runs before `writeNodes` calls
   `automationClipForEdit` at `:278`), so no command fails after the track exists.
4. **No collateral damage.** No product, build or test file changed; the probe was reverted and
   `git status --short` prints nothing. Loading, saving and undo are untouched, so old projects load exactly
   as before, and no limit or check was added that could reject another caller.
5. **FALSE-POSITIVE evidence.** `src/tracks/AutomationTrack.cpp:59-64` (createClip cannot answer null or a
   non-automation clip) together with `src/core/Track.cpp:546` (the track is always an `AutomationTrack`)
   and `src/core/ControlAutomationSupport.cpp:359-368` (the refusal needs `track == nullptr`, where nothing
   was created).
6. **Sibling commands.** No command file changed, so no sibling command is affected by this closure.
