FIXED

# Q050-359-forward: a refused instrument load keeps the current instrument, and an accepted one keeps its own stream

## Verdict: REAL (and not on this branch yet)

`InstrumentTrack::loadInstrument` on this branch (base `8e48d6bd35`) still destroyed the track's instrument first and
instantiated the requested module afterwards (`src/tracks/InstrumentTrack.cpp`, old lines 1490-1506: `silenceAllNotes(true)`,
`destroyInstrument()`, then `Instrument::instantiate`). `git merge-base --is-ancestor 2e56348fb6 HEAD` exits 1: the first Q050-359
fix is not an ancestor of this branch, so the forward fix is written here directly on the old order, with the lesson of that
first attempt built in.

## What was wrong with the first attempt (reproduced, not assumed)

A hosted instrument registers its `InstrumentPlayHandle` in its constructor and sweeps *every* instrument handle of its track in
its destructor (`plugins/Vst3Instrument/Vst3Instrument.cpp:164,191`, `plugins/ClapInstrument/ClapInstrument.cpp:179,206`,
`plugins/Sf2Player/Sf2Player.cpp:261,269`, `plugins/ZynAddSubFx/ZynAddSubFx.cpp:141,156`, `plugins/Vestige/Vestige.cpp:162,185`).
So "build the candidate first" means the OLD instrument's teardown (`silenceAllNotes(true)` and the old destructor) removes the
CANDIDATE's stream. Reproduced here by mutation (logs `mutation-test.log`): with the candidate's stream not retained,
`InstrumentLatencyPdcTest` dies with `SIGSEGV ... accessing address 0x178` after
`clapInstrumentLatencyAlignsTheOtherTracks: 'm_base >= 0' returned FALSE (the reference instrument rendered no sound)`, and
`InstrumentLoadRefusalTest::anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown` fails. That is exactly the finding.

## The fix (all control-thread; one relaxed atomic load on the audio thread, no allocation, no lock)

* `include/InstrumentTrack.h`, `src/tracks/InstrumentTrack.cpp` - `loadInstrument` is now `trialInstrument` (build and judge the
  candidate with the LIVE instrument still playing) then `adoptInstrument` (swap) or `refuseLoad`.
  A request is refused when `Instrument::instantiate` answered with a `DummyInstrument` (module missing, Carla host with no
  runtime) or the candidate's `unavailableReason()` is set (VST/VST3 binary missing). A refusal returns `nullptr` and leaves the
  instrument, its state, the track's name, `m_preservedInstrument`, its stream and its latency alone. An empty request still
  asks for the placeholder and gets it (the pattern-store path); a track with no instrument gets the placeholder and it is
  returned, as before.
* `retainStreamOf` / `retainsStreamOf` / `suspendsStreamOf` - an RAII `StreamRetention` names the instrument whose play handles
  must survive the step: the LIVE one while the candidate is built or thrown away, the CANDIDATE while the old one is torn down.
* `src/core/InstrumentPlayHandle.cpp` - `isFromTrack` (only used by `AudioEngine::removePlayHandlesOfTypes`, AudioEngine.cpp
  1917/1950/1974) skips the retained instrument's handle (compared by address, never dereferenced); `play` stays silent while
  the track retains ANOTHER instrument's stream, so the candidate's and the live instrument's streams never process the track's
  effect chain concurrently during the trial.
* `include/Instrument.h`, `src/core/Instrument.cpp` - an instrument records what it reported (`lastReportedLatencyFrames`) and
  writes the track's source latency only while it is the track's instrument or the track has none (`drivesTrackLatency`), so a
  candidate cannot move the live instrument's latency and a refused candidate's destructor cannot zero it; the swap publishes the
  adopted instrument's value after the old destructor zeroed the track's (`InstrumentTrack::adoptInstrument`, and
  `setInstrumentForTest`).
* Callers that dereferenced the result unconditionally now tolerate `nullptr`: `src/gui/FileBrowser.cpp` (file load),
  `src/gui/editors/TrackContainerView.cpp` (`InstrumentLoaderThread::run`, file drop), `src/gui/instrument/InstrumentTrackWindow.cpp`
  (preset-file drop). The control-surface callers already treat `nullptr` as a refusal (`ControlCommandsPlugin.cpp:230`,
  `InstrumentLayers.cpp:224`, `ControlCommandsBrowserMedia.cpp:311`, `ControlCommandsDrumRack.cpp:140`,
  `ControlCommandsAudioSlice.cpp:228`, `PresetPreviewPlayHandle.cpp:144`); the rest ignore the result.
* No control command added (ControlCommandsSnapshot untouched). Undo is untouched: `loadInstrument` records no step.

## Regression test

