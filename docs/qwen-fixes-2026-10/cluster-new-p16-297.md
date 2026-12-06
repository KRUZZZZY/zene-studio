FALSE-POSITIVE

# Cluster new-p16-297 — the sample ramp's clip start offset sign

Verdict: **FALSE-POSITIVE**, one bug. `AutomationClip::writeBlockRamp()` already subtracts
`startTimeOffset()`, which is the convention of the per-tick path the audio thread actually renders
with. The path the finding quotes for the opposite sign, `AutomatableModel::globalAutomationValueAt()`,
has no callers in this tree, and its `+` came in with an upstream LMMS commit. The finding's own
proposed fix was built and measured here: it makes the ramp read the wrong part of an offset clip
(94 of 256 frames wrong in the probe below), i.e. it would introduce the defect it reports.

## The code, `file:line`

The clip's source mapping says "timeline → source subtracts the start and the slip"
(`include/Clip.h:442-456`, `Clip::sourceFrameAt` / `Clip::timelinePosAt`):

```
448:	const auto relative = timelinePos.getTicks() - m_startPosition.getTicks() - m_startTimeOffset.getTicks();
455:	return TimePos(static_cast<int>(m_startPosition.getTicks() + m_startTimeOffset.getTicks() + sourceFrame));
```

Both live automation read paths follow it — they subtract:

- `src/core/TrackContainer.cpp:581` — `collectAutomatedValues()`, the per-tick apply pass:
  `TimePos relTime = readTime - p->startPosition() - p->startTimeOffset();`
- `src/core/TrackContainer.cpp:477` — `applyRelativeClips()`, the trim clips: the same expression.
- `src/core/AutomationClip.cpp:1088` — `writeBlockRamp()`, the line the finding names (854 in the
  patrol's numbering): `const TimePos relStart = blockStart - startPosition() - startTimeOffset();`

So the ramp and the per-tick read compute the same clip-local tick for the same timeline position; the
sign is already the one the finding asks for.

The path with the other sign is dead inherited code:

- `src/core/AutomatableModel.cpp:1182` — `globalAutomationValueAt()`:
  `latestClip->valueAt(time - latestClip->startPosition() + latestClip->startTimeOffset())`.
- It has no callers. A search for `globalAutomationValueAt(` over the whole worktree returns only its
  definition (`src/core/AutomatableModel.cpp:1134`) and its declaration
  (`include/AutomatableModel.h:396`); nothing calls it, in core, GUI, tools or tests.
- Its `+` is upstream: `git log -1 -L1180,1184:src/core/AutomatableModel.cpp` reports
  `679f9b848e 2025-04-29 Add splitting (and resizing) to all types of clip (#7477)`, which changed
  `valueAt(time - startPosition)` into `valueAt(time - startPosition + startTimeOffset)`.
  `tests/QA-GATES.md:197` records `src/core/AutomatableModel.cpp` as an inherited file.

The offset is not inert data on an automation clip — it is saved (`src/core/AutomationClip.cpp:1222`),
loaded (`:1291`) and set by trimming the clip's left edge (`src/gui/clips/ClipView.cpp:1034`) — so the
convention matters, and it is the subtracting one everywhere the renderer reads.

## Measured: the two paths agree for an offset clip

A temporary probe (added to `tests/src/core/AutomationPreFirstValueTest.cpp`, run, then removed —
`git status` is clean afterwards) builds a Discrete clip with nodes at tick 0 (0.1) and tick 3 (0.9)
and `startTimeOffset()` = 8 ticks, then compares, over a 256-frame block, the ramp's per-frame value
with the per-tick value of the tick each frame falls in.

`logs/test-2.log`, unmodified product code, `EXIT=0`:

```
PROBE offset-per-tick rel2=0.100000 rel3=0.900000
PROBE offset-ramp knots=4 first=0.100000 last=0.900000
PROBE offset-ramp mismatches=0
PROBE offset-window per-tick=0.720000 ramp-knots=0 ramp-frame0=0.000000
```

The block starts at song tick 10 (clip-local tick 2, given start 0 and offset 8) and crosses the
tick-11 boundary, so a one-tick misplacement shows: 0 mismatching frames out of 256.

## The finding's fix, built and measured

`src/core/AutomationClip.cpp:1088` changed to the finding's `+ startTimeOffset()`, rebuilt
(`logs/build-2.log`, `EXIT=0`), same probe (`logs/test-3.log`, `EXIT=1`):

```
PROBE offset-ramp knots=4 first=0.900000 last=0.900000
PROBE offset-ramp mismatches=94
FAIL!  : ... Actual (mismatches): 94  Expected (0) : 0
```

The ramp then reads clip-local tick 18 (past both nodes) instead of tick 2, and every frame of the
block's first tick carries the wrong value. Restoring the line and rebuilding (`logs/build-3.log`,
`EXIT=0`) returns the probe to `mismatches=0` (`logs/test-4.log`, `EXIT=0`).

