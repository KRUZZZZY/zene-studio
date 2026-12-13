IMPLEMENTED

Q050-098 (L10, completion, member `R-interop-15`): "Linux users can load the documented yabridge-wrapped
VST3/CLAP combinations that pass validation." There was no yabridge support record: the matrix excluded the
bridge, README said there was no verified Wine/yabridge path, and the limitations page said a Windows-only VST
needing a bridge is not supported. This unit runs named bridge/Wine versions and pinned Windows plug-ins through
the real host over the control socket and publishes exactly those combinations, with load, editor, state and
audio as separate outcomes. Full record: `docs/050-features/Q050-098.md`.

## Acceptance

| # | Criterion | Test / command I ran | Result | Exit |
| --- | --- | --- | --- | --- |
| 1 | Test named yabridge versions and plug-ins through `plugin.load`; record load, editor, state and audio results | `python3 tests/yabridge_compat_matrix.py --zene build/zene --probe build/tests/PluginCompatEditorProbe --root /tmp/zene-yb098 --fetch /tmp/zene-yb098/pkgs --display :99 --display-note "Xvnc :99 1280x800x24 (virtual X server, software rendering)" --out docs/plugin-compat/results-yabridge-linux-x86_64.json` (log `yabridge-run-2.log`) | yabridge **5.1.1**, Wine **11.22**, CachyOS x86_64; 6 pinned Windows plug-ins (Dragonfly Room Reverb, DPF Nekobi, DPF 3 Band EQ - each VST3 and CLAP), fresh instance each, default `~/.vst3/yabridge` + `~/.clap/yabridge` folders (no `plugin.paths_set`): **all 6 rows listed/load/editor/state/audio = pass**, with state-restoration counts and byte sizes and audio peak/RMS in the committed results (e.g. CLAP Nekobi: 151040 frames @44100, peak 0.0631) | 0 |
| 1 | (same, reproduced) | same runner `--only yb-clap-nekobi --baseline docs/plugin-compat/results-yabridge-linux-x86_64.json` (log `yabridge-baseline-nekobi.log`) | `yb-clap-nekobi` re-measured: all five steps pass, `0 case(s) changed, 0 regression(s)` | 0 |
| 1 | Editor step is measurable for a bridged plug-in | `PluginCompatEditorProbe` before/after the `ZENE_COMPAT_PROBE_HOME` change (logs `editor-probe1.log` / `editor-probe2.log`) | before: `listed:false`, editor `not_run` ("Could not find 'libyabridge-vst3.so'" - the probe's throwaway HOME hid the bridge); after: `listed:true`, editor `pass` ("opened, drew for one second, closed") | n/a (probe prints the cell; shell exit 0 both) |
| 2 | Publish only combinations actually exercised; include the compatibility matrix result | `python3 tests/plugin-compat-matrix-gate.py` and ctest `PluginCompatMatrixGate` (log `ctest-1.log`); rendered page section in `docs/PLUGIN-COMPATIBILITY.md` | gate PASS: one row per pinned subject, bridge package pinned, binary hashes match, run record names yabridge/Wine versions, every audio pass carries a measured peak, page byte-for-byte the render of the results. Only the six exercised combinations are published | 0 |
| 2 | Gate fails without the slice (red/green) | gate with `yabridge-subjects.json` + `results-yabridge-linux-x86_64.json` moved away, then restored (logs `gate-red.log` / `gate-green.log`) | red: `FAIL: the yabridge matrix files are missing...` + page mismatch, exit **1**; green after restore, exit **0** | 1 / 0 |
| 1 | Round 2: bridged-home probe behaviour has a deterministic failing regression test | `python3 tests/yabridge_editor_probe_regression.py --probe build/tests/PluginCompatEditorProbe --home /tmp/zene-yb098/home --display :99` against the probe with only the `startGui()` bridged-home handling reversed+rebuilt, then restored+rebuilt (r2 logs `regression-red.log` / `regression-green-restored.log`) | red: exit **1**, `probe listed=False editor=not_run` (the round-1 probe printed exactly this cell with "3 passed, 0 failed"); green: exit **0**, `listed=True editor=pass`. The probe gained `ZENE_COMPAT_PROBE_REQUIRE` (unlisted/non-pass editor fails the QtTest); matrix drivers leave it unset. Full runner re-run after round-2 changes: all 6 rows pass, exit **0** under the tightened semantics (runner now exits 1 on any fail/not_run cell even without `--baseline`; log `yabridge-run-r2.log`, cells inspected, not just exit code) | 1 / 0 |

Supporting runs, all exit 0: `PluginCompatMatrixGateSelfTest`, `PluginFormatsDocsGate`,
`PluginFormatsDocsGateSelfTest`, `PluginCompatEditorProbe` ctests (5/5, `ctest-1.log`);
`feature_check.py` all gates PASS (`feature-check-2.log`, after declaring the two new data files in
`tests/upstream-modifications.txt` beside the native matrix's). The first full measurement run
(`yabridge-run-1.log`) is also on record: it caught two runner defects that the published run corrected -
the state round-trip's moved volume silencing CLAP Nekobi's later render (audio now runs first), and one
editor-probe crash that passed on immediate rerun (noted as a known limit, not hidden).

What changed: new runner `tests/yabridge_compat_matrix.py`; pinned data
`docs/plugin-compat/yabridge-subjects.json` + `results-yabridge-linux-x86_64.json`; the yabridge section of
`docs/PLUGIN-COMPATIBILITY.md` (generated by `tests/plugin_compat_page.py`, verified by the extended
`tests/plugin-compat-matrix-gate.py`); `ZENE_COMPAT_PROBE_HOME` in
`tests/src/gui/PluginCompatEditorProbe.cpp`; README / `docs/KNOWN-LIMITATIONS.md` / `data/manual/index.html`
now state the verified slice and the user setup. Native matrix rows and pins are untouched
(`git diff` on `results-linux-x86_64.json`/`subjects.json` is empty). No `src/` product code changed.

## Self-check

- **Each new/changed test fails without the change and passes with it.** Gate: with the yabridge data files
  reverted (moved away), `python3 tests/plugin-compat-matrix-gate.py` exits **1** (`gate-red.log`); restored,
  exits **0** (`gate-green.log`). Editor probe (round 2, the reviewer's point): the round-1 probe printed
  `listed:false` yet passed, so the probe gained `ZENE_COMPAT_PROBE_REQUIRE` and a driver
  (`tests/yabridge_editor_probe_regression.py`). With only the `startGui()` bridged-home handling reversed and
  the probe rebuilt, the driver exits **1** (`regression-red.log`: probe exit 1, `listed=False editor=not_run`);
  restored and rebuilt, exit **0** (`regression-green-restored.log`: `listed=True editor=pass`). The runner's
  own first run also red-lit two real defects (silent CLAP Nekobi audio after parameter moves; a probe crash)
  before the fixes - recorded in the feature doc, not edited away. Round 2 also caught (and fixed) a runner
  setup bug the new exit semantics exposed: a `--only` VST3 run left the CLAP folder uncreated because setup
  followed the selection; setup now syncs the full pinned set.
- **Every acceptance criterion proven by a test I ran.** Criterion 1: the full runner invocation above, exit 0,
  six rows x five steps in the committed results, plus the `--baseline` rerun of `yb-clap-nekobi`, exit 0.
  Criterion 2: `PluginCompatMatrixGate` ctest (in the 5-test ctest run, exit 0) and the direct gate run, exit 0,
  with the red/green reversal at 1/0. `PluginCompatMatrixGateSelfTest` exit 0 covers the gate's own red controls.
  Round 2 re-ran the full matrix (all cells inspected in the results, exit 0) and the ctest set (5/5, exit 0).
- **One undo step per edit; honest reversibility.** No new or changed command exists in this unit, so no new
  reversibility class was introduced and no existing one changed: the runner/probe only invoke existing
  commands (`plugin.list`, `plugin.load`, `plugin.param_get/set`, `plugin.state_save/load`,
  `plugin.editor_open/close`, `render.queue_add`) on throwaway instances whose state is discarded. Verified by
  `git diff --stat` against the base: no `src/core/Control*`, snapshot or reversibility-table file touched;
  hence also no snapshot regeneration or A16 histogram change was needed (checked: `feature_check.py` PASS,
  including its doc-figures and complexity gates).
- **Realtime (absolute).** Nothing added runs on the audio thread: the diff is Python test tooling, JSON data,
  docs, and one test-only C++ probe change (GUI-thread, in `tests/src/gui/`). No allocation, lock, wait, I/O or
  signal was added to any audio-path function - there is no audio-path change at all (submit_check's own scan
  PASSes this). Local TSan does not run on this box (per brief); race reasoning: the probe change only sets
  environment variables before the GUI application starts, on the test's main thread; no shared state is added.
- **Old projects load/render as before; new data round-trips.** No project or plug-in format changed and no
  `src/` code changed, so rendering is identical by construction; the native matrix's committed results/pins
  are byte-untouched (empty diff above). The new data round-trips through its own save/load: the runner writes
  `results-yabridge-linux-x86_64.json`, `plugin_compat_matrix.py --render` reads it back and regenerates the
  page, and the gate re-renders and byte-compares - all exit 0. Per-plug-in state round-trips are themselves
  measured steps (4/4 parameters restored in every row).
- **Completeness through the real user path and the agent path, with edge cases.** User path exercised as a
  user does it: Wine prefix + Windows plug-ins copied in, `yabridgectl add`/`sync`, wrappers found via the
  **default** search folders in a plain GUI-app instance (editor probe, no `plugin.paths_set`) - pass.
  Agent path: `plugin.list` -> `plugin.load` -> `plugin.param_*` / `plugin.state_*` / `render.queue_add` over
  the socket in fresh instances - pass. Edge cases actually tried: missing `XDG_RUNTIME_DIR` (bridge fails
  "File name too long" - documented in manual/page), long scratch path (same failure - runner refuses with a
  short-path message), throwaway-HOME hiding the bridge (probe fix above), parameters moved to extremes
  silencing a later render (runner order fix), a one-off probe crash (recorded as a known limit; a future
  crash records as that row's editor `fail`), and the Windows `3BandEQ.clap` reporting CLAP id
  `studio.kx.distrho.MVerb` (published as measured, with a note; not root-caused).
- **GUI test drives the visible control.** Honest scope: this unit adds no GUI control. The editor step drives
  the real GUI application (`GuiApplication`) and invokes the same registered `plugin.editor_open` /
  `plugin.editor_close` commands the GUI editor button dispatches, then asserts the editor was open - it does
  not synthesize a button click, and I do not claim otherwise. The button-to-command wiring itself is covered
  by the pre-existing `Vst3EditorTest`/`ClapHostTest` GUI tests (Q050-490, listed on the page's fixtures
  section), which this change does not touch. submit_check's WARN on this point is answered here rather than
  by adding a click the probe does not need.
- **Portability (Qt 5.15 / MSVC / macOS < 10.15).** The only C++ change is in a test: `qgetenv`/`QDir`/
  `qputenv` (all Qt 5+6), no Qt-6-only API (an early `qEnvironmentVariable(QString)` attempt failed this box's
  Qt 6 build and was replaced with `qgetenv`), no `small`/`near`/`far`/`interface`/`min`/`max` identifiers, no
  `std::filesystem`, no POSIX-only call. The Python runner is a Linux-only measurement tool by subject
  (Wine/yabridge are Linux-side); it checks `wine`/`wineboot` presence and fails with a named message rather
  than crashing obscurely, and it is not part of any hosted build. No `src/` change means hosted product
  builds are unaffected; the probe target is already registered for all platforms.
