FIXED

# cluster new-p23-106: GigPlayer swallowed a GIG file it could not open

## Verdict: REAL

`GigInstrument::openFile` caught every exception and only cleared its own state, so a
corrupt or missing `.gig` file produced no message anywhere. Before this change
(`plugins/GigPlayer/GigPlayer.cpp:395-399` at the base commit `34b5e30a2`):

```cpp
catch( ... )
{
	state->instance = nullptr;
	m_filename = "";
}
```

The instrument then publishes an empty state, `GigInstrumentView::updateFilename()`
shows an empty name and `showFileDialog()` closes: the user is told nothing at all.
The inherited upstream copy has the same shape (`tests/reference/GigPlayer/GigPlayer.cpp:218-222`),
so this is an inherited defect, not a fork regression.

Sibling evidence for what the codebase does instead: `Sf2Instrument::openFile`
(the player this one is based on) reports a soundfont it cannot load with
`collectErrorForUI()` at `plugins/Sf2Player/Sf2Player.cpp:566,606,614`, and the same
channel is used by `Mallets.cpp:348`, `Vestige.cpp:369`, `VstEffect.cpp:147`,
`SfzPlayer.cpp:233,269`, `SlicerT.cpp:723` and `TripleOscillator.cpp:312`.
`Plugin::collectErrorForUI` (`src/core/Plugin.cpp:319`) is
`Song::collectError`, which `Song::loadProject` shows as the one aggregated
"Zene Studio Error report" box, or prints to stderr in an unattended run
(`src/core/Song.cpp:2387-2402`, and the per-item list `Song::errorSummary` at
`src/core/Song.cpp:3231`).

## Fix at the cause

- `plugins/GigPlayer/GigPlayer.cpp:389-444`: `openFile` now keeps the reason. It
  catches libgig's own `RIFF::Exception` for its text (libgig 4.6:
  `RIFF::Exception::Message`, the base of `gig::Exception` and `DLS::Exception`) and
  keeps the bare `catch( ... )` as the fallback. A failed open still leaves nothing
  published to the audio thread (`:428-434`, and the previously leaked instance of a
  throw-after-construction is now deleted), then builds the message
  (`gigLoadFailureMessage`, `:95`) from the file's base name plus libgig's reason and
  reports it through `collectErrorForUI` (`:442`).
- The reason is kept for the view in `GigInstrument::lastLoadFailure()`
  (`plugins/GigPlayer/GigPlayer.h:435`, member `m_loadFailure` at `:489`).
- UI, both paths of the finding:
  - `GigInstrumentView::updateFilename()` (`plugins/GigPlayer/GigPlayer.cpp:1933-1945`)
    shows "load failed" in the file label and the full reason as its tooltip, instead
    of an empty name, so the state survives a project load.
  - `GigInstrumentView::showFileDialog()` (`plugins/GigPlayer/GigPlayer.cpp:2012-2015`)
    shows a `QMessageBox::warning` with that reason when the user's own file choice
    fails - the interactive path the finding describes.
- An instrument that names no file is untouched: the report is guarded by
  `! _gigFile.isEmpty()` (`:439`), so a newly created GIG player and every project
  that creates one add no error line. This is the "exhaustion/reconfiguration" edge:
  the newest instrument starts with an empty `src` and `loadSettings` calls `openFile`
  with it.
- Audio thread: `openFile` is not on it. `tests/rt-safety-scope.txt` lists
  `GigInstrument::playImpl`, `playNoteImpl`, `noteSlot`, `voice`, `acquireNoteSlot`,
  `acquireVoice`, `releaseNote`, `releaseVoice`, `appendToNoteOrder`,
  `removeFromNoteOrder` for this file; none of them changed, and `openFile` gains no
  render-path work.
- No control command, no undo step, no change to the append-only provenance journal.

## Regression test

`PluginPortsMigrationTest::gigplayerReportsAFileItCannotOpen`
(declared `tests/src/plugins/PluginPortsMigrationTest.cpp:1088`, defined `:3737`,
ctest entry `GigPlayerReportsAFailedOpen` registered in `tests/CMakeLists.txt:5092-5100`).

It drives the instrument's own `openFile` slot (exactly what `showFileDialog` calls)
and reads what the user is shown, `Song::errorSummary()`:

1. normal path: `tests/data/gigproof/sine440.gig` opens and nothing is reported;
2. failure: a file written with GIG-invalid bytes is named in the report;
3. failure: a path that does not exist is named in the report;
4. no collateral: an empty file name reports nothing;
5. reconfiguration: the fixture still opens after the failures.

Deterministic: no clock, sleep, thread, timer or device - one `QTemporaryDir`, a
fixed junk byte string and direct calls. No skip of any kind (the slot is compiled
only where the module exists and a test host can load it, the same `#if` the file
already uses for `gigplayerReleasingANoteStartsTheNextNoteInTheSamePeriod`), and the
ctest entry is registered under the same condition so it can never pass for want of a
case to run.

