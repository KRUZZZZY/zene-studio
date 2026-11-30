FIXED

# Cluster new-p8-275 — Transform tick subtraction can overflow before widening

Finding: `src/core/AutomationClipTransforms.cpp` (Luna patrol, "BUG 11", historical line 295).

## Verdict and evidence

**REAL** — the subtraction is now widened before it is done.

Before the fix, `src/core/AutomationClipTransforms.cpp:295` read

```cpp
const long double scaled = static_cast<long double>(start) + (pos - start) * timeScale;
```

`start` and `pos` are both `int` (`int transformedTick(int start, int pos, ...)`, `:293` before the fix, `:298`
after it). `pos - start` is therefore evaluated as a signed `int` subtraction; the multiplication by
`timeScale` (a `double`) only promotes the *already computed* difference. For a range wider than `int` the
subtraction overflows signed `int` — undefined behaviour — and the destination tick is computed from a value
the caller never named.

Reachability, stated honestly. `transformRange` is a public `AutomationClip` method whose contract
(`include/AutomationClip.h:420-422`) puts no width limit on `[start, end]`: "the points in [start, end]
rescaled about start in time (then shifted by timeOffset) ... how many moved". The two in-tree callers shift
both ends of the range by the same origin, so the width they pass equals the width of the song-tick range
they were given:

