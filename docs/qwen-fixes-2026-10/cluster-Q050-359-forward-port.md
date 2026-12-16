FIXED
Verdict: IMPLEMENTED (FIXED is the finding's verdict; the completion check reads Q050-* units as features and wants IMPLEMENTED plus the feature record docs/050-features/Q050-359-forward-port.md)

# Q050-359-forward-port: port the forward fix onto the current train

Round 3 replays the Q050-359 forward fix onto the current train base and leaves the train's command snapshot target-generated.
Logs for this round: `/home/kruzzzzy/.config/kads/zene/state/runs/Q050-359-forward-port.r3/logs`.

## Port (round 3)

* Branch/worktree base: `6eb5ab5b31` (`050/m0-train-83`, a descendant of `050/m0-train-74`; `FIX-BASE` is `050/m0-train-83`). The port replayed
  exactly the seven Q050-359 product/test/documentation commits `a85bf4fd73` through `d672ff2fb3` in order and excluded `b2feaef15d`
  (the old 940-command snapshot commit). Only the two append-only registration ledgers (`tests/fork-sources.txt`,
  `tests/upstream-modifications.txt`) conflicted; both were resolved by keeping every train entry and appending the port's entries.
  No source or test file conflicted.
* The train's `tools/mcp-zene-control/zene_control/commands_snapshot.json` had 941 commands. After building this tree, the snapshot was
  regenerated live from `build/zene` (the target binary) and the target-generated output is what is committed. See "Commands snapshot".

## Verdict: REAL

At the port base, `InstrumentTrack::loadInstrument` called `destroyInstrument()` and then `Instrument::instantiate(...)`: an unknown
module, a host with no runtime or an uninstalled plug-in binary had already destroyed the musician's instrument before the refusal was
known. Reversing the product diff (below) reproduces it: `InstrumentLoadRefusalTest` fails and `InstrumentLoadRefusalGuiTest` SEGFAULTs.

## What the fix does (file:line in this tree)

* `src/tracks/InstrumentTrack.cpp:1553` - `loadInstrument` calls `trialInstrument` (`:1574`) while the live instrument still plays, then
  `adoptInstrument` (`:1593`) or `refuseLoad` (`:1614`). A refusal leaves instrument, state, name, stream and latency alone and answers
  the unchanged instrument (the placeholder on a track that has none). A request is refused when instantiate answered a
  `DummyInstrument` or `unavailableReason()` is set; an empty request still gets the placeholder.
* `include/InstrumentTrack.h:289` - `loadInstrument(..., bool* refused = nullptr)` reports the outcome unambiguously, so a caller does
  not have to infer it from the answer when the kept instrument and requested device share a module name. `retainStreamOf` / `retainsStreamOf`
  / `suspendsStreamOf` (`:298`, `:302`, `:309`) expose the one-atomic retention of the stream that must survive a step.
* `src/core/InstrumentPlayHandle.cpp:50` - `play` returns early while the track retains ANOTHER instrument's stream; `isFromTrack`
  (`:83`-`:88`) skips the stream the track retains so the old hosted instrument's sweeping teardown no longer takes the candidate's
  stream (`InstrumentLatencyPdcTest`). Both are one relaxed atomic load and a compare; no allocation, free, lock, wait or signal.
* `include/Instrument.h:235`, `src/core/Instrument.cpp:82`, `:85`, `:96` - an instrument records its own last reported latency and only
  writes the track's source latency while it is the track's instrument (or the track has none), so a refused candidate's teardown does
  not zero the live instrument's latency. `src/tracks/InstrumentTrack.cpp:1606` publishes the adopted candidate's latency.
* Files loaded into a refusal's answer are blocked by the `refused` outcome: `src/gui/FileBrowser.cpp:1034`, `src/gui/instrument/InstrumentTrackWindow.cpp:606`,
  `src/gui/editors/TrackContainerView.cpp:615`, `src/core/PresetPreviewPlayHandle.cpp:143`, `src/core/ControlCommandsDrumRack.cpp:140`,
  `src/core/ControlCommandsBrowserMedia.cpp:325`. `src/core/ControlCommandsPlugin.cpp:212`, `:219`, `:249`-`:252` make `plugin.load`
  report `Refused` for a same-module refusal. No control command was added or its schema changed.
* Test seam only: `include/FileBrowser.h:175` adds `handleFileForTest` under `LMMS_TESTING`, forwarding to the real `handleFile`.

## Regression tests and RED/GREEN proof (this round)

Test files: `tests/src/tracks/InstrumentLoadRefusalTest.cpp` (5 slots), `tests/src/gui/InstrumentLoadRefusalGuiTest.cpp` (4 slots)
and the test-subject module `tests/src/plugins/Q359RefuserTestInstrument.cpp`. `InstrumentLatencyPdcTest` and
`InstrumentTrackRenderPathTest` pin the hosted-stream/latency path.

`fix.patch` contains this branch's product diff (`git diff 6eb5ab5b31..HEAD` for the 12 product files `include/Instrument.h`,
`include/InstrumentTrack.h`, `src/core/ControlCommandsBrowserMedia.cpp`, `src/core/ControlCommandsDrumRack.cpp`,
`src/core/ControlCommandsPlugin.cpp`, `src/core/PresetPreviewPlayHandle.cpp`, `src/core/Instrument.cpp`,
`src/core/InstrumentPlayHandle.cpp`, `src/gui/FileBrowser.cpp`, `src/gui/editors/TrackContainerView.cpp`,
`src/gui/instrument/InstrumentTrackWindow.cpp`, `src/tracks/InstrumentTrack.cpp`; the `LMMS_TESTING`-only seam in
`include/FileBrowser.h` stays so the test compiles).

