FIXED

Cluster `gui-1129-session-remove-the-oss-sndio-and-libsoun-34b5e30a245f` — "Retired backends remain in the setup
choices" (`src/gui/modals/SetupDialog.cpp`, historically line 573).

## Decision: REAL

The setup dialog built its two interface selectors from every backend the *build* knows, including the retired ones,
and this build has two of them:

- `src/gui/modals/SetupDialog.cpp:563-566` (HEAD `3f0657056d`) registered `AudioSoundIo` under `LMMS_HAVE_SOUNDIO`,
  `:573-576` registered `AudioOss` under `LMMS_HAVE_OSS` (the finding's line 573), `:578-581` registered
  `AudioSndio` under `LMMS_HAVE_SNDIO`.
- `:736-738` registered `MidiAlsaRaw` under `LMMS_HAVE_ALSA`, `:746-749` `MidiOss` under `LMMS_HAVE_OSS`, `:751-753`
  `MidiSndio` under `LMMS_HAVE_SNDIO`.
- This build defines both flags: `build/lmmsconfig.h` has `#define LMMS_HAVE_OSS`, `#define LMMS_HAVE_SNDIO`
  (`LMMS_HAVE_SOUNDIO` is off here, so libsoundio was the one name missing from the observed list).
- The RED run printed the dialog's own audio selector: `ALSA (Advanced Linux Sound Architecture),Dummy (no sound
  output),JACK (JACK Audio Connection Kit),OSS (Open Sound System),PortAudio,PulseAudio,SDL (Simple DirectMedia
  Layer),sndio` — the two retired entries the sweep saw, in the product's own words.

Verdict REAL, not "already fixed": the reference change that retires these backends
(`a21fc0477b feat(audio): remove the OSS, sndio, libsoundio and ALSA Raw-MIDI backends (Q050-479)`) is **not** an
ancestor of this branch (`git merge-base --is-ancestor a21fc0477b HEAD` -> `ANCESTOR=no`; it lives on
`feat/050-Q050-479-oc` only), and `docs/050-features/Q050-479.md` / `include/RetiredBackends.h` do not exist here.

## The fix (src/gui/modals/SetupDialog.cpp)

1. The six registrations and the six `#include`s are gone (`:52-62`, `:573-586`, `:736-757`). Nothing else in
   `src/gui/` mentions those classes any more (`multi_grep` for `AudioOss`, `AudioSndio`, `AudioSoundIo`, `MidiOss`,
   `MidiSndio`, `MidiAlsaRaw` under `src/gui/`: 0 matches).
2. One new file-local helper, `openOnOfferedBackend` (`:97-106`, CCN 4), called at `:615` (audio) and `:783` (MIDI):
   a saved config name, or a running backend, that has no setup widget in this build settles on the first choice the
   selector offers and that name is saved, instead of `m_audioIfaceSetupWidgets[name]->show()` dereferencing a
   widget the map does not have (`QMap::operator[]` inserts a null and the old code called `show()` on it).
   Without this, removing the registrations would crash Settings for exactly the users the finding is about: a config
   that still says `OSS (Open Sound System)` while the engine runs OSS. The GUI harness below drives that case live.
3. Registration: one line in `tests/upstream-modifications.txt` for the inherited file.

Behaviour outside the bug is unchanged: the supported blocks (`ALSA`, `JACK`, `PortAudio`, `PulseAudio`, `SDL`,
`Dummy`, `MidiAlsaSeq`, `MidiWinMM`, `MidiApple`) are untouched, `accept()`/`saveSettings`/`audioInterfaceChanged`/
`midiInterfaceChanged` are untouched, and when the saved backend *is* offered the constructor writes nothing to the
config, exactly as before. The one path that changes beyond the six names is the one that used to end in a null
dereference (no offered choice at all), and the write-back there now stores a name the selector offers instead of the
running (retired) one.

The backends themselves stay in the tree: deleting `AudioOss`/`AudioSndio`/`AudioSoundIo`/`MidiOss`/`MidiSndio`/
`MidiAlsaRaw` plus the `AudioEngine`/`ConfigManager`/CMake/doc work is the session feature Q050-479, not this bug.
See "Other findings".

## Round 2: the selector evidence (the round-1 send-back)