## The offset window is not a second defect

`logs/test-2.log` also shows the one place the two paths are not identical: a block at the clip's own
timeline start has `relStart = -8`, so `writeBlockRamp()` returns before its first knot
(`src/core/AutomationClip.cpp:1089-1092`; `Song::buildAutomationRamps` only calls it with
`readStart >= startPosition()`, `src/core/Song.cpp:1663`, so this is reachable only through the
offset), while the per-tick pass reads the pre-first value 0.72.

A knot-less ramp is not a zero ramp: `AutomatableModel::publishAutomationRamp()` stamps the period,
`automationRamp()` returns null for it (`src/core/AutomatableModel.cpp:1068-1074`) and
`prepareValueBufferForRender()` reads a ramp only with `knotCount() > 0`
(`src/core/AutomatableModel.cpp:946`). The model therefore stays on its ordinary path "and the
per-tick value stands" — the documented fallback, `docs/SAMPLE-ACCURATE-AUTOMATION.md:33-34` and
`:39-40`. Nothing slams to zero, and this is not the reported defect (the ramp never reads "the wrong
part of an offset clip"); it is left exactly as it is.

## Commands and exit codes

All from the worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-297`
unless a `cd` says otherwise; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-297.r1/logs`.

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target AutomationPreFirstValueTest -j4` (probe added) | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R AutomationPreFirstValueTest --output-on-failure` | `test-1.log` | 0 |
| 3 | `cd build/tests && ./AutomationPreFirstValueTest probeOffsetClipReadsTheSameSourceRegion` | `test-2.log` | 0 |
| 4 | `cmake --build build --target AutomationPreFirstValueTest -j4` (finding's `+` applied) | `build-2.log` | 0 |
| 5 | `cd build/tests && ./AutomationPreFirstValueTest probeOffsetClipReadsTheSameSourceRegion` | `test-3.log` | 1 |
| 6 | `git checkout -- src/core/AutomationClip.cpp` (restore; `git status` clean) then `cmake --build build --target AutomationPreFirstValueTest -j4` | `build-3.log` | 0 |
| 7 | `cd build/tests && ./AutomationPreFirstValueTest probeOffsetClipReadsTheSameSourceRegion` | `test-4.log` | 0 |
| 8 | `cmake --build build --target SampleAccurateAutomationTest AutomationRenderLockTest -j4` | `build-4.log` | 0 |
| 9 | `cd build/tests && ctest -R 'AutomationPreFirstValueTest\|SampleAccurateAutomationTest\|AutomationRenderLockTest' --output-on-failure` — 3/3 passed | `test-5.log` | 0 |
| 10 | `git checkout -- tests/src/core/AutomationPreFirstValueTest.cpp` (probe removed) | — | 0 |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 1 (see Gates) |

`git log -1 --format='%h %ad %s' --date=short -L1180,1184:src/core/AutomatableModel.cpp` → `679f9b848e`
(the upstream commit quoted above); `git log -1 ... -L1085,1090:src/core/AutomationClip.cpp` →
`dd628cb127` (2026-10-12, the revert of the `m0-automation-lockfree` merge), the commit that brought
the ramp's subtracting line into this history.

## Gates

`feature_check.py` prints no PASS/FAIL table in this lane: it aborts while computing the ratchet
baselines (`gate-1.log`, `EXIT=1`), because its own step

```
git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2
```

is refused by the lane guard:

```
bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd...' is not allowed in a Bunny lane
(AGENTS.md rules 1, 2, 11, 12). Stage explicit paths and commit on your own branch only.
```

There is no cached listing for this base (`gate-baselines/23cd3568d9….json` does not exist) and the
guard blocks creating one. The directory cannot be written from the lane either: `mount` shows
`…/zene-bunny-fix type btrfs (ro,…)` and `test -w …/gate-baselines` prints `READ-ONLY`. I did not work
around the guard and did not fabricate a baseline.

The eight gates it runs were therefore run directly (`gate-2.log`), each with its own exit code:

| gate | EXIT | result |
|---|---|---|
| fork-sources | 0 | PASS |
| all-sources-reproduce | 0 | PASS |
| no-upstream-regression | 0 | PASS |
| check-namespace | 0 | PASS |
| no-tautology | 0 | PASS |
| doc-figures | 0 | PASS (`935 ids / 78 groups`) |
| file-length | 0 | PASS, no regression (`4 exceed 500 code lines`, all pre-existing) |
| complexity | 2 | NOT MEASURED: `complexity-gate: lizard is not installed — run: pip install lizard` |

The complexity row is a setup error, not a result: I did not claim a PASS for it and did not install a
package into the user's Python. Structurally it cannot fail on this branch — `feature_check.py` only
counts a ratchet item whose `item_file(...)` is in the branch's changed files, and the only changed
path here is this Markdown report — but that is reasoning, not a measurement.

## Self-check

`submit_check.py` (`submit-1.log`, `EXIT=1`) reports `PASS` on commits on the branch, working tree
clean, the report, and claim-only closure; its one `FAIL` is `gates (feature_check.py)`, for the
environment reason in **Gates** above (the lane guard refuses the script's own `git checkout --detach`
and the baseline cache lives on a read-only mount). Its five ASK items, each answered:

1. **"The regression test FAILS with your product change reverted and PASSES with it."** There is no
   product change to revert: the verdict is FALSE-POSITIVE, so the only committed file is this report.
   The equivalent experiment was run in the other direction and is in the table above: the probe
   passes on the shipped code (`test-2.log`, `EXIT=0`, 0 mismatches) and fails when the finding's own
   fix is applied (`test-3.log`, `EXIT=1`, 94 mismatches), then passes again once the line is restored
   (`test-4.log`, `EXIT=0`). The probe was a temporary local edit and is not in the commit.
2. **"The test is deterministic."** The probe drives `Song::automatedValuesAt()` and
   `AutomationClip::writeBlockRamp()` directly with an injected block start (tick 10), an injected
   frame offset (300) and `Engine::framesPerTick()` — no wall clock, no sleep, no render thread, no
   timing. Two runs of the unchanged code (`test-2.log`, `test-4.log`) report identical numbers.
3. **"The fix is at the cause and complete: every caller and sibling checked."** For a not-real
   verdict this is the completeness of the search: both live per-tick read paths
   (`TrackContainer.cpp:581` and `:477`), the ramp builder (`AutomationClip.cpp:1088`) and the clip's
   own source mapping (`Clip.h:448`, `:455`) use the same subtracting convention; the only `+` in the
   tree (`AutomatableModel.cpp:1182`) belongs to a function with no callers, introduced upstream
   (`679f9b848e`). The one asymmetric case, the offset window, is the documented no-ramp fallback
   (see above) and is unchanged.
4. **"No collateral damage."** No product, header, test, list or data file is modified; the branch adds
   this report only (`git status` clean, `git diff <base>..HEAD` = this file). Old projects are
   untouched: the `off` attribute keeps loading exactly as before (`AutomationClip.cpp:1291`).
5. **"If ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
   it."** `src/core/AutomationClip.cpp:1088` (the ramp) versus `src/core/TrackContainer.cpp:581`
   (the per-tick read): identical expression. The contract for both is `include/Clip.h:442-456`
   ("a timeline position maps onto the source by the clip's own start and slip"). The conflicting
   expression, `src/core/AutomatableModel.cpp:1182`, is dead code from upstream commit `679f9b848e`.

No GUI path, no command id and no reversibility class were touched, so no `ControlCommandsSnapshot`
canary, manual or GUI-harness evidence is due; no `src/core/Song*`, `*Record*`, `*Undo*`,
`*Transport*`, `Take*` or `AudioEngine*` file was touched, so no state-sequence artifact is due. The
audio thread is untouched (no product code changed at all).

Not run: no product change, so no RED/GREEN pair of a `fix.patch` and no rebuild of other targets that
include a changed header (no header changed). `SampleAccurateAutomationTest`,
`AutomationRenderLockTest` and `AutomationPreFirstValueTest` were built and run on the clean tree
(`test-5.log`, `EXIT=0`, 3/3) to show the area is green without a change. The `feature_check.py`
table does not exist in this lane and the complexity gate could not be measured (`lizard` missing);
both are the environment's, both are in **Gates** above with the exact output, and neither is caused by
or can name this change. `submit_check.py` therefore reports one FAIL, `gates (feature_check.py)`, for
the same reason; I cannot repair it from inside the lane.

## Other findings

None within this finding's scope. The offset-window asymmetry described above is documented behaviour,
not a defect, and is left as it is.