| step | command | EXIT | evidence |
| --- | --- | --- | --- |
| build (green) | `cmake --build build --target zene InstrumentLoadRefusalTest InstrumentLoadRefusalGuiTest InstrumentLatencyPdcTest InstrumentTrackRenderPathTest -j4` (`build-2.log`; `build-1.log` EXIT 2 built zene, then make had not yet seen the newly configured test targets) | 0 | zene and four test binaries built |
| green ctest | `cd build/tests && ctest -R "^(InstrumentLoadRefusalTest\|InstrumentLoadRefusalGuiTest\|InstrumentLatencyPdcTest\|InstrumentTrackRenderPathTest)$" --output-on-failure` (`test-1.log`) | 0 | 4 of 4 passed |
| product patch | `git diff 6eb5ab5b31..HEAD -- <12 product files> > logs/fix.patch` (`DIFF_EXIT=0`); `git apply -R logs/fix.patch` (`REVERSE_EXIT=0`) | 0 | product fix reversed, tree still builds |
| RED build | `cmake --build build --target zene InstrumentLoadRefusalTest InstrumentLoadRefusalGuiTest InstrumentLatencyPdcTest InstrumentTrackRenderPathTest -j4` (`build-3.log`) | 0 | tests compile against the base API |
| RED test | `cd build/tests && ctest -R "^(InstrumentLoadRefusalTest\|InstrumentLoadRefusalGuiTest\|InstrumentLatencyPdcTest\|InstrumentTrackRenderPathTest)$" --output-on-failure` (`test-2.log`) | **8** | 2 failed: 904 `InstrumentLoadRefusalTest` Failed, 905 `InstrumentLoadRefusalGuiTest` SEGFAULT |
| restore | `git apply logs/fix.patch` (`APPLY_EXIT=0`) | 0 | product fix restored |
| GREEN build | `cmake --build build --target zene InstrumentLoadRefusalTest InstrumentLoadRefusalGuiTest InstrumentLatencyPdcTest InstrumentTrackRenderPathTest -j4` (`build-4.log`) | 0 | rebuilt with fix |
| GREEN test | `cd build/tests && ctest -R "^(InstrumentLoadRefusalTest\|InstrumentLoadRefusalGuiTest\|InstrumentLatencyPdcTest\|InstrumentTrackRenderPathTest)$" --output-on-failure` (`test-3.log`) | **0** | 4 of 4 passed |
| snapshot test | `cd build/tests && ctest -R "^ControlCommandsSnapshot$" --output-on-failure` (`test-4.log`) | 0 | 1 of 1 passed |
| GUI harness + screenshot | `Q359_SCREENSHOT=<logs>/refused-drop-instrument-window.png ctest -R "^InstrumentLoadRefusalGuiTest$" --output-on-failure` (`test-5.log`) | 0 | PNG sha256 `3936f505539d4b828de5dce15355f6dbd9dcf62682cf5b14a48fe38429ff9a00`; opened it: AudioFileProcessor still shows the kept `kept.wav`, sample length 2000 ms, after the refused `.q359` drop |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1.log` before docs, `gates-2.log` final) | 0 | all 8 rows PASS, `RESULT: PASS` in both runs |

## Commands snapshot

The train's committed snapshot (`6eb5ab5b31`) has **941 commands in 78 groups**. Command code changed
(`ControlCommandsPlugin.cpp`, `ControlCommandsDrumRack.cpp`, `ControlCommandsBrowserMedia.cpp`), so `snapshot_commands.py` was run against a
live instance of THIS tree's target binary (`build/zene`, sha256 `445771107ef50a18d93d9a60e8606d38f5655a76dd00e565a8cb3d01df51fe2f`):

`cd <logs> && python3 live/regen.py <worktree> <logs>` (`snapshot-regen-driver.log`, EXIT 0; inner `snapshot_commands.py --socket
<logs>/live/z.sock --lane <worktree>` EXIT 0, `snapshot-regen.log`): **941 commands in 78 groups**, proto 1, version
`0.4.0-alpha.13163+b944e7b`, lane head `b944e7bb927c7ff37b84b63d559e20a883824189`. The id list and `surface` are identical to the train's
941-command file; 16 command entries have description/reply-schema drift that the target binary itself emits, and the capture stamp and
provenance are the target binary's. Only this target-generated output was accepted; the old 940-command file and its provenance from
`b2feaef15d` were not used. `ControlCommandsSnapshot` passed (test-4.log, EXIT 0).

## Self-check

1. **Regression test fails with the product change reverted and passes restored (exit codes).** Reversed the 12-file product diff,
   rebuilt (`build-3.log` EXIT 0), ran the four-test ctest (`test-2.log` EXIT **8**: `InstrumentLoadRefusalTest` Failed,
   `InstrumentLoadRefusalGuiTest` SEGFAULT). Restored with `git apply logs/fix.patch`, rebuilt (`build-4.log` EXIT 0), reran
   (`test-3.log` EXIT **0**, 4 of 4 passed). The product diff was `cmp`-restored to `fix.patch`.
2. **Deterministic test.** No wall-clock timing, sleeps or races: the GUI test uses a real `QDropEvent` sent to the real
   `InstrumentTrackWindow` and the `FileBrowserTreeWidget::handleFileForTest` seam; refusal/acceptance is switched by the
   `Q359_REFUSE` environment variable set in-process, and the host fixture reports a fixed latency (`kHostedLatencyFrames`) and uses
   `NotePlayHandleManager::init()` / a render-period step to merge staged play handles. The screenshot hook only runs when
   `Q359_SCREENSHOT` is set.
3. **Fix is at the cause and complete; callers and siblings checked.** The cause is the order in `loadInstrument` plus the hosted
   instrument's sweeping teardown; fixed in `InstrumentTrack.cpp`/`InstrumentTrack.h`/`InstrumentPlayHandle.cpp`/`Instrument.cpp`.
   All 18 `loadInstrument(` call sites were re-read (report round 2); every caller that opens a file into the answer now checks
   `refused`, and `plugin.load`'s sibling refusal checks use the same outcome helper (`loadWasRefused`). The empty-name GUI path
   remains its documented placeholder behavior (listed under Other findings).
4. **No collateral damage.** Project/preset load call `Instrument::instantiate` directly, never `loadInstrument`; no file format,
   attribute or default changed; the only new public API has defaults (`bool* refused = nullptr`), so old callers and saved data behave
   as before. Empty requests still produce the placeholder. The test-only `LMMS_TESTING` seam and fixture module are not installed.
5. **Audio thread / undo / commands.** The only audio-path edits are `InstrumentPlayHandle::play` (one relaxed atomic load + compare,
   early return; no allocation/free/lock/wait/I/O/signal) and `Instrument::drivesTrackLatency`/`reportLatency` (relaxed atomics on the
   control thread; the audio thread only reads the published latency). No control command was added or changed in schema;
   `plugin.load` keeps its `reversible:false` snapshot-only transaction and reaches it only on success; `loadInstrument` records no
   journal step. No undo state changed.
6. **Old projects and saved data.** Untouched loader/saver paths, formats and attributes; the fixture's `lastfile` is test-only.
   The 941-command snapshot's command ids and surface equal the train's; only target-generated command metadata/provenance changed.
7. **Completeness / edge cases tried.** Refused replacement with a live instrument; refused first load (placeholder); empty request;
   accepted replacement over a sweeping hosted instrument (`InstrumentLatencyPdcTest`, `InstrumentTrackRenderPathTest`); same-module
   refusal through `plugin.load`; refused drop on the real instrument window; refused browser load; accepted browser load. Not
   exercised: a real CLAP/VST3 binary missing from disk (the fixture drives the same `unavailableReason()` branch) and a platform
   mouse drag (the test sends the same drop events the platform delivers).
8. **GUI test drives the visible control (click/trigger/type) and checks the same command.** `InstrumentLoadRefusalGuiTest` sends real
   `QDragEnterEvent`/`QDropEvent` to the real `InstrumentTrackWindow` and calls the browser widget's `handleFileForTest` (the real
   `handleFile`), and `plugin.load` through the registered command; `window.screenshot` captured the resulting state (sha256 above).
   The screenshot was opened and shows the kept AudioFileProcessor and `kept.wav` after the refused drop.
9. **Portability.** Portable C++20/Qt: `std::atomic`, RAII, optional out-parameter; tests use `qputenv`, `QDropEvent`, `QDomDocument`,
   `QTemporaryDir`/`QFile::copy`, and match module names with and without `lib` for `.dll`/`.dylib`.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> Q050-359-forward-port` (`submit-1.log`,
`submit-2.log`) printed `RESULT: PASS - submit`, EXIT 0; the only WARN rows were the expected README canary wording and the manual update note.

## Other findings

* `loadInstrument(piakn.info.name(), ...)` in `FileBrowser.cpp`, `TrackContainerView.cpp` and `InstrumentTrackWindow.cpp` is called with an
  EMPTY name when no plug-in supports the dropped file's extension; an empty request is honoured, so that GUI path still replaces the
  live instrument with the placeholder. Same class of bug, different trigger (no refusal involved); left out of this unit.
* A candidate built beside the live instrument still shares the track's `InstrumentOutputBuses`/mixer registration with it for the
  duration of the trial; none of the in-tree hosted instruments was observed to misbehave.
* Local TSan does not run on this box; the concurrency argument is the relaxed single-word lifetime protocol described above (the
  retained pointer is written on the control thread under the engine change lock and read on the audio thread; it is never dereferenced
  by `InstrumentPlayHandle::isFromTrack`).
