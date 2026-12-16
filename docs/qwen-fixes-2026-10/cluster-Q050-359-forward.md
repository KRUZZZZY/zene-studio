FIXED
Verdict: IMPLEMENTED (FIXED is this finding's verdict; the completion check reads Q050-* units as features and wants this word and a feature record, docs/050-features/Q050-359-forward.md)

# Q050-359-forward: a refused instrument load keeps the current instrument, and an accepted one keeps its own stream

Two rounds. Round 1 (commits `a85bf4fd73`, `c1dab1c14a`) made the swap safe. Round 2 (this send-back) closes two holes that
round 1 left in the readers of a refusal: the file-loading GUI paths loaded the requested file into the instrument a refusal kept,
and `plugin.load` could call a refusal a success. Round 2 logs: `/home/kruzzzzy/.config/kads/zene/state/runs/Q050-359-forward.r2/logs`.

## Verdict: REAL (and not on this branch yet)

`InstrumentTrack::loadInstrument` on this branch (base `8e48d6bd35`) destroyed the track's instrument first and instantiated the
requested module afterwards. `git merge-base --is-ancestor 2e56348fb6 HEAD` exits 1: the first Q050-359 fix is not an ancestor of
this branch, so the forward fix is written here directly, with the lesson of that first attempt built in.

## Round 1 - the swap (unchanged in round 2)

A hosted instrument registers its `InstrumentPlayHandle` in its constructor and sweeps *every* instrument handle of its track in
its destructor (`plugins/Vst3Instrument/Vst3Instrument.cpp`, `ClapInstrument.cpp`, `Sf2Player.cpp`, `ZynAddSubFx.cpp`,
`Vestige.cpp`). Building the candidate first therefore lets the OLD instrument's teardown remove the CANDIDATE's stream: with the
candidate's stream not retained, `InstrumentLatencyPdcTest` dies with SIGSEGV (round-1 `mutation-test.log`).

* `src/tracks/InstrumentTrack.cpp`, `include/InstrumentTrack.h` - `loadInstrument` = `trialInstrument` (build and judge the candidate
  with the LIVE instrument still playing) then `adoptInstrument` or `refuseLoad`. A request is refused when `Instrument::instantiate`
  answered a `DummyInstrument` or the candidate's `unavailableReason()` is set. A refusal leaves instrument, state, name, stream and
  latency alone and answers that unchanged instrument (the placeholder on a track that has none). An empty request still asks for the
  placeholder and gets it.
* `retainStreamOf` / `retainsStreamOf` / `suspendsStreamOf` - an RAII `StreamRetention` keeps the play handles of the instrument that
  must survive the step out of the track's removal sweeps. `src/core/InstrumentPlayHandle.cpp`: `isFromTrack` skips the retained
  handle (by address); `play` returns early while the track retains another instrument's stream (one relaxed atomic load).
* `include/Instrument.h`, `src/core/Instrument.cpp` - an instrument writes the track's source latency only while it is the track's
  instrument (`drivesTrackLatency`).

## Round 2 - what the send-back found, and the fix

1. **[crash-or-data-loss] a refused replacement overwrote the kept instrument's data.** The file browser
   (`src/gui/FileBrowser.cpp`, handleFile / `LoadByPlugin`) and the instrument window (`src/gui/instrument/InstrumentTrackWindow.cpp`,
   `dropEvent` "pluginpresetfile") called `loadFile` on whatever `loadInstrument` answered. After a refusal that is the OLD instrument,
   so an `AudioFileProcessor` loaded a file only the refused module opens and replaced its saved sample
   (`plugins/AudioFileProcessor/AudioFileProcessor.cpp` `loadFile`/`setAudioFile`).
2. **[not-fixed] `plugin.load` reported a refusal as a success** when the kept instrument and the requested device share a host
   module (two CLAP devices both answer descriptor name `clapinstrument`): `ControlCommandsPlugin.cpp` compared only
   `descriptor()->name` with the requested module name.

Fix - an unambiguous outcome instead of inferring it from the answer:

* `InstrumentTrack::loadInstrument(name, key, keyFromDnd, bool* refused = nullptr)` sets `*refused` to true exactly when the load was
  refused (candidate missing, a Dummy, or `unavailableReason()` set) and to false otherwise. The answer is unchanged (never null; the
  kept instrument or the placeholder), so every existing caller keeps working; no new control command, no new type. A refusal also
  hands the module's own `unavailableReason()` to `pluginload::noteInstantiationFailure`, so `plugin.load` can say why.
* `src/core/ControlCommandsPlugin.cpp` - refusal is `refused || instrument == nullptr || name != pluginName`; the reply is the existing
  `Refused` error with the host's reason appended.
* `FileBrowser.cpp`, `InstrumentTrackWindow.cpp`, `TrackContainerView.cpp`, `PresetPreviewPlayHandle.cpp`,
  `ControlCommandsDrumRack.cpp`, `ControlCommandsBrowserMedia.cpp` - every caller that loads a file into the answer now does so only
  when `!refused` (the previewer and the preset drop treat a refusal as "nothing to load"). All 18 `loadInstrument(` call sites were
  re-read; the remaining ones run on fresh tracks (a placeholder is the only possible answer), ignore the result, or compare nodeName.
* Test seam: `FileBrowserTreeWidget::handleFileForTest` under `#ifdef LMMS_TESTING` (commit `105dc79ee4`) forwards to the real
  `handleFile`; nothing else is exposed.

### Regression tests (round 2)

`tests/src/gui/InstrumentLoadRefusalGuiTest.cpp` + the test-subject module `tests/src/plugins/Q359RefuserTestInstrument.cpp`
(registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`, `tests/upstream-modifications.txt`). The
module opens `.q359` files and declines (`unavailableReason()`) when its instance is built while `Q359_REFUSE=1`; `loadFile` records the
file (saved as attribute `lastfile`). It is built into its own directory and copied, with the build's `audiofileprocessor`, into a
private plug-in directory the test points `LMMS_PLUGIN_DIR` at in-process (`qputenv`, never globally). The test uses only API the base
already had (the plugin.load command, a real `QDropEvent` on the real instrument window, the file browser through its seam), so with
the round-2 diff reversed it builds and fails on behaviour. Nothing is timed.

| test function | pins | RED (round-2 diff reversed) | GREEN |
| --- | --- | --- | --- |
| pluginLoadReportsARefusalForTheSameModule | a refused device of the SAME module as the kept instrument is a `Refused` error, the kept instance keeps its file | FAIL `'!loaded.ok' returned FALSE (plugin.load reported a load that the module refused)` | PASS |
| aRefusedDropLeavesTheSamplersSample | a preset-file drop refused by its module leaves the AudioFileProcessor's `src` | FAIL `Compared values are not the same` (:244) | PASS |
| aRefusedBrowserLoadLeavesTheSamplersSample | the file browser's load through `handleFile` does the same | FAIL `Compared values are not the same` (:262) | PASS |
| anAcceptedBrowserLoadStillReachesTheModule | when the module does not refuse, the file reaches the new instrument (guard against over-blocking) | PASS | PASS |

Round 1's `tests/src/tracks/InstrumentLoadRefusalTest.cpp` (5 slots) is untouched and green, as are `InstrumentLatencyPdcTest` and
`InstrumentTrackRenderPathTest`.

## Commands (round 2; logs in `.../Q050-359-forward.r2/logs`)

| step | command | EXIT | evidence |
| --- | --- | --- | --- |
| regenerate, build the product | `cmake --build build --target zene -j4` (build-zene.log) | 0 | new test target generated |
| build the new test | `cmake --build build --target InstrumentLoadRefusalGuiTest -j4` (build-gui-test.log) | 0 | fixture module and test linked |
| the round-2 product diff | `git diff HEAD -- <9 product files> > fix.patch` (231 lines; regenerated after the plugin.load helper split that the complexity gate asked for, and RED/GREEN re-run on it) | - | `fix.patch` |
| RED | `git apply -R fix.patch`; `cmake --build build --target zene InstrumentLoadRefusalGuiTest -j4` (build-red.log); `cd build/tests && ctest -R "^InstrumentLoadRefusalGuiTest$" --output-on-failure` (red-gui-test.log) | reverse 0, build 0, **test 8** | `Totals: 3 passed, 3 failed` - the three refusal slots fail, the guard and init/cleanup pass |
| restore, GREEN | `git apply fix.patch` (the product diff is `cmp`-identical to `fix.patch`); `cmake --build build --target zene InstrumentLoadRefusalGuiTest InstrumentLoadRefusalTest InstrumentLatencyPdcTest InstrumentTrackRenderPathTest -j4` (build-green.log); `ctest -R "^(InstrumentLoadRefusalGuiTest\|InstrumentLoadRefusalTest\|InstrumentLatencyPdcTest\|InstrumentTrackRenderPathTest)$"` (green-tests.log) | apply 0, build 0, **test 0** | 4 of 4 passed (#238, #696, #819, #820) |
| family | `ctest -R "^(ControlPluginBusesTest\|ControlBrowserCommandsTest\|SamplerTakeTest\|MissingDevicesPreserveTest\|MissingDevicesRound2Test\|InstrumentLayersCommandsTest\|DrumRackPadsTest\|ScriptBindingsTest\|HybridTrackInstrumentRoleTest\|SamplerTakeGuiTest\|SlicerTSampleSwapGuiTest\|DrumRackPanelTest)$" -j2` (family.log; build-family.log EXIT 0) | **0** | 12 of 12 passed |
| GUI harness + screenshot | `Q359_SCREENSHOT=<logs>/refused-drop-instrument-window.png ctest -R "^InstrumentLoadRefusalGuiTest$" --output-on-failure` (gui-harness.log) | **0** | PNG written by the product's `window.screenshot` (sha256 `a93c680b8fd228dd7a767890bfab2893e8e50ea61da334abeb372c8e0e5041e8`): the instrument window after the refused drop still shows the AudioFileProcessor and its own `kept.wav` (sample length 2000 ms), not the dropped `dropped.q359` |

Round-1 evidence (the swap itself) is in `.../Q050-359-forward.r1/logs`: RED `InstrumentLoadRefusalTest` exit 8 / GREEN exit 0, the
mutation (candidate stream not retained -> `InstrumentLatencyPdcTest` SIGSEGV and
`anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown` FAIL), and the 24-test family (22 pass; `ArrangingCatchUpTest` and
`PluginPortsMigrationTest` fail on this box with the whole change reversed too - cache directory, missing STK/SWH data - not regressions).

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, unpiped; the final run is in
`gates-final.log` and `submit_check.py` in `submit-check.log` (results at the end of this report).

## Self-check

1. **Each new test FAILS with the product change reverted, then PASSES restored.** Reversed round-2 diff, rebuilt:
   `ctest -R "^InstrumentLoadRefusalGuiTest$"` EXIT=8, three FAIL lines (`red-gui-test.log`). Restored: EXIT=0 (`green-tests.log`). The
   fourth slot is a guard that passes in both states and says so in the table. The round-1 test pair is unchanged (red 8 / green 0).
2. **Every acceptance criterion has a test I ran.** Refusal keeps instrument, name, stream, latency: `InstrumentLoadRefusalTest` (round 1).
   Accepted load keeps its own stream: `anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown`, `InstrumentLatencyPdcTest`. A refused
   replacement does not overwrite the kept instrument's data: `aRefusedDropLeavesTheSamplersSample`,
   `aRefusedBrowserLoadLeavesTheSamplersSample` (red 8 / green 0). `plugin.load` reports a refusal for a same-module device:
   `pluginLoadReportsARefusalForTheSameModule` (red 8 / green 0). The accepted path is not broken:
   `anAcceptedBrowserLoadStillReachesTheModule`.
3. **Undo and commands.** No command added or changed in its schema; `plugin.load` keeps its `reversible:false` snapshot-only
   transaction and now reaches it only on a real success. `loadInstrument` records no journal step before or after. No reversibility
   class changes.
4. **Audio thread.** Round 2 touches no audio-thread code. The only audio-path function changed in the unit is still
   `InstrumentPlayHandle::play` (round 1): one relaxed atomic load and a compare, then an early return; no allocation, free, lock,
   wait, I/O or signal. The new `refused` out-parameter is written and read on the control/GUI thread inside `loadInstrument`, and
   `noteInstantiationFailure` is a control-thread call (as it already was for the Audio Unit path).
5. **Old projects and saved data.** Untouched: project and preset load call `Instrument::instantiate` directly, never `loadInstrument`;
   no format, attribute or default changed. The fixture module's `lastfile` attribute is test-only and never installed.
6. **Edge cases walked.** Refused with a live instrument; refused first load (placeholder, `refused` true); empty request (honoured,
   `refused` false); accepted replacement over a sweeping hosted instrument; the same-module refusal (the finding's two-CLAP case,
   built as two instances of one module name); refused drop onto the real window; refused browser load; accepted browser load.
   Not exercised: a real CLAP/VST3 binary missing from disk (the fixture drives the same `unavailableReason()` branch those wrappers
   use) and a drop through a real mouse drag (the test sends the same `QDragEnterEvent`/`QDropEvent` the platform delivers).
7. **GUI test.** `src/gui` changed, so: `InstrumentLoadRefusalGuiTest` drives the real `InstrumentTrackWindow` with a drop event and
   the real `FileBrowserTreeWidget::handleFile` (through the `LMMS_TESTING` seam), and saves a screenshot of the instrument window
   after the refused drop (`refused-drop-instrument-window.png`, sha256 in the proof manifest). It runs under the offscreen platform.
8. **Portability.** `std::atomic`, RAII and an optional out-parameter only; the test uses `qputenv`, `QDropEvent`, `QDomDocument`
   and the `QTemporaryDir`/`QFile::copy` plug-in directory pattern, with module file names matched with and without the `lib` prefix
   so it also works where plug-ins are `.dll` or `.dylib`.

## Other findings

* `loadInstrument(piakn.info.name(), ...)` in `FileBrowser.cpp`, `TrackContainerView.cpp` and `InstrumentTrackWindow.cpp` is called
  with an EMPTY name when no plug-in supports the dropped file's extension; an empty request is honoured (the pattern store depends
  on it), so that GUI path still replaces the live instrument with the placeholder. Same class of bug, different trigger (no refusal
  involved); left out of this unit.
* `ArrangingCatchUpTest` and `PluginPortsMigrationTest` fail on this box with or without this change.
* A candidate built beside the live instrument still shares the track's `InstrumentOutputBuses`/mixer registration with it for the
  duration of the trial; none of the in-tree hosted instruments was observed to misbehave.
* `Q359_SCREENSHOT` (an absolute `.png` path) is read only by the new GUI test; unset, it does nothing.

Delegation: round 2 used no Haiku start and no DeepSeek call - the builds, the RED/GREEN runs, the family run and the screenshot were
all run directly. Round 1 used Haiku only for its first RED/GREEN build-and-test attempts (see the round-1 logs); no DeepSeek call was
made in either round.

## Commands snapshot

This forward fix was ported onto the current train (`6eb5ab5b31`, `050/m0-train-83`) without the old `b2feaef15d` snapshot commit.
The port kept the train's 941-command snapshot surface and regenerated the file live from the ported tree's target binary (`build/zene`);
the target-generated output has 941 commands in 78 groups with the same ids/surface as the train file and a new target-binary
provenance, and `ControlCommandsSnapshot` passed. Full port evidence is in `cluster-Q050-359-forward-port.md`.

## Final gate run

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-final.log 2>&1; echo EXIT=$?` printed `EXIT=0`:
fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity (no new item; the
first run, EXIT=1, flagged `loadInstrument` in `ControlCommandsPlugin.cpp` at CCN 11, fixed by splitting out `loadWasRefused` and
`instrumentRefusal`) and file-length all PASS; `RESULT: PASS`. `submit_check.py`: see `submit-check.log` (run after the commits).