`tests/src/tracks/InstrumentLoadRefusalTest.cpp` (registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`,
`tests/all-sources.txt`). The old instrument is a hosted-shaped fixture (latency, stream, sweeping destructor); the candidate is
the build's own `lb302` or a module nobody ships. No clock, sleep or race: it renders periods synchronously with
`AudioEngine::renderNextPeriod()`.

| test function | pins | RED (fix reversed) | GREEN |
| --- | --- | --- | --- |
| aRefusedLoadKeepsTheInstrumentAndItsName | refusal returns nullptr, instrument and name kept | FAIL | PASS |
| aRefusedLoadLeavesTheLiveStreamAndLatency | live stream and 128-frame latency kept | FAIL | PASS |
| aRefusedFirstLoadStillAnswersAPlaceholder | no-instrument track: placeholder, as before | PASS (guard) | PASS |
| anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown | candidate's stream survives the sweeping old teardown | PASS (old order) | PASS; FAILS and `InstrumentLatencyPdcTest` SIGSEGVs without the retention (mutation) |
| anEmptyRequestStillClearsTheInstrument | empty request still installs the placeholder | PASS (guard) | PASS |

## Commands (copied from the logs in `/home/kruzzzzy/.config/kads/zene/state/runs/Q050-359-forward.r1/logs`)

| step | command | EXIT | evidence |
| --- | --- | --- | --- |
| RED, first run (test not final: fixture bug fixed after) | `cmake --build build --target InstrumentLoadRefusalTest lb302 -j4` then `ctest -R InstrumentLoadRefusalTest` (red-build.log, red-test.log) | 0 / 8 | fixture precondition failed (setInstrumentForTest sweeps the fixture's own stream); fixed in the test |
| RED, test as committed against the unfixed product | `git diff -- <8 product files> > fix.patch && git apply -R fix.patch`; `cmake --build build --target zene InstrumentLoadRefusalTest PluginPortsMigrationTest ArrangingCatchUpTest InstrumentLatencyPdcTest -j4`; `ctest -R ^InstrumentLoadRefusalTest$` (4b-red-build.log, 4b-red-test.log) | reverse 0, build 0, **test 8** | `FAIL! aRefusedLoadKeepsTheInstrumentAndItsName 'track.loadInstrument(kRefused) == nullptr' returned FALSE`, `FAIL! aRefusedLoadLeavesTheLiveStreamAndLatency` same; `Totals: 5 passed, 2 failed` |
| restore | `git apply fix.patch`; `cmake --build build --target zene InstrumentLoadRefusalTest InstrumentLatencyPdcTest InstrumentTrackRenderPathTest -j4`; `ctest -R "^(InstrumentLoadRefusalTest\|InstrumentLatencyPdcTest\|InstrumentTrackRenderPathTest)$"` (4b-green-*.log) | apply 0, build 0, **test 0** | 3/3 Passed |
| mutation: candidate stream not retained | `sed` the `StreamRetention keepCandidate(*this, candidate)` to `nullptr`, build, `ctest -R "^(InstrumentLoadRefusalTest\|InstrumentLatencyPdcTest)$"`, then restored (mutation-*.log; `RESTORED_IDENTICAL` = `cmp` of the product diff with fix.patch) | build 0, **test 8** | `InstrumentLatencyPdcTest (SEGFAULT)`, `anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown` FAIL |
| final GREEN, fix restored | `cmake --build build --target zene InstrumentLoadRefusalTest <22 family targets> -j4` (final-build.log); `ctest -R "^InstrumentLoadRefusalTest$"` (final-green-test.log) | build 0, **test 0** | Passed |
| family | `ctest -R "^(<24 tests>)$" -j2` (final-family-test.log) | 8 | 22 of 24 pass, including `InstrumentLatencyPdcTest`, `InstrumentTrackRenderPathTest`, `HybridTrackInstrumentRoleTest`, `ArrangingSpacerReferenceTest`, `OpulenZLifetimeTest`, `Vst3InstrumentIntegrationTest`, `ScriptBindingsTest`; the two failing are below |

### The two failing family tests are not caused by this change

`ArrangingCatchUpTest::newDocumentsCarryTheirTypesTemplate` ("the mastering template could not be written to
/home/kruzzzzy/.cache/ArrangingCatchUpTest/...") and four `PluginPortsMigrationTest` functions (`malletsVoiceLimit*`,
`slice8PluginsAreLiveAndExact`: malletsstk rendered silence; `nonRealtimeLadspaEffectsAreInvalid`: SWH Decimator fixture not
loaded) fail identically with the whole product change reversed and rebuilt (`4b-baseline-family.log`, ctest EXIT 8, the same
five FAIL lines). They are environment failures on this box (read-only cache directory, missing STK/SWH data), not regressions.
`InstrumentTrackRenderPathTest` failed (7 slots) in my first family run because it relies on a refused FIRST load answering the
placeholder; the contract above keeps that, and it passes (`final-family-test.log`). No existing test was edited.

## Realtime / design notes

* Audio thread: `InstrumentPlayHandle::play` gains one relaxed atomic load (`suspendsStreamOf`) and a return; nothing allocates,
  frees, locks, waits or logs. Local TSan does not run on this box: the retention pointer is written only by the control thread
  and read relaxed by the audio thread, and only compared, so the worst a stale read does is let one more period of the old
  stream play or silence the candidate one period early (reasoned, not measured).
* Residual (documented, not new): a refused candidate that is a REAL plug-in whose destructor sweeps `NotePlayHandle`s of the
  track also ends the live instrument's sounding notes (only instrument streams are retained). The usual refusal (a
  `DummyInstrument`) touches nothing.
* Residual: while a candidate is being built (a hosted plug-in can take a while) the live instrument keeps playing; the track's
  effect chain is processed by the live stream only (the candidate's is suspended).

## Other findings

* `tests/src/tracks/InstrumentTrackRenderPathTest.cpp:273` and six other places call `loadInstrument("no_such_instrument_in_this_test")`
  to obtain a placeholder; they depend on the first-load-refusal-answers-the-placeholder contract kept here.
* `ArrangingCatchUpTest` and `PluginPortsMigrationTest` fail on this box with or without this change (see above).

Delegation: Haiku ran the first RED build/test attempts (it found the new test target was not generated, then ran the build and
the RED test); the later builds and runs were done directly because I used four of its five starts on the first runs and then did the long rebuild-and-run loops directly.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (log `gates-2.log`), unpiped, EXIT=0:
fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS,
doc-figures PASS, complexity PASS (no new item in my files), file-length PASS (no new item in my files); `RESULT: PASS`.
(The first run, `gates-1.log`, EXIT=1, failed only because the new test file and this report were not yet tracked.)
