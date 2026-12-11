FALSE-POSITIVE

# Cluster new-p20-67 — Stem tail bars can extend a ranged render past its requested end

Verdict: **FALSE-POSITIVE**. There is no product change and no product commit.

The claim was: "Stem export always passes `stemTailBars`, defaulting to 1, after the code has
enabled the requested render range … the default tail can extend the stems past the requested
end." The first half is true (the value is always passed); the consequence is not. The engine's
own ranged branch never adds the tail, and a real `exportstems` run with a range measured the
stems at exactly the requested span — 88,200 frames (one bar) short of where the claimed tail
would have put them.

## Evidence: the tail is added only on the branch a range does not take

| Location | What it shows |
| --- | --- |
| `src/core/main.cpp:1528-1533` | A CLI range is applied as `Timeline::setLoopPoints(range)` plus `Song::setRenderBetweenMarkers(true)` — the GUI's "render between loop markers" path, taken before the render manager exists (`main.cpp:1560-1613`). |
| `src/core/main.cpp:1611-1613` | The finding's line: `stemOptions.tailBars = stemTailBars;` — passed, but see below what consumes it. |
| `src/core/RenderManager.cpp:202` | `song->setExportTailBars(std::max(m_stemOptions.tailBars, 0));`. |
| `src/core/Song.cpp:1357-1363` | `if (m_renderBetweenMarkers) { … m_exportSongEnd = m_exportLoopEnd = timeline.loopEnd(); … }` — the range branch sets the end from the loop points and **ends there**. |
| `src/core/Song.cpp:1379-1380` | `if (!m_exportLoop) m_exportSongEnd += TimePos(m_exportTailBars, 0);` — inside the `else` at `Song.cpp:1364`, i.e. the whole-project branch only. |
| `src/core/Song.cpp:1037-1040` | `isExportDone()` is `!isExporting() || getPlayPos() >= m_exportSongEnd`; `src/core/ProjectRenderer.cpp:308` stops the render loop on it. |
| `include/RenderManager.h:43-48` | The option's own contract: bars rendered **past the project end**; a range has no project end to be past. |
| `git log -S'm_exportTailBars' --oneline -- src/core/Song.cpp` → `117068e767` | The tail was added when stem export landed; `m_renderBetweenMarkers` predates it (`b68c5ee5b5`, `4ff091fd6f`, …), so the tail has never been reachable from a ranged render. A ranged stem export was never wrong on this branch. |

## Evidence: measured, through the shipped binary

A project written by `tests/src/core/StemExportTestSupport.h` (`writeDemoProject`: 120 bpm, 4/4,
44.1 kHz, 6 bars of content, three sample tracks) exported with the real CLI. One bar = 88,200
frames; the range `--range-start 0 --range-end 384` is 2 bars = 176,400 frames.

