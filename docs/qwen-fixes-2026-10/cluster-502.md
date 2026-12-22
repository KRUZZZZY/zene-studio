FIXED

# Cluster 502 — Headless control-socket startup still constructs the GUI

## Verdict

REAL, fixed. `--control-socket` was invisible to the first argument scan in
`src/core/main.cpp`, which chooses the application type (`coreOnly` →
`QCoreApplication`, otherwise `gui::MainApplication`, a `QApplication`) before
the second scan parses the socket option. On a Linux machine with no display
(`DISPLAY` and `WAYLAND_DISPLAY` unset, no displayless Qt platform named),
constructing that `QApplication` on the xcb/wayland platform aborts before
the control socket is ever listened on.

## Evidence

Before the fix, this session measured (log `repro-1.log`):

```
env -u QT_QPA_PLATFORM -u DISPLAY -u WAYLAND_DISPLAY HOME=... XDG_CONFIG_HOME=... XDG_DATA_HOME=...
  timeout 15 ./build/zene --config <tmp>/lmmsrc.xml --control-socket <tmp>/zene.sock
EXIT=134
```

The process aborted and no socket file was created in the temp directory.

Code evidence (line numbers after the fix):

- First scan now records the socket option and consumes its path:
  `src/core/main.cpp:660`.
- The headless decision runs before the application is constructed and
  before the scale/platform startup steps that are skipped for `coreOnly`:
  `src/core/main.cpp:828` (`controlSocketStartsHeadless`), setting
  `headlessControlSocket = true` and `coreOnly = true` at
  `src/core/main.cpp:830`; the application choice it governs is at
  `src/core/main.cpp:848`.
- The pure decision: `src/core/UnattendedRun.cpp:129`
  (`decideControlSocketHeadless`, declared `include/UnattendedRun.h:85`):
  headless iff the socket was given, no displayless platform
  (offscreen/minimal/vnc, alone or in a fallback list) is named by
  `QT_QPA_PLATFORM` or `-platform`, and neither `DISPLAY` nor
  `WAYLAND_DISPLAY` is set. Inputs are gathered in
  `src/core/UnattendedRun.cpp:99` (`currentControlSocketStartup`, skipping
  the socket path as a value). On Windows/macOS the wrapper
  (`src/core/UnattendedRun.cpp:142`) returns false: there a GUI needs no
  display environment, and a visible GUI started with `--control-socket`
  stays visible.
