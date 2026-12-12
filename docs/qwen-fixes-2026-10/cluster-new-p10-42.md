ALREADY-FIXED

# Cluster new-p10-42 — Extreme automation time scales can overflow point positions

Finding: `transformRange()` receives an unbounded `time_scale` from
`automation.transform` without a range check, so `time_scale: 1e300` could overflow or
corrupt a point's tick when the transformed position is written back into the clip's
integer time map (`src/core/ControlCommandsAutomationLanes.cpp:173-176,268-273` historical).

Both guards the finding asks for already exist on this branch, landed by two earlier
commits that are ancestors of the tip I tested (`23cd3568d9`); a direct probe at the
reported `1e300` shows clamping and whole-transform refusal, not overflow.

## Evidence (file:line)

- `src/core/AutomationClipTransforms.cpp:283-287` — `transformInputsAreFinite()`:
  a non-finite `timeScale`/`valueScale`/`valueOffset`, or a `timeOffset` outside
  `[INT_MIN/2, INT_MAX/2]`, refuses the transform whole. This is the "reject
  non-finite or unsupported scales" half of the prescribed fix.
- `src/core/AutomationClipTransforms.cpp:293-298` — `transformedTick()`: the scaling is
  done in `long double`, the result is clamped into `[0, INT_MAX]`, and only then is it
  rounded with `std::llround` and cast. A scale far outside the representable range
  cannot overflow the conversion or the following integer offset (the comment at
  `:289-292` states this contract). This is the "check transformed tick positions
  before writing them" half.
- `src/core/AutomationClipTransforms.cpp:344-359` — `transformRange()` calls
  `transformInputsAreFinite()` before it touches the map (`:346`), computes every
  destination through `transformedTick()` (`:357`), and refuses the whole transform
  when two destinations collide or one lands on an unmoved point (`:359`,
  `destinationsAreDistinct()` at `:301-314`). Nothing is written before those checks.
- `src/core/ControlCommandsAutomationLanes.cpp:178-181` — the only command path into
  the function. It subtracts the clip origin and passes `time_scale` straight to
  `transformRange()`; it performs no tick arithmetic of its own, so the clip-level guard
  is the one that decides. The schema declares `time_scale` as `numberProperty()`
  (`:304-309`), i.e. unbounded on purpose: valid large values keep working, extremes
  are clamped or refused by the transform.
- `include/AutomationClip.h:420-422` — the declared contract: the points in
  `[start, end]` are rescaled in time about `start`; the number moved is returned.
- Existing regression coverage: `tests/src/core/AutomationLanesTest.cpp:199-237`
  (`aTransformWithUnrepresentableInputsStaysInTickRange`) already pins this behaviour:
  a finite `1e6` scale keeps every point a real tick (`:208-216`), `1e18` clamps every
  destination onto one tick and is refused with the clip unchanged (`:221-225`), and an
  infinite scale is refused (`:231-233`); an ordinary transform still moves points
  (`:236-237`).

Commits that introduced the guards, both ancestors of the tested tip:

```
26480b3273cccd60e172081e40035f64196d8d1d  fix(automation): a transform's input arithmetic could leave the tick range
dc6851094f9adb3cbbf15310fbf859743c643105  fix(automation): a time transform could silently overwrite points
git merge-base --is-ancestor 26480b3273 HEAD   EXIT=0
git merge-base --is-ancestor dc6851094 HEAD   EXIT=0
```

The earlier lane recorded the same two fixes for the same class of finding in
`docs/bunny-fixes-2026-10-05/docmodel/batch-03.md` (clusters 3728 and 5533).

## Observed at the reported value

A temporary test slot (added to `tests/src/core/AutomationLanesTest.cpp`, run, then
restored; it is not part of this commit) drove the exact reported input through both
entry points. `probe-1.log`:

```
PROBE multi-point 1e300: moved=0 size=3 keys=0,96,192
PROBE clamped 1e300: moved=2 size=2 keys=0,2147483647
PROBE command 1e300: moved=0 points=5 last_tick=192
```

- A range holding several points at `time_scale: 1e300` has every destination clamp to
  `INT_MAX`; they collide, `destinationsAreDistinct()` refuses the transform, `moved`
  is 0 and the clip keeps `0,96,192` unchanged — no point is lost, no count lies.
- A destination that stays distinct is written as the clamped `2147483647`, a real
  `int` tick, not a wrapped or negative value.
- Through `automation.transform` with `time_scale: 1e300` the reply is `moved=0` and
  the five points are intact, last tick still 192.

This is the contract the code documents; the finding's "overflow or corrupt" outcome
does not reproduce.

## Callers and siblings checked

`transformRange(` has exactly three call sites outside tests:

