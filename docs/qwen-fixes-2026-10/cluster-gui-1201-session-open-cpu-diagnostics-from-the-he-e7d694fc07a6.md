FALSE-POSITIVE

# gui-1201-session-open-cpu-diagnostics-from-the-he-e7d694fc07a6 - "CPU diagnostics report load; they do not control master level"

## Verdict
The CPU diagnostics dialog is read-only. The master peak above 0 dBFS in the sweep comes from the playing
project's own level, and it appears in many sweep uses that never open this dialog. No product code was changed.

## Evidence (code)
- `src/gui/shell/CpuDiagnosticsDialog.cpp:135-175` (`refresh()`) calls only `ControlRegistry::invoke("mixer.cpu_load")`
  and writes labels and table cells. `:202-223` (`open`/`showEvent`/`hideEvent`) shows the window and starts or
  stops a QTimer. `:225-236` adds a context-menu action. A search of the file for setValue/setMaster/volume found
  nothing, so there is no write path to any gain, fader or mixer model.
- `mixer.cpu_load`'s handler `cpuLoad()` (`src/core/ControlCommandsTrackLooks.cpp:237-253`) reads only const
  accessors (`dspLoad()`, `AudioEngine::cpuLoad()`, `latePeriods()`). Its description ends "Read-only"
  (`:296`), and the reversibility table lists it as `NotMutating`, "Nothing is written"
  (`src/core/ControlReversibilityTableW3Custom.cpp:60`).
- The mixer has no master limiter: a search of `src/core/Mixer.cpp` for limiter/Limiter/softClip/clamp found nothing.
  Master level is whatever the project's tracks sum to. Nothing in this dialog's contract promises or implements
  limiting, so the expected outcome "master stays at or under 0 dBFS" is a project-content property, not a
  property of opening this window.

## Evidence (measured, the finding's own sweep data)
`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-58/chunk-*/perf.jsonl`, the `meters`
field on samples with `playing: true`, grouped by `use` (columns: samples, max peak, samples clipped):
- `b-cpu-diagnostics-dialog` (chunk-07): 38 samples, peak 1.973, 38 clipped. The finding's 1.267 is its first playing sample.
- Uses that never open the dialog show the same clipping:
  - `a-session-view-clip-launch-grid` (chunk-01): 202, 1.676, 202 clipped
  - `a-piano-roll-note-entry` (chunk-01): 16, 1.402, 16 clipped
  - `a-loudness-meter-channel` (chunk-03): 6, 3.106, 6 clipped
  - `c-mixer-masking-report` (chunk-11): 39, 1.412, 39 clipped
  - `a-mixer-fader-and-meter` (chunk-14): 38, 1.299, 38 clipped
- Every playing sample in the dialog use is clipped, and the dialog sets nothing. The peak therefore tracks what
  is playing, not the dialog.
- During the dialog use the first 14 samples after `b-cpu-diagnostics-dialog` began have `playing: false` and no
  meters, so the dialog was open for those samples with no master peak at all. The peak appears only once playback starts.

## Not done / unverified
- I did not run a live GUI before/after comparison (open the dialog vs not, same project). The conclusion rests
  on the code read plus the sweep's own samples from other uses.
- No regression test was written: there is no defect to fail against.

## Commands run
No build or test was run (no product change). Evidence came from reading code with the fff tools and from
reading the sweep's perf.jsonl with `python3 -I` (read-only).

## Other findings
- Sweep projects clip the master (peak up to 3.1) during playback with default levels. If a master limiter or
  headroom is wanted, that is a separate feature request, not this dialog.

## Self-check
- Verdict backed by code (file:line) and measured data above.
- No test gained a skip; no test changed.
- No audio-thread, undo, or command-registry change; no files outside the report touched.
- Regression test fails without / passes with the change: not applicable. The verdict is FALSE-POSITIVE, there is no product change to revert, and no test was added (no exit codes to report).
- Test determinism: no test added, so nothing timing-dependent.
- Fix at the cause and complete: nothing was changed. The siblings that read `mixer.cpu_load` (`src/gui/WorkspaceMenus.cpp:159`, `src/gui/CommandListsCustom.cpp:64`) call the same read-only handler.
- No collateral damage: no code, saved data or limit was changed.
- Intended contract that shows the verdict: `src/gui/shell/CpuDiagnosticsDialog.cpp:137` (read-only invoke), `src/core/ControlCommandsTrackLooks.cpp:237-253,296` (const reads, "Read-only"), `src/core/ControlReversibilityTableW3Custom.cpp:60` (NotMutating).

Delegation: none. The work was reading about six code ranges and one data file, which was smaller than writing the requests, and no build or test run was needed.
