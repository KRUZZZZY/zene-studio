# Serve mode: the engine as a process of its own

`zene --engine --control-socket <path> [project.mmpz | --import <file>]`

Runs the engine with the control server and an event loop and nothing else: no `gui::GuiApplication`,
no main window, no widget. A front end in another process (the Rune UI, an agent, a script) is then the
only interface there is. Added by Q050-517 (Rune engine item E1). The Qt application is unchanged.

## What starts

| | Application (`zene`) | Serve mode (`zene --engine`) |
|---|---|---|
| Qt application object | `gui::MainApplication` (a `QApplication`) | `QCoreApplication` |
| Interface | `gui::GuiApplication`: main window and every editor | none |
| Engine | `Engine::init(false)`: configured audio and MIDI devices | the same |
| Control server | only with `--control-socket` | required; refused without it |
| Initial project | recovery prompt, project argument, `--import`, last project, or new | recovery (no prompt), project argument, `--import`, or new. It does not reopen the last project: a front end says what to open |
| Ends on | the window closing, `control.quit` | `control.quit`, SIGTERM, SIGINT |

`lmms::isEngineServe()` (`include/UnattendedRun.h`) is the one predicate. While it is true
`hasDisplay()` is false and `isUnattendedRun()` is true whatever the desktop offers, so:

- a command that declares `requires: display` is refused with the typed `requires` error by the
  registry's existing check, before its handler runs;
