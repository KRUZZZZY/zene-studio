FIXED
Verdict: IMPLEMENTED (FIXED is this finding's verdict; the completion check reads Q050-* units as features and wants this word and a feature record, docs/050-features/Q050-359-forward.md)

# Q050-359-forward: a refused instrument load keeps the current instrument, and an accepted one keeps its own stream

## Verdict: REAL (and not on this branch yet)

`InstrumentTrack::loadInstrument` on this branch (base `8e48d6bd35`) still destroyed the track's instrument first and
instantiated the requested module afterwards (old `src/tracks/InstrumentTrack.cpp:1490-1506`: `silenceAllNotes(true)`,
`destroyInstrument()`, then `Instrument::instantiate`). `git merge-base --is-ancestor 2e56348fb6 HEAD` exits 1: the first
Q050-359 fix is not an ancestor of this branch, so the forward fix is written here directly on the old order, with the lesson
of that first attempt built in.

## What was wrong with the first attempt (reproduced, not assumed)

A hosted instrument registers its `InstrumentPlayHandle` in its constructor and sweeps *every* instrument handle of its track in
its destructor (`plugins/Vst3Instrument/Vst3Instrument.cpp:164,191`, `plugins/ClapInstrument/ClapInstrument.cpp:179,206`,
`plugins/Sf2Player/Sf2Player.cpp:261,269`, `plugins/ZynAddSubFx/ZynAddSubFx.cpp:141,156`, `plugins/Vestige/Vestige.cpp:162,185`).
So "build the candidate first" means the OLD instrument's teardown (`silenceAllNotes(true)` and the old destructor) removes the
CANDIDATE's stream. Reproduced by mutation (log `mutation-test.log`, run on the fix before its last small contract change; the
retention code is unchanged since): with the candidate's stream not retained, `InstrumentLatencyPdcTest` dies with
`SIGSEGV ... accessing address 0x178` after `clapInstrumentLatencyAlignsTheOtherTracks: 'm_base >= 0' returned FALSE (the
reference instrument rendered no sound)`, and `InstrumentLoadRefusalTest::anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown`
fails. That is exactly the finding.

## The fix (control thread; one relaxed atomic load on the audio thread; no allocation, no lock)