- `src/core/ControlCommandsAutomationLanes.cpp:178` — the reported path, guarded.
- `src/core/ArrangementEdits.cpp:330` — `moveFollowingAutomation()` passes literal
  `1.0, delta, 1.0, 0.0`; `delta` is a tick offset bounded by the caller and the same
  finite/range guard applies to it.
- `include/AutomationClip.h:422` — declaration only.

No other command, exporter or loader multiplies a caller scale into a tick.
`automation.transform` is the only command with a time scale
(`ControlCommandsAutomationLanes.cpp:304-309`); `automation.draw_shape`, `thin` and
`set_curve` take ticks directly and were not touched.

## Test matrix

- Normal path: `aTransformWithUnrepresentableInputsStaysInTickRange`'s ordinary
  transform at `:236`, plus the probe's command call: points move by the scale.
- Failure path: `1e18`/`1e300` multi-point collision refused; infinite scale refused;
  every destination remains in `[0, INT_MAX]`.
- Exhaustion: `1e6` moves points to 192,000,000 without changing the point count;
  a single surviving destination clamps to `INT_MAX`.
- Reconfiguration: no configuration, persistence or save format is involved; the
  transform writes only the clip's in-memory time map.
- Audio thread: no change was made, so nothing new runs on the audio thread; the
  transform is a command-thread edit that emits `dataChanged()` as before.
- Platform: no change; the guards use `std::isfinite`, `std::clamp` and `std::llround`
  from `<cmath>`/`<algorithm>`/`<limits>`, already compiled by the existing targets.

## What changed

Nothing in the product. This branch already contains the fix; adding a second guard or
a new limit would change behaviour outside the reported bug (rejecting finite scales
that the clamp contract deliberately supports). The commit that carries this report
changes only `docs/qwen-fixes-2026-10/cluster-new-p10-42.md`.

```
git diff --stat HEAD -- src include plugins   # empty
```

No new product file, no inherited file changed, no header changed, no command added;
`tests/fork-sources.txt`, `tests/upstream-modifications.txt`,
`tools/mcp-zene-control/zene_control/commands_snapshot.json` therefore need no update.

## Commands and exit codes

All builds `-j4`; all logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-42.r1/logs/`.

| # | Command | Log | Exit |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene AutomationLanesTest -j4` | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R '^AutomationLanesTest$' --output-on-failure` | `test-1.log` | 8 |
| 3 | `cmake --build build --target tripleoscillator -j4` | `build-2.log` | 0 |
| 4 | same ctest as 2 | `test-2.log` | 0 |
| 5 | same build as 1, with the temporary probe slot | `build-3.log` | 0 |
| 6 | same ctest as 2, with the probe slot | `test-3.log` | 8 |
| 7 | same build as 1, probe expectations corrected | `build-4.log` | 0 |
| 8 | same ctest as 2 | `test-4.log` | 0 |
| 9 | `build/tests/AutomationLanesTest aTransformAtTheReportedExtremeScaleProbe` | `probe-1.log` | 0 |
| 10 | `cmake --build build --target AutomationLanesTest -j4` (source restored) | `build-5.log` | 0 |
| 11 | same ctest as 2 (source restored) | `test-5.log` | 0 |
| 12 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 1 |

Run 2 and run 6 failed for the same environment reason, not a product reason:

- Run 2: all eight failures are `'!parameter.isEmpty()' returned FALSE` /
  `'model != nullptr' returned FALSE` with
  `QWARN ... The plugin "tripleoscillator" wasn't found or could not be loaded`.
  The plugin target had not been built in this build tree. Building it (run 3) made
  run 4 pass, so this is the stale/missing-binary false lead, not a defect.
- Run 6: my own probe expectation was wrong (`freshClip()`'s `addObject()` already
  places a point at tick 0, so the "single point" clip had two); the probe assertion
  failed, the product did not. Run 7 corrected the probe's expectation, run 8 passed.

Step 4b (reverse the product patch, rebuild, see RED) does not apply: there is no
product patch to reverse. `git diff -- src include plugins` against the base is empty;
the probe passed on the unmodified tree, which is the expected shape of an
ALREADY-FIXED verdict.

## Gates (step 5)