Message text produced (scratch run, log `test-5-scratch.log`):

```
The GIG file corrupt could not be loaded. Not a RIFF file
The GIG file missing could not be loaded. Can't open ".../missing.gig": No such file or directory
```

## Commands and exit codes

`$L` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-106.r1/logs`.
Every command ran in the worktree root unless the log name says `build/tests`.

| Step | Command | Result |
| --- | --- | --- |
| Build the test, no fix | `cmake --build build --target PluginPortsMigrationTest -j4 > $L/build-3-red.log 2>&1; echo BUILD_EXIT=$?` | `BUILD_EXIT=0` |
| RED, no product change | in `build/tests`: `ctest -R GigPlayerReportsAFailedOpen --output-on-failure > $L/test-2-red.log` | `TEST_EXIT=8`: 2 `FAIL!` "a GIG file that cannot be opened was not reported", `Totals: 2 passed, 1 failed` |
| GREEN | `cmake --build build --target zene gigplayer PluginPortsMigrationTest -j4 > $L/build-4-green.log` | `BUILD_EXIT=0` |
| GREEN test | in `build/tests`: `ctest -R GigPlayerReportsAFailedOpen --output-on-failure > $L/test-3-green.log` | `TEST_EXIT=0`, `100% tests passed out of 1` |
| GREEN, direct | in `build/tests`: `./PluginPortsMigrationTest gigplayerReportsAFileItCannotOpen > $L/test-4-direct.log` | `EXIT=0`, `Totals: 3 passed, 0 failed, 0 skipped` |
| 4b: write the patch | `git diff -- plugins/GigPlayer/GigPlayer.cpp plugins/GigPlayer/GigPlayer.h > $L/fix.patch` | `DIFF_EXIT=0` (144 lines) |
| 4b: revert | `git apply -R $L/fix.patch` | `REVERSE_EXIT=0` |
| 4b: rebuild reverted | `cmake --build build --target gigplayer PluginPortsMigrationTest -j4 > $L/build-9-nofix.log` | `BUILD_EXIT=0` |
| 4b: RED again | in `build/tests`: `ctest -R GigPlayerReportsAFailedOpen --output-on-failure > $L/test-10-nofix.log` | `TEST_EXIT=8`, same 2 `FAIL!` |
| 4b: reapply | `git apply $L/fix.patch` | `APPLY_EXIT=0` |
| 4b: rebuild fixed | `cmake --build build --target zene gigplayer PluginPortsMigrationTest -j4 > $L/build-10-reapplied.log` | `BUILD_EXIT=0` |
| 4b: GREEN again | in `build/tests`: `ctest -R GigPlayerReportsAFailedOpen --output-on-failure > $L/test-11-green.log` | `TEST_EXIT=0` |
| GIG family | in `build/tests`: `ctest -R "GigPlayer24BitFullScale|GigPlayerReportsAFailedOpen" --output-on-failure > $L/test-12-gig-family.log` | `FAMILY_EXIT=0`, 2 of 2 passed |
| Whole test binary | in `build/tests`: `ctest -R "^PluginPortsMigrationTest$" --output-on-failure > $L/test-13-family-final.log` | `TEST_EXIT=8`: `Totals: 100 passed, 4 failed, 2 skipped` - the 4 are pre-existing, see below |
| Whole test binary, my fix reverted | `git apply -R $L/fix.patch`, `cmake --build build --target gigplayer -j4`, `ctest -R "^PluginPortsMigrationTest$" > $L/test-14-family-nofix.log`, then `git apply $L/fix.patch` | `REVERSE_EXIT=0`, `BUILD_EXIT=0`, `TEST_EXIT=8`: `Totals: 99 passed, 5 failed` - the same 4 plus my test. It catches the bug and nothing else moved |
| Restore and confirm | `cmake --build build --target zene gigplayer PluginPortsMigrationTest -j4 > $L/build-12-restored.log`, then `ctest -R "GigPlayerReportsAFailedOpen|GigPlayer24BitFullScale" > $L/test-15-green-restored.log` | `BUILD_EXIT=0`, `TEST_EXIT=0` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-2-final.log 2>&1; echo GATES_EXIT=$?` | `GATES_EXIT=0`, `RESULT: PASS` - all 8 rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`), 6 changed files |

The four failures in the whole test binary are environment gaps on this box, not
regressions: `malletsVoiceLimitIsEnforcedPerInstrument`, `malletsVoiceLimitSurvivesDeviceChange`
and `slice8PluginsAreLiveAndExact` fail because the configured rawwave root
`PART_C_STK_DIR=/…/zene-studio-program/thirdparty/stk-rawwaves` does not exist
(`ls` exit 2, "No such file or directory"), and `nonRealtimeLadspaEffectsAreInvalid`
fails with "SWH Decimator test fixture was not loaded" (no `decimator` in
`/usr/lib/ladspa`).

## Registration

`tests/upstream-modifications.txt` gains four entries for cluster new-p23-106
(`plugins/GigPlayer/GigPlayer.cpp`, `plugins/GigPlayer/GigPlayer.h`, the test file and
`tests/CMakeLists.txt`), each with its reason; the file still ends with a newline. No
new product file, so `tests/fork-sources.txt` is unchanged.

## Self-check

Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-106`
printed `RESULT: PASS - submit` with no FAIL row (`SUBMIT_EXIT=0`, `$L/submit-check-1.log`):
`commits on the branch`, `working tree clean`, `report …cluster-new-p23-106.md`, `tests added or changed`,
`gates (feature_check.py)` all PASS. Each ASK item follows. Both were rerun on the final committed
tree: `$L/gates-3-final.log` (`RESULT: PASS`, `GATES_EXIT=0`, 8 of 8 rows) and
`$L/submit-check-3.log` (`RESULT: PASS - submit`, `SUBMIT_EXIT=0`, `git status` empty).