* `include/InstrumentTrack.h`, `src/tracks/InstrumentTrack.cpp` - `loadInstrument` is now `trialInstrument` (build and judge the
  candidate with the LIVE instrument still playing) then `adoptInstrument` (swap; only the old instrument's handles are removed)
  or `refuseLoad`. A request is refused when `Instrument::instantiate` answered with a `DummyInstrument` (module missing, Carla
  host with no runtime) or the candidate's `unavailableReason()` is set (VST/VST3 binary missing). A refusal leaves the
  instrument, its state, the track's name, `m_preservedInstrument`, its stream and its latency alone and ANSWERS THAT UNCHANGED
  INSTRUMENT. An empty request still asks for the placeholder and gets it (the pattern-store path); a track with no instrument
  gets the placeholder and it is the answer, as before.
* `retainStreamOf` / `retainsStreamOf` / `suspendsStreamOf` (`include/InstrumentTrack.h`) - an RAII `StreamRetention` names the
  instrument whose play handles must survive the step: the LIVE one while the candidate is built or thrown away, the CANDIDATE
  while the old one is torn down.
* `src/core/InstrumentPlayHandle.cpp` - `isFromTrack` (only used by `AudioEngine::removePlayHandlesOfTypes`, AudioEngine.cpp
  1917/1950/1974) skips the retained instrument's handle (compared by address, never dereferenced); `play` stays silent while
  the track retains ANOTHER instrument's stream, so the candidate's and the live instrument's streams never process the track's
  effect chain concurrently during the trial.
* `include/Instrument.h`, `src/core/Instrument.cpp` - an instrument records what it reported (`lastReportedLatencyFrames`) and
  writes the track's source latency only while it is the track's instrument or the track has none (`drivesTrackLatency`), so a
  candidate cannot move the live instrument's latency and a refused candidate's destructor cannot zero it; the swap publishes the
  adopted instrument's value after the old destructor zeroed the track's (`InstrumentTrack::adoptInstrument`, `setInstrumentForTest`).
* Callers (every one of the 18 `loadInstrument(` call sites was read). Why the answer is never null: the file browser
  (`src/gui/FileBrowser.cpp:1023`), the instrument window (`src/gui/instrument/InstrumentTrackWindow.cpp:606`), the arranger drop
  (`src/gui/editors/TrackContainerView.cpp:79,615`) dereference the answer and load a file into it, so a null would crash them. The
  control-surface callers tell a refusal by the descriptor name (`ControlCommandsPlugin.cpp:230-232`, `InstrumentLayers.cpp:224-225`)
  or by `nodeName` (`ControlCommandsAudioSlice.cpp:229`); the rest run on fresh tracks (placeholder, as before) or ignore the result.
  No file under `src/gui` changed. (An earlier commit on this branch, `a85bf4fd73`, answered `nullptr` and null-guarded those three
  GUI files; `c1dab1c14a` replaced that with this contract so that no GUI entry point changes.)
* No control command added (ControlCommandsSnapshot untouched). `loadInstrument` records no undo step, before or after.

## Regression test

`tests/src/tracks/InstrumentLoadRefusalTest.cpp` (registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`,
`tests/all-sources.txt`). The old instrument is a hosted-shaped fixture (latency, stream, sweeping destructor); the candidate is
the build's own `lb302` or a module nobody ships. No clock, sleep or race: it renders periods synchronously with
`AudioEngine::renderNextPeriod()`. It uses only API that exists on the base (`loadInstrument`, `setInstrumentForTest`, `playHandles`,
`sourceLatencyFrames`), so the reversed tree builds it and it fails on behaviour.

| test function | pins | RED (fix reversed) | GREEN |
| --- | --- | --- | --- |
| aRefusedLoadKeepsTheInstrumentAndItsName | a refusal answers the kept instrument, name kept | FAIL `isHosted(answered)` | PASS |
| aRefusedLoadLeavesTheLiveStreamAndLatency | live stream and 128-frame latency kept | FAIL `isHosted(track.loadInstrument(kRefused))` | PASS |
| aRefusedFirstLoadStillAnswersAPlaceholder | no-instrument track: placeholder, as before | PASS (guard) | PASS |
| anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown | the candidate's stream survives the sweeping old teardown | PASS (old order tears down first) | PASS; FAILS, and `InstrumentLatencyPdcTest` SIGSEGVs, without the retention (mutation) |
| anEmptyRequestStillClearsTheInstrument | an empty request still installs the placeholder | PASS (guard) | PASS |

## Commands (copied from the logs in `/home/kruzzzzy/.config/kads/zene/state/runs/Q050-359-forward.r1/logs`)

| step | command | EXIT | evidence |
| --- | --- | --- | --- |
| generate the test target | `cmake --build build --target zene` (red-regen.log; a direct `cmake .` is refused by the bunny-guard) | 0 | target `InstrumentLoadRefusalTest` appears in `cmake --build build --target help` |
| RED, final product diff vs the base | `git diff 8e48d6bd35 -- include/Instrument.h include/InstrumentTrack.h src/core/Instrument.cpp src/core/InstrumentPlayHandle.cpp src/tracks/InstrumentTrack.cpp > fix.patch` (297 lines); `git apply -R fix.patch` (REVERSE_EXIT=0); `cmake --build build --target zene InstrumentLoadRefusalTest <22 family targets> -j4` (4bf-red-build.log); `cd build/tests && ctest -R "^InstrumentLoadRefusalTest$" --output-on-failure` (4bf-red-test.log) | reverse 0, build 0, **test 8** | `FAIL! aRefusedLoadKeepsTheInstrumentAndItsName 'isHosted(answered)' returned FALSE`, `FAIL! aRefusedLoadLeavesTheLiveStreamAndLatency 'isHosted(track.loadInstrument(kRefused))' returned FALSE`; `Totals: 5 passed, 2 failed` |
| restore | `git apply fix.patch` (APPLY_EXIT=0, `git status --short` empty); same build command (4bf-green-build.log); same `ctest -R "^InstrumentLoadRefusalTest$"` (4bf-green-test.log) | apply 0, build 0, **test 0** | `1/1 Test #819: InstrumentLoadRefusalTest Passed` |
| family, fix restored | `ctest -R "^(<24 tests>)$" --output-on-failure -j2` (4bf-family-test.log) | 8 | 22 of 24 pass, among them `InstrumentLatencyPdcTest` (#238), `InstrumentTrackRenderPathTest` (#696), `HybridTrackInstrumentRoleTest`, `ArrangingSpacerReferenceTest`, `OpulenZLifetimeTest`, `Vst3InstrumentIntegrationTest`, `ScriptBindingsTest`, `InstrumentLayersCommandsTest`, `DrumRackPadsTest`, `NotePlaybackTest`; the two failing are below |
| mutation (earlier fix state, retention code unchanged) | `StreamRetention keepCandidate(*this, candidate)` -> `nullptr`, build, `ctest -R "^(InstrumentLoadRefusalTest\|InstrumentLatencyPdcTest)$"`, then restored (mutation.sh; `RESTORED_IDENTICAL` = `cmp` of the product diff with fix.patch) | build 0, **test 8** | `InstrumentLatencyPdcTest (SEGFAULT)`, `anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown` FAIL |
| earlier RED/GREEN pair on the nullptr contract (superseded by the rows above) | `4b-red-test.log` (EXIT 8), `4b-green-test.log` (EXIT 0) | 8 / 0 | same two refusal tests failed/passed |

### The two failing family tests are not caused by this change

`ArrangingCatchUpTest::newDocumentsCarryTheirTypesTemplate` ("the mastering template could not be written to
/home/kruzzzzy/.cache/ArrangingCatchUpTest/...") and four `PluginPortsMigrationTest` functions (`malletsVoiceLimit*`,
`slice8PluginsAreLiveAndExact`: malletsstk rendered silence; `nonRealtimeLadspaEffectsAreInvalid`: SWH Decimator fixture not
loaded) fail identically with the whole product change reversed and rebuilt (`4b-baseline-family.log`, ctest EXIT 8, the same five
FAIL lines) and with it applied (`4bf-family-test.log`). They are environment failures on this box (cache directory, missing
STK/SWH data), not regressions. `InstrumentTrackRenderPathTest` failed (7 slots) in my first family run because it relies on a
refused FIRST load answering a placeholder; that contract is kept and it passes (`4bf-family-test.log`). No existing test was edited.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, unpiped; see the end of this report for the
final run (`gates-3.log`). The first run (`gates-1.log`, EXIT=1) failed only because the new test file and this report were not
yet tracked.

## Self-check

1. **Each new test FAILS with the product change reverted, then PASSES restored.** Reversed (`git apply -R fix.patch`, rebuilt):
   `ctest -R "^InstrumentLoadRefusalTest$"` EXIT=8, two FAIL lines (`4bf-red-test.log`). Restored (`git apply fix.patch`, rebuilt):
   EXIT=0 (`4bf-green-test.log`). The three other slots are guards that pass in both states and say so in the table.
2. **Every acceptance criterion has a test I ran.** Refusal keeps instrument and name: `aRefusedLoadKeepsTheInstrumentAndItsName`
   (red 8 / green 0). Refusal keeps stream and latency: `aRefusedLoadLeavesTheLiveStreamAndLatency` (red 8 / green 0). Accepted load
   keeps its own stream: `anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown` and `InstrumentLatencyPdcTest` (green 0; mutation: fail
   and SIGSEGV). First-load placeholder and empty request: two guard slots (green 0).
3. **Undo and commands.** No command added or changed, and `loadInstrument` records no journal step before or after (it is the engine
   operation under `plugin.load`, whose own step is unchanged). Nothing here has a reversibility class to declare.
4. **Audio thread.** The only audio-path function touched is `InstrumentPlayHandle::play` (src/core/InstrumentPlayHandle.cpp): it gains
   `instrumentTrack->suspendsStreamOf(m_instrument)`, one relaxed atomic load and a compare, then returns early. No allocation, free,
   lock, wait, I/O or signal. `isFromTrack`, `retainStreamOf`, `trialInstrument`, `adoptInstrument`, `Instrument::reportLatency` and
   `~Instrument` run on the control/GUI thread (the latency stores are atomics the audio thread only reads, as before). Local TSan does
   not run on this box; the argument is: the retention pointer has one writer (the control thread), the audio thread only reads it
   relaxed and only compares it, so a stale read lets one more period of the old stream play or silences the candidate one period early.
5. **Old projects and saved data.** Untouched: project load/preset load (`loadTrackSpecificSettings`, `replaceInstrument`) call
   `Instrument::instantiate` directly and never `loadInstrument`; no format, XML attribute or default changed, so there is nothing new to
   round-trip. `HybridTrackInstrumentRoleTest`, `ScriptBindingsTest`, `InstrumentLayersCommandsTest`, `ControlPluginBusesTest`,
   `SessionTuningTest` pass (4bf-family-test.log).
6. **Edge cases walked.** Refused with a live instrument; refused first load; empty request; accepted replacement over a hosted
   instrument whose destructor sweeps the track's streams (the finding's case); a refused candidate that is a real plug-in (its
   destructor sweep is held off by the live instrument's retention, any leftover stream is removed); latency of the live instrument
   through a refusal and of the candidate through an adoption; the 18 call sites. Not exercised for lack of a module that declines in
   this build: a real plug-in candidate with `unavailableReason()` set (covered by the same `requestWasMet` branch the Dummy takes, but
   not driven), and the GUI file-drop paths (no GUI file changed).
7. **GUI test.** Not applicable: no file under `src/gui` or any `*View|Dialog|Widget|Editor|Gui` plug-in file changed (the commit
   `a85bf4fd73` that did was superseded by `c1dab1c14a`). The check reports it as a warning for a Q050-* unit; the user-facing action
   (Replace Instrument) reaches `loadInstrument` through `plugin.load` (`ControlCommandsPlugin.cpp:230`), unchanged.
8. **Portability.** `std::atomic`, `dynamic_cast`, RAII only; no Qt-6-only API, no windows.h, no std::filesystem. The test uses
   `qputenv`, `QTest`, `QString::fromUtf8` (Qt 5.15 has all of them).

## Other findings

* `loadInstrument(piakn.info.name(), ...)` in `FileBrowser.cpp:1023`, `TrackContainerView.cpp:615` and `InstrumentTrackWindow.cpp:606` is
  called with an EMPTY name when no plug-in supports the dropped file's extension; an empty request is honoured (it is what the pattern
  store asks for), so that GUI path still replaces the live instrument with the placeholder. It is the same class of bug but needs a GUI
  change (check `piakn.info.isNull()` first), so it was left out of this unit.
* `ArrangingCatchUpTest` and `PluginPortsMigrationTest` fail on this box with or without this change (see above).
* A candidate built beside the live instrument still shares the track's `InstrumentOutputBuses`/mixer registration with it for the
  duration of the trial; none of the in-tree hosted instruments was observed to misbehave (InstrumentLatencyPdcTest, Vst3InstrumentIntegrationTest).

Delegation: Haiku ran the first RED build/test attempts (it found that the new test target had not been generated, then ran the build
and the RED test); I used four of its five starts on those first runs and did the later long rebuild-and-run loops directly.

## Final gate run

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-3.log 2>&1; echo EXIT=$?` printed `EXIT=0`:
fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS,
complexity PASS (no new item in my files), file-length PASS (no new item in my files); `RESULT: PASS`.
