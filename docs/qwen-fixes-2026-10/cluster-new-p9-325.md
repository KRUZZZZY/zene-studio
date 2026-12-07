FALSE-POSITIVE

# Cluster new-p9-325: old oscilloscope buffers sized once from `framesPerPeriod()`

The finding says `m_points` (src/gui/widgets/Oscilloscope.cpp:45) and `m_buffer`
(src/gui/widgets/Oscilloscope.cpp:55-56) are sized once from the initial
`Engine::audioEngine()->framesPerPeriod()`, while `updateAudioBuffer`
(:80-81) and `paintEvent` (:168-169, :191-198) use the current period size, so
reconfiguring the audio device to a larger period while the widget is alive
overruns both arrays.

That trigger cannot occur in this codebase: the engine period is immutable
after construction, and changing the buffer size in settings is a
restart-required change that takes effect only with a new engine (and a new
widget). No product file was changed.

## Evidence

1. **The period size is written exactly once, in the engine constructor.**
   - `src/core/AudioEngine.cpp:487-491`: `m_framesPerAudioBuffer` is
     `std::clamp(config "audioengine/framesperaudiobuffer", MINIMUM_BUFFER_SIZE, MAXIMUM_BUFFER_SIZE)`
     and `m_framesPerPeriod(std::min(m_framesPerAudioBuffer, DEFAULT_BUFFER_SIZE))`.
   - `include/AudioEngine.h:76-78`: `MINIMUM_BUFFER_SIZE = 32`,
     `DEFAULT_BUFFER_SIZE = 256`, `MAXIMUM_BUFFER_SIZE = 4096`, so
     `framesPerPeriod()` is always in [32, 256].
   - A fff search for `m_framesPerPeriod =` / `m_framesPerPeriod=` /
     `m_framesPerAudioBuffer =` over `*.{cpp,h}` returns **0 matches**: there
     is no assignment outside the constructor initialiser. The member is a
     plain `f_cnt_t` at `include/AudioEngine.h:868`, and the only accessor is
     the const getter `framesPerPeriod()` at `include/AudioEngine.h:539`.
     There is no setter.
   - Every other product hit for `m_framesPerPeriod` is a read in
     `src/core/AudioEngine.cpp` (:546-549, :857, :921-922, :1129).