- `window.*` commands that need the main window answer `requires` ("this instance has no main
  window"); the ones that only read stored state (`window.layout_list`, `window.appearance`) answer.
  Since 2026-11-29 every command that needs the main window DECLARES it - `requires: ["interface"]` in
  `control.commands_list` (67 commands: the `window.*` views, `app.about`, `app.help`, `shortcuts.*`,
  `task.show`, the arranger's tool / zoom / nudge verbs, ...) - and the registry refuses it up front with
  the same message (`docs/050-features/RUNE-ENGINE-GAPS.md` section 6);
- no code path can open a dialog: every prompt in the core is already gated on `isUnattendedRun()`.

`control.ping` reports `interface`: `"none"` in serve mode, `"qt"` in the application.

Events a subscribed connection receives without polling (`events.subscribe`; interface events, no `seq`):
`transport` (`state` playing / paused / stopped, `recording`, `mode`, `ticks`; watched on the UI thread every
50 ms, never from the audio thread) and `take_landed` (`clip`, `track`, `frames`, `dropped_frames`, `lane`,
`recording_continues`), beside `plugin_editor`.

## Plug-in editors in serve mode (`--editors`, Q050-522)

`zene --engine --editors --control-socket <path>` asks for plug-in editor windows. A supervisor decides, not the
environment: plain `--engine` never constructs a GUI application object, whatever the desktop offers - byte for
byte the process above. With `--editors` the process constructs a `QApplication` instead of the
`QCoreApplication` when, and only when, there is a display editors can embed in; otherwise it starts core-only,
prints `engine: plug-in editors: off - <reason>` on stderr, and `control.ping` says so.

"A display editors can embed in" is `PluginWindowPlatform.h`'s rule: hosted editors (VST3, CLAP) embed only in X11
windows, so on Linux it is an X server answering on `DISPLAY`, reached through Qt's xcb platform (on a Wayland
desktop that is XWayland, as the application chooses at start-up). `engineserve::decideEditors()` is the pure
rule and `engineserve::x11DisplayReachable()` the probe (a connection to the display's socket, local or TCP; it
proves a server is there, not that it will authorise the process).

| Flags | Environment | Application object | `hasDisplay()` | `control.ping` |
|---|---|---|---|---|
| `--engine` | anything | `QCoreApplication` | false | `interface:"none"`, `editors:false`, `editors_reason` "... without --editors" |
| `--engine --editors` | `DISPLAY` answers, `QT_QPA_PLATFORM` unset (sets it to `xcb`) or `xcb` | `QApplication` (no main window, no other widget) | true | `interface:"none"`, `editors:true` |
| `--engine --editors` | `DISPLAY` unset, or no X server answers on it | `QCoreApplication` | false | `editors:false`, `editors_reason` "... DISPLAY is not set" / "no X server answers on DISPLAY=..." |
| `--engine --editors` | `QT_QPA_PLATFORM` names anything but xcb (`offscreen`, `wayland`, ...) | `QCoreApplication` | false | `editors:false`, the reason names the platform |
| `--engine --editors` | `-platform` on the command line | `QCoreApplication` | false | `editors:false`: choose the platform with `QT_QPA_PLATFORM=xcb` instead |
| `--engine --editors` | Windows, macOS | `QApplication` (unverified: Q050-524) | true | `editors:true` |
| `--editors` alone | - | none: exits 1 before any application exists | - | - |
| (application) | offscreen | `gui::MainApplication` | false | `interface:"qt"`, `editors:false`, the reason |

With editors, the process is still not the application: no `gui::GuiApplication`, no main window, and no window
but the editors themselves. `hasDisplay()` is true, so `requires: display` lets `plugin.editor_open` /
`plugin.editor_close` through; the other display commands are refused typed with no main window to open on -
`app.help` and `app.tour` (`requires`: "this instance has no main window"), `app.online_help` and
`telemetry.consent` (`requires: human`, as for every agent), `plugin.selected_editor_open` (no main window) - and so
are the `window.*` commands that need the main window, and `window.step_grid` (it would open a window of the
interface). The editor window shows the plug-in's own view only: the application's host header above it (bypass,
A/B, presets) opens forms and lists, which are interface the front end has instead. Closing the last editor does
not end the engine (`setQuitOnLastWindowClosed(false)`), and quitting with editors open closes them while their
`QApplication` still exists. `project.copy_tracks` then has a clipboard (the display's); in core-only serve mode it
answers "this instance has no clipboard", as before.

Editors take `parent` (a front end's window) and `on_top` on `plugin.editor_open`, report themselves through
`plugin.editor_get_state` and a `plugin_editor` event on a subscribed connection: see `PLUGIN-COMPATIBILITY.md`,
"Editors beside a front end's window".

## Quitting

- `control.quit` ends the process through the same path as in the application: exit code 0, the
  socket unlinked, the bounded last-resort guard armed and then cancelled.
- `control.quit {save:true}` saves the project before the process ends. In the application the main
  window's close event does that save; serve mode does it when the event loop winds down
  (`engineserve::saveOnQuit`). A save that fails is reported on stderr.
- SIGTERM and SIGINT are `control.quit {save:false}`. A supervisor needs no socket client to stop the
  engine cleanly.

## What the suite found

Running the existing control-socket suite with `--engine` found three defects, fixed with this mode:

- `project.import` of a MIDI file crashed (SIGSEGV): the importer built a `QProgressDialog` on the
  main window unconditionally. The dialog is now made only where there is an interface.
- A save dropped the timeline (loop points, punch region): only a process with a GUI wrote and read
  `<timeline>`. A served engine now writes and reads it; render and `--run-script` runs are unchanged.
- An audio device that could not open, and an unconfigured first start, were announced on stderr only
  by the main window. Serve mode prints the same lines.

It also answers `control.ping` while the engine starts (`engine_ready:false` with the reason), as the
application does.

## What serve mode does not do

- **Autosave.** The autosave timer belongs to `MainWindow`, so a served engine writes no
  `recover.mmp`. The front end must save. (It does recover a recovery file an application session
  left behind, without a prompt, as an unattended application start does.)
- **Plug-in editors, without `--editors`.** They are native windows and need a `QApplication` and a display;
  plain `--engine` refuses them typed. `--engine --editors` opens them (above).
- **Windows.** The flag is parsed on every platform, but SIGTERM handling and the tests are POSIX.
  Q050-524 owns the named-pipe transport and hosted runs on Windows and macOS.
- **A smaller binary.** It is the same executable, so the dynamic linker still maps QtWidgets and
  QtGui; no QtWidgets or QtGui *object* is constructed. The measurements below say what that buys.

## Tests

| Test | What it holds |
|---|---|
| `EngineServeTest` (`tests/src/core/EngineServeTest.cpp`) | the start refusals, the quit-time save rule, the no-display rule |
| `ControlEngineServe` (`tests/control-engine-serve.py`) | the real binary: ready with no display at all (and the application in the same environment is not), interface commands typed, edit/undo/save/open, `control.quit`, `save:true`, SIGTERM, the start refusal, a project argument |
| `ControlPluginEditorState` (`tests/control-plugin-editor-state.py`) | with no display: `--engine --editors` falls back to core-only and says why (offscreen, no `DISPLAY`), plain `--engine` reports `editors:false`, `--editors` alone is refused |
| `ControlPluginEditorParentX11` / `...KWin` (`tests/control-plugin-editor-parent.py`) | on a private X display the test starts (Xvnc; headless KWin + Xwayland): `--engine --editors` opens editors and no other window, the display commands refuse typed, editors parented to a foreign window, plain `--engine` on the same display stays core-only |
| `tests/serve-mode-suite.py <build>` (hosted: the `Serve-mode control suite` step of the linux job) | the whole control-socket suite again with `--engine` (`ZENE_HARNESS_ENGINE_SERVE=1`), minus the tests named with a reason in `tests/serve-mode-exclusions.txt`; `--audit` fails on an exclusion that is no longer needed |

## Measurements

`python3 tests/serve-mode-measure.py build/zene --runs 5` prints this table. The figures below are
from the commit that added this page; they are a measurement of one machine under load, not a budget.

| Mode | ready, s | resident, MB | threads | shared objects | Qt libraries mapped |
|---|---|---|---|---|---|
| offscreen application | 2.52 (2.46-2.54) | 269.30 (269.18-269.71) | 29.00 (29.00-29.00) | 450.00 (450.00-450.00) | libQt6Core, libQt6DBus, libQt6Gui, libQt6Network, libQt6Pdf, libQt6PrintSupport, libQt6Svg, libQt6Widgets, libQt6Xml |
| serve mode (--engine) | 0.33 (0.33-0.34) | 201.32 (200.97-201.50) | 22.00 (22.00-22.00) | 399.00 (399.00-399.00) | libQt6Core, libQt6DBus, libQt6Gui, libQt6Network, libQt6Svg, libQt6Widgets, libQt6Xml |

Median of 5 (min-max), 2026-11-28, RelWithDebInfo, Qt 6.12, Dummy audio device, load average about 10
on 20 threads.

With editors (Q050-522): `python3 tests/serve-mode-measure.py build/zene --runs 5 --editors` adds two rows on a
private headless Xvnc display the script starts and stops (no window is opened in either):

| Mode | ready, s | resident, MB | threads | shared objects |
|---|---|---|---|---|
| serve mode (--engine), private X display | 0.44 (0.38-0.59) | 181.39 (181.03-181.49) | 22 | 204 |
| serve mode with editors (--engine --editors), private X display | 0.62 (0.44-0.86) | 205.23 (203.84-205.62) | 24 | 276 |

Median of 5, 2026-11-28, load average about 30 on 20 threads (the same run measured plain `--engine` offscreen at
0.44 s and 181 MB). The editor-capable process costs about 24 MB and 0.2 s more before any editor opens: the
QApplication, Qt's xcb platform plug-in and, on this desktop, the platform theme plug-in it loads (it maps
QtQuick/Qml and QtWaylandClient, 72 more shared objects). Qt picks that theme plug-in from the environment
(here `XDG_CURRENT_DESKTOP=KDE`, inherited by the measured process; `QT_QPA_PLATFORMTHEME` overrides it), so a
supervisor that wants the smaller process can choose another theme for the engine. Phase 0 measured the offscreen application at 266 MB and 2.5 to 3.0 s on train 35.
Serve mode is ready about 2.2 s sooner and holds about 68 MB less; QtWidgets and QtGui stay mapped
because it is the same executable (see above).