- `src/core/ControlCommandsAutomationLanes.cpp:177-181` — `origin = clip->startPosition().getTicks()`, then
  `start - origin` and `end - origin`. `automation.transform`'s schema bounds both to `0..2147483647`
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json:1842` and `:1850`), so the width is at most
  `INT_MAX`.
- `src/core/ArrangementEdits.cpp:328-330` — `origin = startPosition + startTimeOffset`, then
  `oldStart - origin` and `oldStart + length - 1 - origin`; the width is `length - 1`.

So through today's callers `pos - start` stays inside `int`, and the wrong destination is reached through
`transformRange` itself — the API the method's own contract describes, and the one the regression test
drives — with a range wider than `int`, e.g. one that starts at a negative tick and covers an extreme one
(the finding's "a transform starts at a negative tick"). That the in-app callers cannot currently express
such a range is why the patrol rated the finding low confidence; the arithmetic bug is real at the function
the finding names, and it is fixed at that function.

The fix (`src/core/AutomationClipTransforms.cpp:298-306`):

```cpp
int transformedTick(int start, int pos, double timeScale, int timeOffset)
{
	const long double scaled = static_cast<long double>(start)
		+ (static_cast<double>(pos) - static_cast<double>(start)) * timeScale;
	...
}
```

Both operands are widened to `double` before the subtraction. `double` holds every `int` exactly, and for any
difference an `int` can represent `(double)pos - (double)start` equals the old `int` result, so the product
`... * timeScale` is the *same double* the old expression produced: no input that did not overflow changes its
destination. (Widening to `long double` for the product as well would have been a second, unasked-for change in
rounding; this version keeps the product in `double` on purpose.)

## Siblings and callers checked

- `transformedTick` is called once, from `AutomationClip::transformRange`
  (`src/core/AutomationClipTransforms.cpp:363`), and only for points inside `[start, end]` (the filter at
  `:358`), which is the range the widened distance is measured against. No other function in the file
  subtracts two ticks in `int` before widening: `bendValueAt` widens to `std::int64_t` first
  (`:445-448`), `drawShape`'s point-count guard is a `long long` (`:256`).
- `carryTangents` (`:333-346`) rescales slopes, not ticks; unchanged.
- Both callers above were re-read (file:line given above). Their own range arithmetic is unchanged: this fix
  does not alter what they pass.
- No header changed, so no includer needed a rebuild for a declaration; the `.cpp` is part of `lmmsobjs`, and
  `zene` plus every test target that links it was rebuilt before the green runs below.
- Not fixed here, listed under "Other findings": `drawShape`'s `(tick - start) / span` (`:266`) and `simplify`'s
  `points[i].first - x0` (`:407`) have the same int-subtraction shape but are different functions with their
  own guards and their own findings.

## Regression test

`tests/src/core/AutomationLanesTest.cpp:247-255`, slot
`aRangeWiderThanIntStillMovesAPointToItsOwnTick`. A fresh clip (whose single point at 0 is removed, so only the
extreme point is in range) holds one point at tick 2 000 000 000; `transformRange(-2000000000, 2000000000, 1.0,
0, 1.0, 0.0)` is the identity transform over a range 4 000 000 000 ticks wide.

- With the fix: the distance is 4 000 000 000, the destination is `start + 4e9 = 2e9`, `transformRange` returns
  1 and the map's key is 2 000 000 000. PASS.
- Without the fix: `pos - start` wrapped to -294 967 296, the destination became `-2e9 + (-2.94967296e8)` →
  clamped to 0, and the point was written at tick 0. `keys()` is `{0}`, not `{2000000000}`: FAIL.

The test is deterministic: no timing, no sleeps, no threads, no injected clock — only two fixed tick values.
It drives the real method (`AutomationClip::transformRange`), not a copy of its arithmetic.

## Commands and exit codes

Worktree `W` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-275`;
logs `L` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-275.r1/logs`. Every build ran as
`CCACHE_TEMPDIR=$TMPDIR cmake --build build --target <targets> -j4`.

| Step | Command | EXIT | Log / result |
| --- | --- | --- | --- |
| RED build (unfixed product, new test) | `cmake --build build --target AutomationLanesTest -j4 > L/build-1-red.log` | 0 | `build-1-red.log` |
| RED run | `cd build/tests && ctest -R '^AutomationLanesTest$' --output-on-failure > L/test-1-red.log` | **8** | my slot FAILED: `transformRange` returned 0, expected 1 |
| GREEN build (fix v1 + test) | `cmake --build build --target zene AutomationLanesTest -j4 > L/build-2-green.log` | 0 | `build-2-green.log` |
| Test refined (`removeNode(0)`: a fresh clip already carries a point at 0) | `cmake --build build --target AutomationLanesTest -j4 > L/build-5-probe.log` | 0 | `probe-3.log`: 3 passed, 0 failed |
| Plugin the area's tests need (`tripleoscillator`, absent from this build tree) | `cmake --build build --target tripleoscillator -j4 > L/build-6-plugin.log` | 0 | 8 pre-existing failures in the target (empty `automation.get_state` parameters) cleared |
| Family targets (19 automation test executables) | `cmake --build build -j4 --target AutomationModesTest … DelayLfoAutomationTest > L/build-7-family.log` | 0 | `build-7-family.log` |
| Family run (with the fix) | `cd build/tests && ctest -R 'Automation' --output-on-failure > L/test-4-family.log` | 0 | 22/22 passed |
| 4b: save product diff | `git diff -- src/core/AutomationClipTransforms.cpp > L/fix.patch` | 0 | 14 lines, one hunk |
| 4b: reverse the fix | `git apply -R L/fix.patch` | 0 | `pos - start` is back at `:295` |
| 4b: build without the fix | `cmake --build build --target zene AutomationLanesTest -j4 > L/build-14-red.log` | 0 | `build-14-red.log` |
| 4b: run without the fix | `cd build/tests && ctest -R '^AutomationLanesTest$' --output-on-failure > L/test-11-red.log` | **8** | `FAIL! … Compared lists differ at index 0. Actual (keys()) 0 / Expected 2000000000`, loc 254; `Totals: 21 passed, 1 failed` |
| 4b: re-apply the fix | `git apply L/fix.patch` | 0 | `git status` shows the two expected files |
| 4b: build with the fix | `cmake --build build --target zene AutomationLanesTest -j4 > L/build-15-green-final.log` | 0 | `build-15-green-final.log` |
| 4b: run with the fix | `cd build/tests && ctest -R '^AutomationLanesTest$' --output-on-failure > L/test-12-green-final.log` | **0** | `100% tests passed` |
| Family run (final state) | `cd build/tests && ctest -R 'Automation' > L/test-13-family-final.log` | 0 | `100% tests passed out of 22` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py W > L/gates-2.log` | **0** | all eight gates PASS (`RESULT: PASS`) |

