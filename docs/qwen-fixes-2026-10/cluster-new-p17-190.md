FALSE-POSITIVE

new-p17-190: "Unusual time signatures can crash the time display" (`TimeDisplayWidget.cpp:105-108`)

## Evidence

The finding's mechanism (a `4/256` signature making `ticksPerBar() / numerator` zero) cannot reach the widget on this branch.

1. **The widget never builds a `TimeSig` from free values.** `TimeDisplayWidget::updateTime()` divides by `s->ticksPerBar()` and `s->ticksPerBar() / s->getTimeSigModel().getNumerator()` ([TimeDisplayWidget.cpp:103-108](../../src/gui/widgets/TimeDisplayWidget.cpp)). `Song::ticksPerBar()` is `TimePos::ticksPerBar(m_timeSigModel)` ([Song.h:251-254](../../include/Song.h)), which goes through `TimeSig(const MeterModel&)` ([TimePos.cpp:45-49](../../src/core/TimePos.cpp)). That constructor is the one that does not throw; the throwing `TimeSig(int, int)` ([TimePos.cpp:35-43](../../src/core/TimePos.cpp)) is not on this path. The only input is the project's `MeterModel`.
2. **The model is clamped to 1..32 on both sides.** `MeterModel` builds numerator and denominator as `IntModel(4, 1, 32, ...)` ([MeterModel.cpp:35-36](../../src/core/MeterModel.cpp)). `AutomatableModel::fittedValue` clamps to the range ([AutomatableModel.cpp:639](../../src/core/AutomatableModel.cpp)), and no code calls `setRange` on the time-signature models (`Song::m_timeSigModel` is only `reset`, `loadSettings`, `saveSettings`: [Song.cpp:1814, 1944, 2139, 2536](../../src/core/Song.cpp)). `4/256` is therefore not representable; the largest denominator is 32. The range is also pinned by [TimelineTest.cpp:130-132](../../tests/src/core/TimelineTest.cpp).
3. **The divisor is at least 6 for every in-range signature.** `ticksPerBar(sig) = 192 * n / d` ([TimePos.h:149](../../include/TimePos.h)) with `n >= 1`, `d <= 32`: `192*n/d >= 6*n`, so the integer floor is `>= 6*n` and `ticksPerBar / n >= 6`. The finding's example value of 3 ticks per bar needs `d` above 64. The tightest case is `1/32`, a bar of 6 ticks and a beat of 6 ticks. Neither divisor in lines 104-108 is zero.
4. **A non-positive numerator is already handled.** `MeterModel::getNumerator()` returns 1 for any value below 1 or NaN ([MeterModel.h:43-49](../../include/MeterModel.h)), so the second divisor cannot be zero through the numerator.

Decision: no product change; the stated defect does not reproduce. I did not add a pin test: an invariant test for "a bar is at least 6 ticks" was already added by a sibling cluster (`cluster-new-p16-158`) for the same fact, and this finding adds no new behaviour to pin. This is a choice, not a test result; no test was written or run for this cluster.

## Commands and exit codes

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Gate | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 | `feature-check-1.log` |

The gate did not run its checks. The script itself runs `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` and the lane's `bunny-guard` refused it: `'git ... checkout -q --detach ...' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)`, followed by a `CalledProcessError` (exit status 97). I did not look for a way around it. No product file changed, so there is nothing for the complexity, file-length or registration gates to judge, but I have no gate table to show for that.

No build or test was run for this cluster (no product or test change).

## Self-check

Completion check (`submit_check.py`, EXIT=1, log `submit-check-1.log`): PASS on commits, clean tree, report, and tests-claim-only closure; FAIL on `gates (feature_check.py)` only, for the reason in the table above (the gate script's own `git checkout --detach` is refused by `bunny-guard`). I could not clear it without bypassing the guard, so it stays red and is reported as BLOCKED-by-environment, not hidden.

1. **Regression test fails without / passes with the fix.** Not applicable: verdict is FALSE-POSITIVE, there is no product change and no test was written or run.
2. **Deterministic.** No test exists. The argument is static: the divisors depend only on the model range 1..32 ([MeterModel.cpp:35-36](../../src/core/MeterModel.cpp)).
3. **Fix at the cause, callers and siblings.** No fix. Siblings checked: `ticksPerBeat(sig)` and `getTickWithinBeat` ([TimePos.h:100-109](../../include/TimePos.h)) divide by the same `ticksPerBar(sig) / numerator` and are safe for the same reason. The unchecked sibling risk is a NaN denominator (see Other findings), which I did not confirm.
4. **No collateral damage.** Nothing changed except this report.
5. **FALSE-POSITIVE evidence.** [MeterModel.cpp:35-36](../../src/core/MeterModel.cpp) (range 1..32), [AutomatableModel.cpp:639](../../src/core/AutomatableModel.cpp) (clamp), [TimePos.h:149](../../include/TimePos.h) (`192*n/d`), [Song.h:251-254](../../include/Song.h) (the widget's source is the model), [TimeDisplayWidget.cpp:103-108](../../src/gui/widgets/TimeDisplayWidget.cpp) (the divisions).

Unverified: I did not run the widget or any test; the 6-tick bound is arithmetic from the cited code, not an observed run.

## Other findings

- **Possible NaN denominator (unverified, not tested).** `MeterModel::getNumerator()` guards NaN ([MeterModel.h:43-49](../../include/MeterModel.h)) because `fittedValue` does not clamp NaN, but `getDenominator()` is the plain `mapPropertyFromModel` cast `(int) modelname.value()` ([AutomatableModel.h:62-67](../../include/AutomatableModel.h)). A NaN denominator (for instance from a project file) would be a float-to-int conversion with undefined result, and `TimePos::ticksPerBar(sig)` divides by it ([TimePos.h:149](../../include/TimePos.h)). I did not confirm that NaN can be loaded into the model, or what the conversion yields on this build. If it can, the divide would be in `ticksPerBar()` and every caller, not in the widget.
- `TimeDisplayWidget.cpp:104-108` calls `s->ticksPerBar()` four times per update; harmless, not changed.

Delegation: none. The work was reading about eight short code ranges and writing a report with no build or test, which was smaller than writing the requests.