Round 1's capture was `window.settings`' first frame, which is the dialog's General page: it proved the dialog opened
but showed neither selector. Round 2 drives the same real dialog to its **Audio** and **MIDI** pages - clicking the
tab button the way a person does (`QTest::mouseClick` on the dialog's `TabButton`, matched by its accessible name) -
opens each interface selector's list (`QComboBox::showPopup`) and renders it, through the test seam
`ZENE_GUI_SHOT_DIR` (unset in a normal run, so the test writes nothing and CI is unchanged). The driver is one
command: `bash logs/gui-selector-driver.sh <worktree> <outdir>` (EXIT=0, `logs/test-selector-driver.log`).

What the images show (paths under the run's log folder, all rendered by this session):

| image | before the fix (`gui-before/`) | after the fix (`gui-selectors/`) |
|---|---|---|
| `audio-choices.png` (492x156, the audio selector's open list) | ALSA, Dummy, JACK, **OSS (Open Sound System)**, PortAudio, PulseAudio, SDL, **sndio** | ALSA, Dummy (current), JACK, PortAudio, PulseAudio, SDL - no OSS, no sndio, no soundio |
| `midi-choices.png` (492x87, the MIDI selector's open list) | **ALSA Raw-MIDI**, ALSA-Sequencer, Dummy, Jack-MIDI, **OSS Raw-MIDI**, **sndio MIDI** | ALSA-Sequencer, Dummy (current), Jack-MIDI - no Raw-MIDI, no sndio |
| `audio-tab.png` (640x638) | - | the dialog on its Audio page: tab bar with Audio lit, "Audio interface" selector on `Dummy (no sound output)`, the running-output box, sample rate, buffer size |
| `midi-tab.png` (640x638) | - | the dialog on its MIDI page: tab bar with MIDI lit, "MIDI interface" selector on `Dummy (no MIDI support)`, auto-assign, record behaviour |
| `audio-choices.txt`, `midi-choices.txt` | the same list as text, with the retired names | the same list as text, retired names absent |

The "before" images come from the same command with the product change reverted (`gui-before/`), so the same driver
shows the defect and its absence; the two runs print the lists themselves
(`ALSA...,Dummy...,JACK...,OSS (Open Sound System),PortAudio,PulseAudio,SDL...,sndio` before,
`ALSA...,Dummy...,JACK...,PortAudio,PulseAudio,SDL (Simple DirectMedia Layer)` after). The live-application capture
from round 1 is kept as `settings-dialog.png` (the control socket's `window.screenshot` after `window.settings`);
it shows the dialog as the app opens it, and the socket log records the stale `OSS (Open Sound System)` config being
settled to `Dummy (no sound output)`.

## Test matrix

| path | case | where | result |
|---|---|---|---|
| normal | fresh project, Dummy audio: the audio selector offers no OSS/sndio/soundio and the MIDI selector no OSS/sndio/Raw-MIDI | `AudioOutputStatusBoxTest::theInterfaceSelectorsOfferNoRetiredBackend` | FAIL before, PASS after |
| normal | supported backends stay listed: `ALSA (Advanced Linux Sound Architecture)` in audio, `ALSA-Sequencer (Advanced Linux Sound Architecture)` in MIDI (under `LMMS_HAVE_ALSA`) | same test | PASS after |
| normal, rendered | the dialog is driven to its Audio and MIDI pages, each selector's open list is rendered and its texts written | `ZENE_GUI_SHOT_DIR` seam in the same test, `logs/gui-selector-driver.sh` | EXIT=0, six files written |
| reconfiguration | a config that names `OSS (Open Sound System)` / `ALSA Raw-MIDI (Advanced Linux Sound Architecture)` opens on the running backend, and the settled name is what the config then holds | `AudioOutputStatusBoxTest::aSavedRetiredBackendOpensOnAChoiceThisBuildOffers` | FAIL before, PASS after |
| reconfiguration, live | real `zene` over the control socket with `audiodev="OSS (Open Sound System)"`: `window.settings` settles it to `Dummy (no sound output)` and saves it; screenshot of the dialog | `logs/gui-harness-1.log` | EXIT=0 |
| exhaustion | no cap exists here (a fixed set of interface widgets); the "no offered choice at all" branch is defensive and is *not* driven by a test — `AudioDummy`/`MidiDummy` are registered unconditionally, so the selector always has an entry | reasoning, stated | not covered |
| audio thread | no render/process/play path touched; the only new call site runs in the `SetupDialog` constructor on the GUI thread | `openOnOfferedBackend` is GUI-only | n/a |
| supported platforms | Windows/macOS builds do not define `LMMS_HAVE_OSS`/`SNDIO`/`SOUNDIO`, so their selectors were already free of these names; the removed blocks are the only thing deleted and the remaining `#ifdef`s are untouched | read-only review; the ALSA/JACK/etc. blocks in the same function are unchanged | verified by reading |

## Commands and exit codes

Where the logs are: round 1's files are in the round-1 run folder (`...34b5e30a245f.r1/logs`, names such as
`build-1-red.log`); round 2's are in the round-2 folder (`...34b5e30a245f.r2/logs`, names such as `test-red.log`).
Round 1 was run in the previous session and its logs are on disk; every round-2 command below was run in this
session and its exit code was read here. `logs/commands.txt` (round 2) lists them in one place.

RED — the test exists, the product code is untouched:

- `cmake --build build --target AudioOutputStatusBoxTest -j4` -> **EXIT=0** (`logs/build-1-red.log`)
- `cd build/tests && ctest -R AudioOutputStatusBoxTest --output-on-failure` -> **EXIT=8**
  (`logs/test-1-red.log`: `FAIL! : theInterfaceSelectorsOfferNoRetiredBackend ... (OSS (Open Sound System))`,
  `FAIL! : aSavedRetiredBackendOpensOnAChoiceThisBuildOffers ... (OSS (Open Sound System))`, `Totals: 7 passed, 2 failed`)

GREEN:

- `cmake --build build --target AudioOutputStatusBoxTest -j4` -> **EXIT=0** (`logs/build-2-green.log`)
- `cd build/tests && ctest -R AudioOutputStatusBoxTest --output-on-failure` -> **EXIT=0** (`logs/test-2-green.log`)
- `cd build/tests && ./AudioOutputStatusBoxTest` -> **EXIT=0**, `Totals: 9 passed, 0 failed, 0 skipped`
  (`logs/test-3-green-direct.log`)

Siblings — every other test that builds the real `SetupDialog` (`AccessibilityWalkTest`, `MainWindowTest`,
`TrackAddRoutingTest`, `UpdateCheckHiddenTest`, `UpdateCheckWindowsTest`, plus this one):

- `cmake --build build --target ... -j4` -> **EXIT=0** (`logs/build-3-family.log`)
- `ctest -R 'AudioOutputStatusBoxTest|AccessibilityWalkTest|MainWindowTest|TrackAddRoutingTest|UpdateCheckHiddenTest|UpdateCheckWindowsTest' --output-on-failure` -> **EXIT=0**, 6/6 passed (`logs/test-4-family.log`)
- `cmake --build build --target zene -j4` -> **EXIT=0** (`logs/build-4-zene.log`)

Round 2 - the test file changed (the capture seam and the tab drive), so the red/green proof was run again, and the
product change is now committed, so the patch is taken from the branch:

- `git diff HEAD~1 HEAD -- src/gui/modals/SetupDialog.cpp > logs/fix.patch` -> **EXIT=0** (126 lines)
- `git apply -R logs/fix.patch` -> **EXIT=0**
- `cmake --build build --target AudioOutputStatusBoxTest -j4` -> **EXIT=0** (`logs/build-before.log`)
- `cd build/tests && ctest -R AudioOutputStatusBoxTest --output-on-failure` -> **EXIT=8** (`logs/test-red.log`)
- `cd build/tests && ZENE_GUI_SHOT_DIR=<logs>/gui-before ./AudioOutputStatusBoxTest` -> **EXIT=2**
  (`logs/test-before.log`: 2 failed, and the captures above show the retired entries)
- `git apply logs/fix.patch` -> **EXIT=0**
- `cmake --build build --target AudioOutputStatusBoxTest zene -j4` -> **EXIT=0** (`logs/build-after.log`)
- `cd build/tests && ctest -R AudioOutputStatusBoxTest --output-on-failure` -> **EXIT=0** (`logs/test-green.log`)
- `cd build/tests && ZENE_GUI_SHOT_DIR=<logs>/gui-after ./AudioOutputStatusBoxTest` -> **EXIT=0**
  (`logs/test-after.log`)
- `bash logs/gui-selector-driver.sh <worktree> <logs>/gui-selectors` -> **EXIT=0**
  (`logs/test-selector-driver.log`: `Totals: 9 passed, 0 failed`, the six files written, both choice lists printed)
- `cd build/tests && ctest -R 'AudioOutputStatusBoxTest|AccessibilityWalkTest|MainWindowTest|TrackAddRoutingTest|UpdateCheckHiddenTest|UpdateCheckWindowsTest' --output-on-failure` -> **EXIT=0**, 6/6 (`logs/test-family.log`)
- the control-socket driver -> **EXIT=0** (`logs/gui-harness.log`)
- `PYTHONPATH=<lizard> python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> **EXIT=0**,
  eight rows PASS (`logs/gates-1.log`)

One build and one run failed while I was writing the evidence code, both in the test only and both recorded:
`logs/build-1.log` (**EXIT=2**: the popup's view needs `<QAbstractItemView>`) and `logs/test-capture-1.log`
(**EXIT=1**: an icon tab keeps its caption as tooltip and accessible name, not as the button text -
`TabBar::addTab` with `_text_is_tooltip`), after which `logs/test-capture-2.log` wrote the six files. A third
attempt failed because the capture directory did not exist yet (its log was overwritten by the fixed run; the test
now creates the directory with `QDir::mkpath`), so that intermediate state is described, not claimed from a log.

GUI harness (the changed entry point, `window.settings`, driven through `tests/control_socket_harness.py` on the
real `build/zene`, offscreen; round 1 log `logs/gui-harness-1.log`, round 2 `logs/gui-harness.log`):

- `cd tests && PYTHONPATH=. QT_QPA_PLATFORM=offscreen python3 <logs>/gui-settings-driver.py ../build/zene <logs>` ->
  **EXIT=0** (`logs/gui-harness.log`): `audioengine/audiodev` was `OSS (Open Sound System)` before (and the
  instance log shows `the configured audio device 'OSS (Open Sound System)' could not be opened; the engine is
  running with 'Dummy (no sound output)'`), `window.settings -> {"shown": true}`, and after it the config holds
  `Dummy (no sound output)` / `Dummy (no MIDI support)`. Screenshot: `logs/settings-dialog.png`, 640x455,
  sha256 `2690d3db4576b5f0b2c3dffab07070af44a489e54c140e7542aee0c216a577d2` - the dialog as the application opens
  it (General page); the Audio and MIDI pages are the captures in "Round 2" above.

Step 4b — prove the test catches the bug:

- `git diff -- src/gui/modals/SetupDialog.cpp > logs/fix.patch` -> **EXIT=0**
  (sha256 `53d09d7c3e4198e13643f32512a193a4d169d9ed93923fba0603da84daef6283`)
- `git apply -R logs/fix.patch` -> **EXIT=0**
- rebuild `AudioOutputStatusBoxTest` -> **EXIT=0** (`logs/build-5-red4b.log`)
- `ctest -R AudioOutputStatusBoxTest` -> **EXIT=8** (`logs/test-5-red4b.log`: the selector held
  `ALSA,Dummy,JACK,OSS,PortAudio,PulseAudio,SDL,sndio`; both new cases FAIL)
- `git apply logs/fix.patch` -> **EXIT=0**
- rebuild `AudioOutputStatusBoxTest zene` -> **EXIT=0** (`logs/build-6-green4b.log`)
- `ctest -R AudioOutputStatusBoxTest` -> **EXIT=0** (`logs/test-6-green4b.log`)

Gates:

- `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> **EXIT=0**, all eight rows PASS
  (`logs/gates-1.log`)
- the same with `PYTHONPATH` pointing at a `lizard` install -> **EXIT=0**, all eight rows PASS (`logs/gates-2.log`);
  this is the run whose complexity/file-length rows actually executed (the tool was missing on this box, so I
  installed `lizard` into the run's own tmp dir; no gate file, baseline or limit was touched).

## Self-check

- **Round-1 send-back ("the capture shows the General tab").** Addressed in "Round 2" above: the same real dialog is
  driven to its Audio and MIDI pages by clicking the tab buttons, each selector's list is opened and rendered, and
  both runs (fix reverted / fix in place) are shown side by side with the choice texts; the one-command driver is
  `logs/gui-selector-driver.sh` (**EXIT=0**). The manifest now carries those four PNGs with their sha256 values.
- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes, twice: the
  round-1 pair (uncommitted product change) `git apply -R logs/fix.patch` -> rebuild -> `ctest` **EXIT=8**
  (`test-5-red4b.log`), `git apply logs/fix.patch` -> rebuild -> `ctest` **EXIT=0** (`test-6-green4b.log`), and the
  round-2 pair (the product change is committed now, so the patch comes from the branch) in "Round 2 - ...":
  `git diff HEAD~1 HEAD -- src/gui/modals/SetupDialog.cpp > logs/fix.patch`, `git apply -R` -> **EXIT=0**,
  rebuild **EXIT=0**, `ctest` **EXIT=8** (`logs/test-red.log`), `git apply` -> **EXIT=0**, rebuild **EXIT=0**,
  `ctest` **EXIT=0** (`logs/test-green.log`). The pre-fix failure names the real defect:
  `'offersOnlySupportedAudioBackends(audio)' returned FALSE. (ALSA...,OSS (Open Sound System),...,sndio)`, and the
  pre-fix captures show the same two names in the open list.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It builds the real `SetupDialog` over the real
  `GuiApplication` (`guitest::startGui` with a throwaway `QTemporaryDir` home and `audiodev="Dummy (no sound output)"`)
  and reads the two `QComboBox` item texts. No timer, no `QTest::qWait`, no thread; the only inputs are the config
  values the test sets with `ConfigManager::setValue` (injected values) and the build's own feature flags. The MIDI
  comparison uses `Engine::audioEngine()->midiClientName()`, which the engine resolves to the Dummy client in this
  environment (no ALSA/JACK/OSS MIDI device), and the selector must offer it — the assertion fails loudly if a host
  ever runs a client the list cannot offer, rather than silently passing. The evidence capture is behind
  `ZENE_GUI_SHOT_DIR` (injected path, unset in a normal run, so nothing is written and no check is added); it drains
  the event queue with `QCoreApplication::processEvents()` after the click and after the popup, never sleeps, and
  renders deterministic pixels — the two capture runs of the same tree produced identical sha256 values.
- **The fix is at the cause and complete: every caller and sibling checked.** The cause was registration, and all six
  registrations plus their includes are gone. Siblings: the non-GUI layers that still know the backends
  (`AudioEngine::initAudioDev`, `AudioEngine::tryMidiClients`, `audio.device_list`'s candidate list) describe what the
  *engine* can build, which is unchanged on this branch and therefore consistent with itself; every GUI reference is
  gone (`multi_grep` under `src/gui/`: 0 matches). Callers of the changed constructor (`window.settings` in
  `src/gui/ControlCommandsShell.cpp:130-152`, `MainWindow.cpp:647`, and the six tests) all still pass.
- **No collateral damage.** Projects (`.mmp`), the undo journal and the save path are not touched — the dialog writes
  only `audioengine/audiodev` and `audioengine/mididev` in the config, the same two keys it wrote before, and only in
  the paths that already wrote them. No limit or check was added. The live harness run shows a pre-existing config
  still loads and is read (`settings.get` returned the stale `OSS (Open Sound System)`), then is migrated to a backend
  the build offers. The old-project / saved-data guarantee holds by construction: no `src/core/Song*`,
  `*Record*`, `*Undo*`, `*Transport*`, `Take*` or `AudioEngine*` file changed.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED, with the pre-fix line numbers
  and the RED output in "Decision" above.

## Other findings (not fixed here)

- `src/core/ControlCommandsSettings.cpp:112` `audioDeviceCandidates()` still names `OSS (Open Sound System)`, `sndio`
  and `soundio` for `audio.device_list`. On this branch that is honest — `AudioEngine::isAudioDevNameValid` still
  knows and can start those backends — so it belongs to the Q050-479 removal, not to the dialog's choice list.
- The backends themselves are still in the tree (`src/core/audio/AudioOss.cpp`, `AudioSndio.cpp`, `AudioSoundIo.cpp`,
  `src/core/midi/Midi{AlsaRaw,Oss,Sndio}.cpp`, `AudioEngine.cpp:2214/2232/2274`, CMake options, docs). Their removal
  is on `feat/050-Q050-479-oc` (`a21fc0477b`) and is a feature, not this fix; until it lands, a config naming one of
  them still *starts* that backend, which the dialog now reports and replaces with an offered choice.
- `lizard` (the complexity gate's tool) is not installed on this box, and `~/.local` is read-only, so the gate's own
  advice (`pip install lizard`) cannot be followed in place; I installed it into the run's tmp dir for the gate run.
