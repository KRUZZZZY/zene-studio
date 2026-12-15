FIXED

# cluster gui-1201-menu-file-run-script-d-frs4-005dcb217181

"The workspace does not show that Dummy has no sound output" (GUI sweep 050/m0-train-57, heuristic
D-FRS4, `src/gui/MainWindow.cpp:645` in the patrol's numbering).

## Verdict: REAL, fixed at the cause

What I read and ran this session:

1. **The only place the main window reacts to the audio device** is the block in
   `MainWindow::finalize()`, `src/gui/MainWindow.cpp:647`:
   `if( Engine::audioEngine()->audioDevStartFailed() || !AudioEngine::isAudioDevNameValid( cfg ) )`.
   A configured Dummy device is a **valid** device (`AudioEngine::isAudioDevNameValid`,
   `src/core/AudioEngine.cpp:2032`; the name is `AudioDummy::name()` = "Dummy (no sound output)",
   `include/AudioDummy.h:63`), so neither branch of that `if` fires: no modal (interactive) and no
   stderr diagnostic (unattended). Nothing else in `src/gui` mentions the running device except the
   Settings > Audio box (`src/gui/modals/AudioOutputStatusBox.cpp`), which is a dialog.
2. **The probe** (`logs/probe-1.log`, EXIT=0): a real `zene` started headless with the Dummy device
   reports `control.ping` audio `device: "Dummy (no sound output)", start_failed: false,
   sound_output: true, state: "ok"`, writes no audio line to stderr, and the full-window capture
   `logs/shots/probe-workspace.png` (1600x1000) shows the workspace with no audio status anywhere -
   the state the sweep photographed.
3. **The heuristic** the sweep applied is `ux-heuristics.md` in the sweep folder:
   `D-FRS4 - Dummy/no audio device and the UI says nothing (ugly)`. The sweep's own record
   (`ux-sweep/buttons/runs/m0-train-57/results.jsonl`, id `flip|menu-file|...|D-FRS4`) points at
   `shots/0187-after.png`, the workspace behind the Run Lua Script dialog.
4. So the defect is real and it is the *workspace* that is silent, not the Run Script menu item:
   the item itself behaves as its expectation says (a Lua file chooser).

## The fix (smallest correct change at the cause)

* `include/MainWindow.h:63` - `static QString audioOutputNotice(const QString& runningDevice,
  bool startFailed)`, `include/MainWindow.h:241` - private `void showAudioOutputNotice()`,
  `include/MainWindow.h:310` - `QLabel* m_audioOutputNotice`, plus the `class QLabel` forward
  declaration. No existing declaration changes.
* `src/gui/MainWindow.cpp:685` - one call at the end of the audio-device block in `finalize()`.
* `src/gui/MainWindow.cpp:719` - `audioOutputNotice()`: empty for an output you can hear; otherwise
  one sentence naming what is wrong and where to change it. The predicate is **exactly**
  `audio.test_tone`'s `audible` (`src/core/ControlCommandsAudioTestTone.cpp:254`):
  `!startFailed && runningDevice != AudioDummy::name()`.
* `src/gui/MainWindow.cpp:735` - `showAudioOutputNotice()`: one permanent `QLabel`
  (objectName `audioOutputNotice`, `src/gui/MainWindow.cpp:746`) added to the window's own status bar
  (`src/gui/MainWindow.cpp:749`), with a tooltip that carries the full sentence. It is *not* the
  eight-second status message the rest of that file uses and *not* a modal.

Why it cannot go stale, and why no signal is needed: the product never live-switches the audio
device. `audio.device_set` stores the preference for the next start and says so
(`applied: "next_start"`, `live_switch: false`, `src/core/ControlCommandsSettings.cpp:320-335`), and
the engine builds its device once in `AudioEngine::initDevices()`. So one notice computed at startup
describes the whole session, like the failure dialog beside it.

Scope: the notice appears **only** when the output cannot be heard. A working device adds no widget
and no text, so the normal workspace is unchanged.

## Test matrix

| path | what must happen | how it is proven |
| --- | --- | --- |
| the bug: valid, silent device (Dummy) | the window itself names the device and the place that changes it | ctest `AudioOutputNoticeTest`, case `theWorkspaceSaysTheDummyOutputIsSilent` |
| persistence | it is a permanent widget of the window's own status bar, laid out with a real width, and a transient message neither hides nor removes it | case `theNoticeIsPermanentInTheWindowsOwnStatusBar` |
| failure (device did not start) | the notice says the device did not start | driven in a real process with `SDL (Simple DirectMedia Layer)` + `SDL_AUDIODRIVER=zene-no-such-audio-driver` (`logs/gui-harness-2.log`, `logs/shots/workspace-start-failed.png`) - no ctest case, because the in-process test home cannot re-init the engine |
| audible device | no widget, no text (no collateral) | code path of `audioOutputNotice()` (`src/gui/MainWindow.cpp:719-732`), one comparison; this box has no audio hardware, so it is not driven by a test - stated, not claimed |
| reconfiguration | no live switch exists in the product, so a startup notice cannot go stale | `src/core/ControlCommandsSettings.cpp:320-335` |
| audio thread | nothing added on the audio path at all; the only new code runs in `MainWindow::finalize()` on the GUI thread | `git diff` touches `src/gui/MainWindow.cpp` + `include/MainWindow.h` only |
| platforms | `QLabel` + `QStatusBar::addPermanentWidget` are Qt 5 and Qt 6 API; no Qt-6-only call, no new include of a POSIX header | Qt 6.12 build here; the code uses no version-specific API |

## Commands, with their exit codes (all logs in the run's log folder)

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `python3 .../feature_check.py <worktree>` (before any change) | 0 | `gates-0.log` |
| 2 | `python3 probe_audio_status.py build/zene <shots>` | 0 | `probe-1.log` |
| 3 | `cmake --build build --target rebuild_cache` | 0 | `build-0-cache.log` |
| 4 | `cmake --build build --target AudioOutputNoticeTest -j4` (RED) | 0 | `build-2-red.log` |
| 5 | `ctest -R AudioOutputNoticeTest --output-on-failure` (RED) | **8** | `test-1-red.log` |
| 6 | `cmake --build build --target zene AudioOutputNoticeTest -j4` | 0 | `build-3-green.log` |
| 7 | `ctest -R AudioOutputNoticeTest` (GREEN) | 0 | `test-2-green.log` |
| 8 | `cmake --build build --target MainWindowTest AudioOutputStatusBoxTest -j4` | 0 | `build-4-neighbours.log` |
| 9 | `ctest -R 'AudioOutputNoticeTest\|AudioOutputStatusBoxTest\|MainWindowTest'` | 0 | `test-3-green-family.log` |
| 10 | `git diff -- src/gui/MainWindow.cpp include/MainWindow.h > fix.patch` | 0 | `fix.patch` |
| 11 | `git apply -R fix.patch` | 0 | - |
| 12 | `cmake --build build --target zene AudioOutputNoticeTest -j4` (reverted) | 0 | `build-5-reverted.log` |
| 13 | `ctest -R AudioOutputNoticeTest` (reverted) | **8** | `test-4-reverted.log` |
| 14 | `git apply fix.patch` | 0 | - |
| 15 | `cmake --build build --target zene AudioOutputNoticeTest -j4` | 0 | `build-6-restored.log` |
| 16 | `ctest -R 'AudioOutputNoticeTest\|AudioOutputStatusBoxTest\|MainWindowTest'` | 0 | `test-5-restored.log` |
| 17 | `python3 drive_audio_notice.py build/zene <shots>` (first capture) | 0 | `gui-harness-1.log` |
| 18 | `cmake --build build --target AudioOutputNoticeTest -j4` / `ctest -R AudioOutputNoticeTest` (layout measurement) | 0 / 0 | `build-7-measure.log`, `test-6-measure.log` |
| 19 | `cmake --build build --target zene AudioOutputNoticeTest -j4` (final) | 0 | `build-8-final.log` |
| 20 | `ctest -R 'AudioOutputNoticeTest\|AudioOutputStatusBoxTest\|MainWindowTest'` (final) | 0 | `test-8-final-family.log` |
| 21 | `python3 drive_audio_notice.py build/zene <shots>` (final, two states + sha256) | 0 | `gui-harness-2.log` |
| 22 | `git diff ... > fix.patch` / `git apply -R fix.patch` (final, step 4b) | 0 / 0 | `fix.patch` |
| 23 | `cmake --build ... -j4` (final, reverted) | 0 | `build-9-reverted-final.log` |
| 24 | `ctest -R AudioOutputNoticeTest` (final, reverted) | **8** | `test-9-reverted-final.log` |
| 25 | `git apply fix.patch` (final) | 0 | - |
| 26 | `cmake --build ... -j4` (final, restored) | 0 | `build-10-restored-final.log` |
| 27 | `ctest -R 'AudioOutputNoticeTest\|AudioOutputStatusBoxTest\|MainWindowTest'` (final, restored) | 0 | `test-10-restored-final.log` |
| 28 | `cmake --build build --target MenuRefusalNoticeTest OnlineHelpNoticeTest SessionTuningMenuTest AccessibleShellSizingTest WindowSelectStartupTest ShellTest -j4` | 0 | `build-11-neighbourhood.log` |
| 29 | `ctest -R 'MenuRefusalNoticeTest\|OnlineHelpNoticeTest\|SessionTuningMenuTest\|AccessibleShellSizingTest\|WindowSelectStartupTest\|ShellTest'` | 0 | `test-11-neighbourhood.log` |
| 30 | `python3 .../feature_check.py <worktree>` (after the change, before the commit) | 0 | `gates-1.log` |
| 31 | `python3 .../submit_check.py <worktree> <unit>` (after the commit) | **1** | `submit-check-1.log` |
| 32 | `bash regen_all_sources.sh <out>` (the `all-sources.txt` header's own recipe) | 0 | `regen-all-sources.log` |
| 33 | `python3 .../feature_check.py <worktree>` (with the regenerated manifest) | 0 | `gates-2.log` |

Row 31 is the one FAIL this session had: `fork-sources` and `all-sources-reproduce` came back
`exit 1` **after** the commit, because `tests/all-sources.txt` is derived from its header's recipe and
the recipe only sees *tracked* files - the new test file was invisible to it while untracked. Row 32
re-derives the list with that recipe: 3662 entries, one added
(`tests/src/gui/AudioOutputNoticeTest.cpp`), none removed (`regen-all-sources.log`), and the gates are
green again in row 33. The manifest change is committed with this report.

RED (no fix): `test-1-red.log` - `FAIL!  : theWorkspaceSaysTheDummyOutputIsSilent() 'notice !=
nullptr' returned FALSE. (the workspace says nothing about an audio output nobody can hear)`, and
`theNoticeIsPermanentInTheWindowsOwnStatusBar()` likewise; `Totals: 2 passed, 2 failed`.

GREEN (fix applied): `test-8-final-family.log`, `test-10-restored-final.log` -
`100% tests passed`, `EXIT=0`.

Step 4b, final patch: reverted product files rebuilt and the test **fails** (`test-9-reverted-final.log`,
`EXIT=8`), restored and it **passes** (`test-10-restored-final.log`, `EXIT=0`).

## GUI proof (the changed entry point, driven)

`logs/gui-harness-2.log`, EXIT=0 - the real `zene` binary over the control socket, `window.screenshot`:

| capture | state | sha256 |
| --- | --- | --- |
| `logs/shots/workspace-dummy.png` | `control.ping` `device='Dummy (no sound output)' start_failed=False`; the notice reads "No sound output: Dummy (no sound output). Nothing you play can be heard - Settings > Audio changes it." | `8e55e6759ebb8995b414f08d75eb9bedb1577927ce87442782b7c0a9149c4362` |
| `logs/shots/workspace-start-failed.png` | `start_failed=True`; the notice reads "No sound output: the audio device did not start. Nothing you play can be heard - Settings > Audio changes it." | `e6e3a009ce39611b281dae119d8125ccdf8a6552f751c12e9e8ff12ce28d42b1` |

The interaction driven is the one the finding names: the workspace as it starts with a Dummy device
(the sweep's state). The captures are of the whole window (`window.screenshot` → `MainWindow::grab()`),
so the status bar is in the image; the text is light-on-dark against the theme's status background.

One honest note about `gui-harness-1.log`: the first capture had the notice present but **zero wide**
- I had given the label `QSizePolicy::Ignored`, and the status bar's message area takes the free
space. That capture is why the test now asserts the notice's laid-out width
(`QTRY_VERIFY_WITH_TIMEOUT(notice->width() > 0, 5000)`), and why the policy line is gone: with the
default policy the label measured 602 px wide in a 1600 px bar and the window's minimum width is
847 px (`test-7-direct.log`), so the notice cannot force the window wider than a small laptop.

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Reverted: `logs/test-9-reverted-final.log` **EXIT=8** (both cases fail on `notice != nullptr`).
  Restored: `logs/test-10-restored-final.log` **EXIT=0**. The same pair was run once earlier
  (`test-4-reverted.log` EXIT=8 / `test-5-restored.log` EXIT=0); the final patch's pair is the one
  above.
* **The test is deterministic: no wall-clock timing, sleeps or races.** The running device is
  injected, not discovered: `guitest::startGui()` writes `audioengine/audiodev = "Dummy (no sound
  output)"` into a throwaway config before the engine starts
  (`tests/src/gui/GuiTestApplication.h:49`), so `audioDevName()` is fixed on every host. The text is
  compared to that constant; nothing reads a clock. The only wait is `QTRY_VERIFY_WITH_TIMEOUT` on
  the widget's laid-out width, which spins the event loop for a layout pass rather than sleeping, and
  the same idiom the neighbouring tests use (`MainWindowTest`, `AudioOutputStatusBoxTest`).
* **The fix is at the cause and complete.** The cause is the startup check's predicate
  (`src/gui/MainWindow.cpp:647`), which cannot see a valid-but-silent device; the notice is attached
  where that check ends (`:685`). Callers/siblings checked:
  (a) `audio.test_tone`'s `audible` (`src/core/ControlCommandsAudioTestTone.cpp:254`) - the same
  predicate, quoted in the comment; (b) the Settings > Audio box
  (`src/gui/modals/AudioOutputStatusBox.cpp`) - the dialog half, unchanged and still the place the
  notice points at; (c) the unattended stderr diagnostic and `control.ping`'s audio object - the
  agent-facing half, unchanged; (d) the interactive modal - unchanged, the notice is additive and
  persistent; (e) `audio.device_set` - checked that no live switch exists, so nothing needs a signal.
* **No collateral damage.** No config key, save format, command or model is touched: the diff is
  additions to two GUI files plus one new test file and the two registration lines. No limit or check
  was added. `MainWindowTest`, `AudioOutputStatusBoxTest` and six tests that assert the status bar,
  the shell sizing or window startup (rows 28-29) all pass. The window's minimum width with the notice
  present measured 847 px (`test-7-direct.log`), so the notice adds no rejection of other callers.
  Old projects: the notice reads the engine, never a project, and nothing in the save/load path
  changed.
* **Verdict is FIXED, so no ALREADY-FIXED / FALSE-POSITIVE citation is needed.**

## Other findings (not fixed here)

* `control.ping`'s audio object reports `sound_output: true` while the Dummy device runs
  (`src/core/ControlCommandsControl.cpp:85`, `out.insert("sound_output", !failed)`), which an agent
  could read as "you can hear this". It is the agent surface's own wording, outside this finding, and
  changing it would move `tools/mcp-zene-control/zene_control/commands_snapshot.json`.
* The sweep attached this finding to `File > Run Script...`, whose own behaviour is correct (it opens
  a Lua chooser). The material it judged was the surrounding workspace; the notice now lives where a
  sweep screenshot shows it.