- Dispatch: a new branch at `src/core/main.cpp:1766`, after the render and
  `--run-script` branches (so those keep precedence where they already set
  `coreOnly`) and before the GUI branch. It runs `Engine::init( true )`
  (Dummy audio/MIDI devices, the render path's choice,
  `src/core/AudioEngine.cpp:802-806`) and
  `loadHeadlessControlProject` (`src/core/main.cpp:507`): an explicit
  project file loads as in the script branch; `--import` imports
  (`ImportFilter::import` already suppresses its failure box in an
  unattended run, `src/core/ImportFilter.cpp:66`); otherwise the recovery
  file this session owns is recovered without a prompt — the GUI branch's
  own unattended default, via the same pure
  `ProjectRecovery::decideRecovery` — else a new project from the template.
  The GUI's "open last project" preference is deliberately not read here:
  a socket instance starts the project it was asked for, deterministically
  (stated in the helper's comment).

Interface commands in a GUI-less instance refuse typed through their own
guards, e.g. `window.screenshot` returns `noInterface`
(`src/gui/ControlCommandsShell.cpp:407`, `src/gui/ControlGuiSupport.cpp:45`),
which the end-to-end test asserts (`kind == "requires"`, instance still
alive afterwards).

## Test matrix

- Normal path with a display: `DISPLAY`/`WAYLAND_DISPLAY` set → decision
  false (unit test). No real compositor exists on this box to run the
  visible-GUI variant end to end; the offscreen scenarios below are its
  proxy (a GUI that starts, with a working `window.screenshot`).
- Failure (the bug): socket only, display environment stripped → headless
  core instance; socket answers ping `engine_ready`, `project.get_state`,
  `mixer.get_state`; `window.screenshot` refused typed; `control.quit`
  exits 0. Without the fix the process aborts (exit -6) before the socket
  exists.
- Exhaustion/reconfiguration: socket given twice (last path wins in stage
  two, decision unchanged); socket combined with render/`--run-script`
  (already `coreOnly`, dispatch precedence unchanged); `-platform
  offscreen` and `-platform=offscreen` argv forms; the socket path itself
  reading like `-platform` (consumed as a value, unit-tested);
  `QT_QPA_PLATFORM=xcb;offscreen` fallback list named displayless →
  GUI kept.
- Audio thread: untouched. No allocation/lock/log added on any audio or
  render path; `Engine::init(true)` runs once on the main thread at
  startup, exactly as render/`--run-script` already do.
- Undo/commands: no command added, removed or re-registered; the registry
  and its snapshot are untouched.
- Platforms: the end-to-end test is registered on Linux only (the
  decision reads X11/Wayland environment); the pure decision is tested on
  every platform, and the process-level case is compiled out on
  Windows/macOS instead of skipped (no skip macro anywhere).

## Commands run (all output in the run's log folder)

RED (python end-to-end first, before any product change):

- `cmake --build build --target zene > logs/build-1.log 2>&1` → EXIT=0
- `ctest -R ControlHeadlessSocket --output-on-failure > logs/test-red-1.log 2>&1`
  (from `build/tests`) → EXIT=8. `no-display: socket connectable FAILED
  instance exited (code -6)`; both offscreen guard scenarios passed.

GREEN:

- `cmake --build build --target zene UnattendedRunTest -j4 > logs/build-2.log 2>&1`
  → EXIT=2 (the test target did not exist until the reconfigure that this
  build triggered; `zene` itself built). Then
  `cmake --build build --target PluginWindowPlatformTest > logs/build-3.log 2>&1`
  → EXIT=0 and
  `cmake --build build --target UnattendedRunTest -j4 > logs/build-4.log 2>&1`
  → EXIT=0.
- `ctest -R 'UnattendedRunTest|ControlHeadlessSocket' --output-on-failure > logs/test-green-1.log 2>&1`
  → EXIT=0 (both passed).
- Family: `ctest -R 'PluginWindowPlatformTest|ControlSocketIntegration|ControlBusCommands' --output-on-failure > logs/test-family-1.log 2>&1`
  → EXIT=8: `PluginWindowPlatformTest` passed, `ControlBusCommands`
  passed, `ControlSocketIntegration` failed with
  `plugin.list is not broken down by format: {'ladspa': 10}` — a
  build-tree plugin-availability gap. The identical failure on the
  reverted (pre-fix) binary below proves it is not collateral damage
  from this change.

Step 4b (revert the product patch, rebuild, must fail; restore, must pass):

- `git diff -- src/core/main.cpp src/core/UnattendedRun.cpp include/UnattendedRun.h > logs/fix.patch && git apply -R logs/fix.patch`
  → succeeded (printed `REVERT_OK`).
- `cmake --build build --target zene -j4 > logs/build-5-reverted.log 2>&1` → EXIT=0
- `ctest -R ControlHeadlessSocket --output-on-failure > logs/test-4b-red.log 2>&1`
  → EXIT=8 (`instance exited (code -6)` again).
- `ctest -R ControlSocketIntegration --output-on-failure > logs/test-4b-integration-reverted.log 2>&1`
  → EXIT=8 with the identical `plugin.list` line.
- `cmake --build build --target UnattendedRunTest -j4 > logs/build-6-reverted-unit.log 2>&1`
  → EXIT=2: the unit test references the new API, so without the header
  change it does not compile. The python end-to-end above is the clean
  run-level RED/GREEN pair; this is recorded as-is rather than dressed up.
- `git apply logs/fix.patch` → succeeded (`APPLY_OK`).
- `cmake --build build --target zene UnattendedRunTest -j4 > logs/build-7-restored.log 2>&1`
  → EXIT=0
- `ctest -R 'UnattendedRunTest|ControlHeadlessSocket' --output-on-failure > logs/test-4b-green.log 2>&1`
  → EXIT=0 (both passed).

Registration: `tests/control-headless-socket.py` and
`tests/src/core/UnattendedRunTest.cpp` are new fork files
(`tests/fork-sources.txt`, the C++ test also in `tests/all-sources.txt`);
`src/core/main.cpp` and `tests/CMakeLists.txt` are inherited files changed
here (`tests/upstream-modifications.txt`). `include/UnattendedRun.h` /
`src/core/UnattendedRun.cpp` were already fork-new files.

## Other findings

- `dump`/`compress`/`upgrade`/`makebundle` on a no-display Linux machine
  (no `QT_QPA_PLATFORM`) hit the same `QApplication` construction and
  abort before stage two. They are outside this finding's scope (the
  socket start is the reported case) and were left unchanged; making
  them core-only under the same no-display condition is a candidate
  follow-up, not done here.