| Run (`build/zene --allowroot exportstems demo.mmp -o <dir> -f wav …`) | 01_Bass.wav | 02_Pad.wav | 03_Lead.wav | Exit |
| --- | ---: | ---: | ---: | ---: |
| no range, no `--tail-bars` | 617,216 (6.998 bars) | 617,216 | 617,216 | 0 |
| `--range-start 0 --range-end 384` (the finding's case) | 176,384 (2.000 bars) | 176,384 | 176,384 | 0 |
| `--range-start 0 --range-end 384 --tail-bars 4` (control) | 176,384 (2.000 bars) | 176,384 | 176,384 | 0 |

The default whole-project export carries the documented one-bar tail (6 bars + 88,200 frames).
Both ranged runs are exactly the span, and `--tail-bars 4` changes nothing. The 16-frame
difference from 176,400 is the renderer's 256-frame period granularity *below* the range end
(689 periods = 176,384), not a tail above it: the claimed tail would have written 264,600 frames.

The same numbers came from the in-process path, which sets the range the way `main.cpp` does
(`setLoopPoints` + `setRenderBetweenMarkers(true)` on `Song`) and reads the rendered stems:
`STEM_EVIDENCE RANGE span_ticks=384 span_frames=176400 default_tail=176384 tail4=176384
bar=88200 period=256`. The measurement case was a temporary edit to
`tests/src/core/StemExportTest.cpp`; it was reverted (`git checkout -- tests/src/core/StemExportTest.cpp`)
because a test that passes without a product change proves nothing, and it is not in this commit.

## Caller and sibling audit

- `Song::setExportTailBars()` has exactly two callers: `src/core/RenderManager.cpp:202` (the
  stem batch) and `:216` (`endStemExport()` restores the default 1). Nothing else in `src/`,
  `include/` or `plugins/` writes it, so no second path can fold the tail into a range.
- Producers of `StemExportOptions::tailBars`: the CLI (`main.cpp:956` from `--tail-bars`),
  `render.stems` (`src/core/ControlCommandsRenderStems.cpp:105,145,181`), and the tests. The
  `render.stems` command has **no** range arguments (`tools/mcp-zene-control/zene_control/commands_snapshot.json`:
  its schema is `out`, `format`, `tail_bars`), so the CLI is the only surface where a range and
  a tail meet.
- Producers of a range: the CLI (`main.cpp:959-985,1364-1372,1528-1533`) and `render.render`'s
  `start_ticks`/`end_ticks` (`src/core/ControlCommandsProject.cpp:576`). `render.render` renders
  the whole project file and has never had a tail option, so the two features do not meet there.
- The whole-project render keeps its tail (measured above), so the fix this finding suggests —
  "set the stem tail to zero for ranged exports" — describes what the engine already does, and
  "reject the option combination" would change behaviour the finding does not show to be wrong
  (see Other findings).

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-67.r1/logs`.

| Command | Exit |
| --- | ---: |
| `cmake --build build --target StemExportTest -j4 > …/logs/build-1-measure.log 2>&1` | 0 |
| `cd build/tests && ./StemExportTest rangedStemExportMeasurement > …/logs/test-1-measure.log 2>&1` | 0 |
| `cd build/tests && STEM_EXPORT_KEEP_TMP=1 ./StemExportTest rangedStemExportMeasurement > …/logs/test-2-measure-keep.log 2>&1` | 0 |
| `build/zene --allowroot exportstems <demo>/demo.mmp -o …/tmp/cli-default -f wav > …/logs/cli-1-default.log 2>&1` | 0 |
| `build/zene --allowroot exportstems <demo>/demo.mmp -o …/tmp/cli-range -f wav --range-start 0 --range-end 384 > …/logs/cli-2-range.log 2>&1` | 0 |
| `build/zene --allowroot exportstems <demo>/demo.mmp -o …/tmp/cli-range-tail4 -f wav --range-start 0 --range-end 384 --tail-bars 4 > …/logs/cli-3-range-tail4.log 2>&1` | 0 |
| frame-count read of the three output directories (`python3`) `> …/logs/measure-3-cli-frames.log 2>&1` | 0 |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > …/logs/feature-check-1.log 2>&1` | 0 |
| `git checkout -- tests/src/core/StemExportTest.cpp` (revert the measurement case) | 0 |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > …/logs/feature-check-N.log 2>&1` (run after each commit; every run printed `RESULT: PASS` and `EXIT=0`, and the folder keeps them as `feature-check-1.log` upward) | 0 |
| `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p20-67 > …/logs/submit-check-N.log 2>&1` (run after the report commits; every run printed `RESULT: PASS - submit`, `EXIT=0`, kept as `submit-check-1.log` upward) | 0 |

There is no `fix.patch` red/green pair: no product file changed, so there is nothing to reverse
(`git diff -- src/ include/` is empty).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Not applicable and deliberately so: the verdict is FALSE-POSITIVE, no product file is touched
  (`git status --porcelain` is empty before the report commit, and the commits on this branch
  change this one report `.md` and nothing else: `git diff --name-only 34b5e30a2..HEAD` lists
  `docs/qwen-fixes-2026-10/cluster-new-p20-67.md`). Adding a test that passes without any change would prove nothing, and the brief's own
  rule ("a test that passes without the fix is a wrong test") forbids shipping it. The claim is
  instead disproved by the code path above and by the measured frames (`measure-3-cli-frames.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.**
  No test was added. The measurement reads WAV header lengths from finish-rendered files; it has
  no timing element, and the off-line renderer is deterministic here (`DeterministicRenderScope`, `src/core/ProjectRenderer.cpp:91-105,290-291`).
  The in-process run and the CLI run agree exactly (176,384 frames each).
- **The fix is at the cause and complete: every caller and sibling checked.**
  There is no fix; the audit above lists every writer of `setExportTailBars` (2 callers), every
  producer of `tailBars` (CLI, `render.stems`, tests), every producer of a render range (CLI,
  `render.render`) and the sibling commands' schemas. None of them can reach the tail from a
  ranged render.
- **No collateral damage: old projects and saved data still load, and no new limit rejects a
  legitimate caller.** Nothing changed, so nothing can regress. The measured whole-project export
  (617,216 frames, tail present) is the pre-existing behaviour, unchanged.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** `src/core/Song.cpp:1357-1363` (range branch sets the end and stops)
  versus `src/core/Song.cpp:1379-1380` (the tail is added in the `else` branch only), reached
  from `src/core/main.cpp:1528-1533` → `src/core/RenderManager.cpp:202`; the contract in
  `include/RenderManager.h:43-48` (a tail is "past the project end"); and the measured output in
  `measure-3-cli-frames.log`.

## Other findings

- **`--tail-bars` is silently accepted and ignored when a render range is given.** Both ranged
  CLI runs exited 0 and wrote byte-length-identical stems whether the option was absent or
  `4` (`cli-2-range.log`, `cli-3-range-tail4.log`). The output is correct, so this is not the
  reported defect and is not fixed here: refusing the combination would be a CLI contract change
  outside this finding's scope, and the sibling precedent (`cluster-new-p10-208-port`, which
  refuses `--tail-bars` outside `exportstems`) shows where such a refusal belongs if a future
  finding asks for it.
- The finding's `where:` line (`src/core/main.cpp:~1760`) now holds the recovery-file dialog;
  the range code is at `main.cpp:1528-1533` and the stem options at `main.cpp:1611-1613`.