`feature_check.py` aborts before running any gate: its `base_listings()` runs
`git checkout -q --detach <base>` in the shared baseline worktree, and this session's
git shim refuses every `checkout --detach` (`gates-1.log`, EXIT 1). The rerun after
this report's commit (`gates-12.log`) fails the same way, EXIT 1:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane
```

The same abort is in other lanes' `gates-1.log` (5334.r3 10:18, 4502.r2 10:24,
5334.r4 10:32, new-p9-91.r2 10:12), so it is systemic, not this branch. The baseline
worktree is already at the base commit (`git -C .../tree rev-parse --short HEAD` →
`23cd3568d9`); only the missing cached listing cannot be produced. I did not bypass the
guard, warm the shared cache, or edit the gate script.

Each gate run directly instead (`gates-summary.log`; `run-gates.sh` in the log folder):

| Gate | Command | Log | Exit |
| --- | --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | `gates-2.log` | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | `gates-3.log` | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | `gates-4.log` | 0 |
| check-namespace | `tests/scripted/check-namespace` | `gates-5.log` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` | `gates-6.log` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | `gates-7.log` | 0 |
| complexity | `bash tests/complexity-gate.sh --check` | `gates-8.log` | 2 |
| file-length | `bash tests/file-length-gate.sh --check` | `gates-9.log` | 0 |
| complexity (base tree) | same, in `gate-baselines/tree` | `gates-10.log` | 2 |
| file-length (base tree) | same, in `gate-baselines/tree` | `gates-11.log` | 0 |

The complexity gate cannot run on either side: `lizard is not installed — run: pip
install lizard` (`gates-8.log`, `gates-10.log`). I did not install it into the shared
Python environment. It is moot for this commit, which adds no function and no source
file; file-length reports `PASS (check mode: no regressions; baseline not written)`.

## Self-check

1. **Regression test fails with the product change reverted and passes with it.** Not
   applicable to an ALREADY-FIXED verdict, and I do not claim a red run: the branch has
   no product change of mine to revert (`git diff --stat HEAD -- src include plugins`
   is empty). The probe ran on the unmodified product code and passed
   (`probe-1.log`, EXIT 0); the existing permanent cover is
   `AutomationLanesTest::aTransformWithUnrepresentableInputsStaysInTickRange`, which
   passed in `test-2.log` and `test-5.log` (EXIT 0).
2. **The test is deterministic.** The probe used fixed literals (`1.0e300`, ticks
   0/96/192) and the clip API; no clock, sleep, thread or random source. The permanent
   test uses `1.0e6`, `1.0e18` and `std::numeric_limits<double>::infinity()`.
3. **Fix at the cause, callers and siblings consistent.** No fix was added. The two
   guards are at the only place where a scale becomes a tick
   (`AutomationClipTransforms.cpp:283-298,344-359`); all three call sites are listed
   above and `ArrangementEdits.cpp:330` passes constants. `automation.transform` is the
   only command with a time scale.
4. **No collateral damage.** No product file changed, so no project, saved file or
   other caller behaves differently. Finite scales keep the documented clamp
   (`1e6` moves points; a single distinct destination clamps), which rejecting
   "large" scales would have broken.
5. **ALREADY-FIXED proof.** `src/core/AutomationClipTransforms.cpp:283-287` (reject
   non-finite/unsupported inputs), `:293-298` (clamp in `long double` before the int
   conversion) and `:344-359` (apply both before writing, refuse collisions) are the
   prescribed fix, present since `26480b3273`/`dc6851094f`, ancestors of the tested
   tip; the probe at `1e300` shows refusal/clamping, not overflow.
6. **Audio thread, undo, commands.** Nothing was added to any thread, no undo step and
   no command changed. The transform's existing single `dataChanged()` and command
   transaction are untouched; `commands_snapshot.json` does not move.
7. **Completion check rows.** `submit_check.py` reports one FAIL and no others
   (`submit-1.log`, EXIT 1): `FAIL gates (feature_check.py)`, which is the wrapper abort
   quoted above (`gates-1.log`/`gates-12.log`, EXIT 1), not a gate result. The gates
   themselves are in the table: six simple gates PASS, file-length PASS on both sides,
   complexity unavailable on both sides for the missing `lizard`. Everything else is
   PASS: commits on the branch, working tree clean, report verdict, claim-only closure.
   I did not create the missing baseline cache: the base tree's own complexity run also
   fails on the absent `lizard`, so a cached empty baseline would compare equal to an
   equally empty worktree run and turn that gate green without it ever executing - a
   false green for every lane cut from this base. Prior lanes 5082 and 5051 carry the
   same kind of infrastructure gate-row failure in their accepted reports (`ACCEPT-NOTE`
   in `ACCEPTED.tsv`, and `cluster-5082.md`/`cluster-5051.md`).

## Other findings

- `feature_check.py` cannot run in this lane class: `base_listings()` needs a guarded
  `git checkout --detach`, which the Bunny shim denies (evidenced above). Until the
  baseline cache is warmed for a base or the script stops checking out, every lane's
  gates row is an infrastructure failure. I left the shared script and cache untouched.
- `lizard` is missing from the shared Python environment, so `complexity-gate.sh
  --check` exits 2 on the worktree and on the baseline tree alike.
- The build tree had no `tripleoscillator` plugin binary, which fails eight
  `AutomationLanesTest` slots through an empty parameter list; building the plugin
  target fixes it. Worth a note for lanes that reuse this build tree.