- `hasDisplay()` (`src/core/UnattendedRun.cpp`, `platformHasNoDisplay`)
  returns true for a `QCoreApplication` with no display environment, so
  in the new headless instance `requires: display` commands pass the
  registry gate and are refused by their handlers' own interface guards
  instead. Changing that predicate's meaning affects GUI-less test
  binaries broadly; left alone here and noted for a separate look.

Gates: `feature_check.py` run twice. The first run (`logs/feature-check-1.log`,
EXIT=1) failed only the two scope-manifest gates because the new test file
was untracked and the manifest recipe derives from `git ls-files`; after
staging the explicit paths it passes (`logs/feature-check-2.log`, EXIT=0):
fork-sources, all-sources-reproduce, no-upstream-regression,
check-namespace, no-tautology, doc-figures, complexity and file-length all
PASS, with no new complexity or file-length item in these files.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it.** Reverted (step 4b): `ctest -R ControlHeadlessSocket` →
  EXIT=8, `logs/test-4b-red.log` (`no-display: socket connectable FAILED
  instance exited (code -6)`). Restored: `ctest -R
  'UnattendedRunTest|ControlHeadlessSocket'` → EXIT=0,
  `logs/test-4b-green.log` (both passed). The unit test alone does not
  compile against the reverted header (EXIT=2, `logs/build-6-reverted-unit.log`),
  recorded above; the python end-to-end test is the clean run-level pair.
- **Deterministic: no wall-clock timing, sleeps or races.** The unit test
  drives the pure `decideControlSocketHeadless` with injected
  `ControlSocketStartup` values (no environment, no clock); the one
  process-level case saves/restores its three environment variables in a
  guard inside a single-threaded test binary. The end-to-end test strips
  `DISPLAY`/`WAYLAND_DISPLAY`/`QT_QPA_PLATFORM` from the child's
  environment itself, uses a temp home/config with the Dummy audio device,
  and asserts only bounded polls (socket connectable, ping ready, process
  exit) with deadlines — the shared harness's pattern — never a duration.
- **At the cause and complete; callers and siblings checked.** The cause
  is the first scan choosing `QApplication` before `--control-socket` is
  parsed; the decision now happens there (`src/core/main.cpp:660,828`).
  Siblings: render/`--run-script` keep dispatch precedence (verified by
  branch order at `src/core/main.cpp:1766` and existing `coreOnly` paths);
  an explicit displayless platform or a present display keeps the GUI
  (both end-to-end guard scenarios pass, `window.screenshot` succeeds);
  `--import` reuses `ImportFilter::import`'s unattended suppression;
  recovery mirrors the GUI branch's unattended default through the same
  `ProjectRecovery::decideRecovery`; Windows/macOS wrapper returns false
  so a visible socket GUI there is unchanged. No other caller of the new
  API exists (`main` only).
- **No collateral damage.** No project-format or saved-data change: the
  headless branch loads a named project with the same `loadProject` the
  script branch uses, imports the same way, or creates the same template
  project the GUI creates. The added condition can only fire when the
  socket was given, no display environment exists, and no displayless
  platform was named — callers that legitimately start a GUI through the
  socket (display present, or offscreen named) are untouched, proven by
  the two guard scenarios. Family evidence: `PluginWindowPlatformTest`
  and `ControlBusCommands` pass; `ControlSocketIntegration` fails
  identically with and without this change (`plugin.list` format
  breakdown, only ladspa built in this tree — `logs/test-family-1.log`
  vs `logs/test-4b-integration-reverted.log`). Additionally
  `ctest -R ControlCommandsSnapshot` → EXIT=0 (`logs/test-snapshot-1.log`),
  so the command surface/snapshot is unchanged.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the
  verdict is FIXED, with the measured abort-before-socket above
  (`logs/repro-1.log`, EXIT=134) and the code references in the Evidence
  section.