Earlier iterations, kept for the record: `test-2-green.log` (the first test shape asserted `1` moved point
where the fresh clip's own point made it `2` — a wrong test, fixed by removing that point) and `gates-1.log`
(EXIT=1: the first, longer test pushed `tests/src/core/AutomationLanesTest.cpp` to 504 counted code lines and
the file-length ratchet rejected it; the test was compacted to 9 code lines to fit, not the gate relaxed).

## Files committed

- `src/core/AutomationClipTransforms.cpp`
- `tests/src/core/AutomationLanesTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p8-275.md`

No new file, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` are unchanged
(`src/core/AutomationClipTransforms.cpp` is already registered in `tests/fork-sources.txt`, and the test file is
already in that list and in `tests/CMakeLists.txt`'s `LMMS_TESTS`). No control command added or changed, so the
ControlCommandsSnapshot canary is untouched. No header changed.

## Realtime, undo

`transformedTick` is called from `AutomationClip::transformRange`, which takes the clip mutex and is only
entered from the control surface (`automation.transform`) or an arranger edit — never from the audio thread.
The change is two casts and a subtraction: no allocation, no lock, no wait, no I/O, no signal added. The undo
step count is unchanged: `transformRange` writes the map once and emits `dataChanged()` once, exactly as
before.

## Other findings

- `src/core/AutomationClipTransforms.cpp:266` (`drawShape`): `(tick - start) / span` is an `int` subtraction
  with the same overflow shape for a range wider than `int`. Different function, different guard, its own
  finding — not changed here.
- `src/core/AutomationClipTransforms.cpp:407` (`simplify`, thinning): `points[i].first - x0` and `(x1 - x0)` are
  `int`; a time map spanning more than `INT_MAX` ticks overflows there too. Not changed here.
- `src/core/ArrangementEdits.cpp:330`: `oldStart + length - 1 - origin` is `tick_t` (`int32_t`) arithmetic at the
  caller; it can overflow for a clip whose end passes `INT_MAX`, which would then hand `transformRange` a
  wrapped `end`. Separate defect, not part of this cluster.
- This build tree has no plugin modules; `AutomationLanesTest`'s plugin-dependent slots failed on a clean tree
  until `tripleoscillator` was built (`libtripleoscillator.so`). Not a product defect.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `git apply -R L/fix.patch`
  (EXIT 0), rebuild (`build-14-red.log`, EXIT 0), `ctest -R '^AutomationLanesTest$'` → EXIT **8**, `FAIL! :
  AutomationLanesTest::aRangeWiderThanIntStillMovesAPointToItsOwnTick() Compared lists differ at index 0. Actual
  (clip->getTimeMap().keys()): 0 / Expected (QList<int>{extreme}): 2000000000` at
  `tests/src/core/AutomationLanesTest.cpp:254` (`L/test-11-red.log`). `git apply L/fix.patch` (EXIT 0), rebuild
  (`build-15-green-final.log`, EXIT 0), same ctest → EXIT **0** (`L/test-12-green-final.log`).
- **Deterministic.** No wall-clock, sleeps, timers or threads. The test injects two fixed ticks (start
  -2 000 000 000, point 2 000 000 000) through the public `putValue`/`transformRange` methods; the failure comes
  from integer arithmetic, not from scheduling.
- **Fix at the cause and complete.** `transformedTick` is the only function that computes a destination tick
  (`src/core/AutomationClipTransforms.cpp:298-306`), it has one caller (`:363`), and the widening covers both
  operands. Both callers were read and are unchanged (`ControlCommandsAutomationLanes.cpp:177-181`,
  `ArrangementEdits.cpp:328-330`); the tangent carry (`:333-346`) and the value transform are untouched.
- **No collateral damage.** Nothing is saved or loaded differently: the function has no persistence, and for
  every difference an `int` can hold the new `double` distance equals the old `int` difference, so the same
  `double` product and the same rounded tick come out. No limit or check was added — the clamp to
  `[0, INT_MAX]` and the finiteness guard (`:283-287`) are as they were, so no caller is newly refused. The
  automation family re-run (`L/test-13-family-final.log`, 22/22) covers the ordinary transform, tangent,
  thinning and command paths with the fix in place.
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so the contract-citation item is met by the
  evidence section above; the reachability limit (in-app callers bound the range width) is stated there with
  file:line evidence rather than hidden.
- **Submit-check gate step.** `feature_check.py` was run directly and unpiped in `L/gates-2.log`: eight PASS,
  `RESULT: PASS`, EXIT 0. The one earlier failure (`gates-1.log`, EXIT 1) was the file-length ratchet on the
  test file, fixed by shortening the test, not by touching the gate or its baseline.