- **The regression test fails with the product change reverted and passes with it.**
  4b above: reverted `TEST_EXIT=8` (`test-10-nofix.log`, "a GIG file that cannot be
  opened was not reported"), restored `TEST_EXIT=0` (`test-11-green.log`).
- **The test is deterministic.** No wall-clock, sleep, thread or timer. The seam is a
  `QTemporaryDir` holding a file with fixed junk bytes and a fixed missing path; the
  instrument is driven through its own `openFile` slot and the result is read from
  `Song::errorSummary()`. The plugin module is loaded once from the path the build
  defines (`PART_C_MIGRATED_gigplayer`).
- **The fix is at the cause and complete.** `openFile` has three callers, all through
  the same function and all fixed at once: `loadSettings` (`:230`), `loadFile`
  (`:246`) and `showFileDialog` (`:1999`). `loadFile` still ignores a path that is not
  a file before it calls `openFile` - identical to `Sf2Instrument::loadFile`
  (`plugins/Sf2Player/Sf2Player.cpp:349-357`), so that contract was left alone. The
  header declaration and definition changed together, and every target that includes
  `GigPlayer.h` was rebuilt (`zene`, `gigplayer`, `PluginPortsMigrationTest`).
- **No collateral damage.** Saved projects and settings are untouched (`saveSettings`
  and `loadSettings` are unchanged apart from the report), no limit or check was added,
  and an instrument that names no file reports nothing (asserted). A project whose GIG
  file is present reports nothing (asserted). The only behaviour change is that a
  failed open now says so.
- **Realtime.** Nothing added runs on the audio thread: the changed functions are
  `openFile`, `gigLoadFailureMessage`, `updateFilename` and `showFileDialog`, none of
  which is in `tests/rt-safety-scope.txt` or reachable from `playImpl`/`playNoteImpl`.
- **Undo and commands.** No undo step was added or changed and no control command was
  added, so `ControlCommandsSnapshot` does not move.
- **Qt 5.15 / MSVC / macOS portability.** No Qt-6-only API: `QMessageBox::warning`,
  `QFileInfo::baseName`, `QLatin1Char`, `QString::fromStdString`,
  `QMetaObject::invokeMethod` with `Q_ARG` are all Qt 5.15. `RIFF::Exception` and its
  `std::string Message` are libgig's own public API (checked in
  `/usr/include/libgig/RIFF.h` and `DLS.h`, libgig 4.6.0), the same header the plugin
  already uses for `RIFF::File`. No POSIX-only path check in the test
  (`QTemporaryDir` and `QDir::filePath` only).
- **Verdict is FIXED**, not ALREADY-FIXED or FALSE-POSITIVE.

## Not verified

- No TSan locally; the change adds no shared state (both new members are touched only
  on the thread that opens the file).
- The `QMessageBox` in `showFileDialog` and the "load failed" label were not driven
  through a real window: they are GUI-only surfaces, and the test asserts the shared
  reason (`lastLoadFailure`) and the report they read from. I did not add a
  `tests/src/gui` harness for them; that would be a new GUI path for a plugin view and
  the finding is about the missing report, which is covered headlessly.
- MSVC: the ctest entry is not registered where `WIN32` is set, because no MSVC test
  host can load a migrated plugin module (documented in the file header of
  `PluginPortsMigrationTest.cpp`). The product code itself is compiled there.

## Other findings

- `PluginPortsMigrationTest`'s whole-binary entry cannot pass on this box (see the four
  environment failures above; they predate this change, proved by `test-14-family-nofix.log`).
- `GigInstrumentView::showFileDialog()` still calls `Engine::getSong()->setModified()`
  after a failed open, which marks a project dirty for a file that was not loaded.
  Out of scope here; noted, not changed.