2. **No reconfiguration path changes the period while the widget lives.**
   - Device switching, `AudioEngine::setAudioDevice`
     (`src/core/AudioEngine.cpp:1422-1432`), stops processing, swaps the
     device and emits `qualitySettingsChanged()` / `sampleRateChanged()`. It
     does not touch `m_framesPerPeriod` or `m_framesPerAudioBuffer`.
   - Changing the buffer size in the setup dialog only writes the config
     value (`src/gui/modals/SetupDialog.cpp:1111-1112`), which is read once,
     in the constructor initialiser above. The slider explicitly shows the
     restart warning: `connect(m_bufferSizeSlider, ..., SLOT(showRestartWarning()))`
     at `src/gui/modals/SetupDialog.cpp:673-676` (label at :960-963, "Some
     changes require restarting."). A larger period therefore only appears
     after an app restart, with a freshly constructed engine and widget.
   - The engine itself is created once (`s_audioEngine = new AudioEngine(renderOnly)`,
     `src/core/Engine.cpp:72`) and deleted once (`src/core/Engine.cpp:121`).
     Oscilloscope re-reads `Engine::audioEngine()` at every use
     (`src/gui/widgets/Oscilloscope.cpp:45, :55, :80, :164`), i.e. the same
     single instance for the widget's lifetime in the app.

3. **All four sizes are the same constant value.** The constructor allocates
   `m_points` and `m_buffer` with `framesPerPeriod()`; `updateAudioBuffer`
   copies `framesPerPeriod()` frames (:80-81) out of the engine's output
   buffer, itself allocated with the same `m_framesPerPeriod`
   (`src/core/AudioEngine.cpp:547-548`, emitted at :1213); `paintEvent`
   indexes `m_buffer[frame]` / `m_points[frame]` for `frame < framesPerPeriod()`
   (:168-169, :191-198). Allocation size and every use size are equal by
   construction, because the value cannot change.

4. **Runtime observation.** `tests/src/core/PatcherCommandsTest.cpp:275`
   asserts `Engine::audioEngine()->framesPerPeriod() == 256` in setup; the
   test passes (see Commands). This matches the clamp in Evidence 1 with the
   default config.

5. **This is the intended, shared contract.** The engine allocates its own
   period-sized buffers once (`src/core/AudioEngine.cpp:546-549`, with the
   comment "allocated once, here, never on the render path") and the same
   once-sized invariant was already adjudicated for sibling period-sized
   scratch in cluster-new-p21-118 (`docs/qwen-fixes-2026-10/cluster-new-p21-118.md`)
   and cluster-new-p10-106. Resizing in `updateAudioBuffer`/`paintEvent`
   would guard against a state the engine's own buffers also assume away.

## Test matrix (written before concluding; no product edit)

| Path | Coverage |
| --- | --- |
| Normal: widget copies and paints at the engine period | Existing `PatcherCommandsTest` asserts the period is 256 and passes; the widget's own path is exercised by the running app build below |
| Failure: period grows while the widget is alive | Not reachable: no setter, no assignment, restart-required setting (Evidence 1-2) |
| Exhaustion / reconfiguration | Not reachable, same reason; a restart constructs a new widget sized from the new engine |
| Audio-thread constraints | No product change; nothing new on any thread. (`updateAudioBuffer` is a queued GUI-thread slot — the receiver is a `QWidget` and the signal is emitted from the render path at `src/core/AudioEngine.cpp:1213` — so even hypothetically, a resize would not be on the audio thread. Stated as Qt connection semantics, not separately tested.) |
| Platform build | `zene` and `PatcherCommandsTest` build on this Linux configuration (see below) |

Because no product code changed, step 4b (reverse-apply / RED-GREEN pair)
does not apply: there is no fix to revert, and any regression test would
have to drive the widget with a period the engine cannot produce.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-325.r1/logs`.
All commands run from the worktree unless noted; no output was piped for a
command whose exit code is reported.

| Evidence | Command | Result |
| --- | --- | --- |
| Build existing test that asserts the period | `cmake --build build --target PatcherCommandsTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` | EXIT=0 ("Built target PatcherCommandsTest") |
| Run it via ctest | `ctest -R '^PatcherCommandsTest$' --output-on-failure > .../test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0; 100% tests passed, 1 of 1 |
| Build the app (Oscilloscope.cpp compiles as-is) | `cmake --build build --target zene -j4 > .../build-2.log 2>&1; echo EXIT=$?` | EXIT=0 |
| Gates, first run (no changed files yet) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1; echo EXIT=$?` | EXIT=0; table shows PASS for fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length; `RESULT: PASS` |
| Gates, with this report present | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-2.log 2>&1; echo EXIT=$?` (re-run as `gates-3.log` after the final Self-check edits) | EXIT=0 both times; same 8-row PASS table (`RESULT: PASS`); header line confirms "1 changed files" |
| Completion check, pre-commit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-325 > .../submit-1.log 2>&1; echo EXIT=$?` | EXIT=1 before the commit, as expected: FAIL "commits on the branch" and FAIL "working tree clean" (the untracked report), PASS report / PASS claim-only tests / PASS gates; the 5 ASK items are answered in Self-check below |

## Self-check

- *Regression test fails without the fix and passes with it.* Not applicable:
  the verdict is FALSE-POSITIVE and no product file changed, so there is no
  fix to revert (step 4b does not apply). The existing test family passes
  (`ctest -R '^PatcherCommandsTest$'` EXIT=0, 1/1, `test-1.log`).
- *Deterministic (no timing, sleeps, races).* No new test was added. The
  cited existing test asserts a constant; no sleep/wait was introduced.
- *Fix at the cause; callers and siblings checked.* No fix was made. All
  reads/writes of `m_framesPerPeriod` in product code were enumerated
  (Evidence 1): one constructor write, reads only elsewhere, no setter.
  The reconfiguration paths (`setAudioDevice`, SetupDialog save) were checked
  and do not change the period (Evidence 2). Siblings sharing the
  once-sized-period contract were left unchanged (Evidence 5).
- *No collateral damage.* Only this report is added. No product code, saved
  data, limits or behaviour change; `zene` rebuilds clean (EXIT=0).
- *FALSE-POSITIVE evidence.* `src/core/AudioEngine.cpp:491` is the only
  write to `m_framesPerPeriod`; `include/AudioEngine.h:539` is a const
  getter with no setter; a `*.{cpp,h}` search for `m_framesPerPeriod =`
  returns 0 matches. `src/gui/modals/SetupDialog.cpp:673-676` ties a
  buffer-size change to the restart warning, and :1111-1112 only writes
  config. `src/gui/widgets/Oscilloscope.cpp:45,55-56` allocate with the
  same value the uses at :80-81 and :168-198 read.
- *Feature gates.* `feature_check.py` EXIT=0 with the full PASS table,
  run once with no changed files (`gates-1.log`) and once with this report
  present (`gates-2.log`, "1 changed files", `RESULT: PASS`).

## Other findings

- None in product code. The latent shape (allocate-from-`framesPerPeriod()`
  in a widget constructor) is safe only under the engine's immutable-period
  contract documented above; if a future change ever adds a live period
  resize to `AudioEngine`, every once-sized consumer (engine output buffers
  at `src/core/AudioEngine.cpp:546-549`, this widget, and the sibling
  effects cited in cluster-new-p21-118) would need revisiting together.
  That is a design precondition, not a defect in current code.
