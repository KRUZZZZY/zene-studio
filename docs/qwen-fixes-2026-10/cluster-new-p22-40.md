FALSE-POSITIVE

cluster new-p22-40: "expression stream points accept booleans as numeric ticks/values",
[ControlCommandsNoteExpression.cpp:211](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:211).
The finding claims `QJsonValue::toDouble()` turns `true`/`false` into `1.0`/`0.0`, so the point
`{"tick": true, "value": false}` is stored as tick 1, value 0.

## Why it is not real

`QJsonValue::toDouble(double defaultValue)` returns the caller's DEFAULT for every value whose type is
not Double. The Qt 6.12 documentation says it verbatim: "Converts the value to a double and returns it.
If type() is not Double, the defaultValue will be returned"
(<https://doc.qt.io/qt-6/qjsonvalue.html#toDouble>, read this session with the Qt documentation tools).

`readStreamPoint()` passes deliberately out-of-range defaults, so a non-number is refused rather than
read as a number: [ControlCommandsNoteExpression.cpp:211](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:211)
reads tick with `toDouble(-1.0)` (a boolean yields -1.0, which `tick < 0.0` at
[:214](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:214)
refuses) and
[:212](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:212)
reads value with `toDouble(1e9)` (a boolean yields 1e9, which `value > high` at
[:215](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:215)
refuses). Both halves are checked together, so the result is
`ControlResult::failure(ControlErrorKind::InvalidArgs, ...)` and nothing is stored.

Measured, not remembered. A standalone probe compiled against this box's Qt 6.12.0 (`g++` exit 0,
run exit 0, `logs/qtjson-probe-run.log`; the source is kept at `logs/qtjson-probe.cpp`):

```
true: type=1 isDouble=0 toDouble(-1.0)=-1 toDouble(1e9)=1e+09
false: type=1 isDouble=0 toDouble(-1.0)=-1 toDouble(1e9)=1e+09
array-elem-true: type=1 isDouble=0 toDouble(-1.0)=-1 toDouble(1e9)=1e+09
number: type=2 isDouble=1 toDouble(-1.0)=12 toDouble(1e9)=12
```

It is not ALREADY-FIXED either:
`git log -L207,225:src/core/ControlCommandsNoteExpression.cpp` (`logs/git-log-readStreamPoint.log`,
exit 0) reports one commit touching those lines, `3a8279f0c0 feat(note): MPE expression event streams
(Q050-016)`, and the diff it prints ADDS `toDouble(-1.0)` / `toDouble(1e9)`. The reader never shipped
with a bare `toDouble()` - whose own default, 0, is a legal tick and a legal value, which is the only
way this finding's scenario could happen.

The two sibling paths agree with that rule. `note.expression_set` declares
`integerProperty` for its axes ([ControlCommandsNoteExpression.cpp:120-123](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:120))
and the schema layer accepts a number only when `QJsonValue::isDouble()` is true, false for booleans
([ControlSchema.cpp:46-58](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlSchema.cpp:46)):
`integer` is `isDouble() && floor(d) == d`, `array` is `isArray()`. The stream axes are the one
free-form place (`arrayProperty()` at
[:312-314](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:312))
and `readStreamPoint()` is what validates their elements; the wiring is
`handler` [:318](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:318)
-> `replaceStreamAxis` [:249](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:249)
-> `readStreamPoints` [:227](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:227)
-> `readStreamPoint` [:208](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:208).

## Evidence runs

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-40.r1/logs/`. Every command below
was run this session; exit codes are copied from the logs or from the shell that ran them.

| Evidence | Command | Result |
| --- | --- | --- |
| Qt conversion probe builds | `g++ -std=c++20 -fPIC $D/probe.cpp -o $D/probe $(pkg-config --cflags --libs Qt6Core) -I/usr/include/qt6 -I/usr/include/qt6/QtCore` (`$D` a `$TMPDIR` scratch dir; the source is kept as `logs/qtjson-probe.cpp`) | `BUILD_EXIT=0` (`qtjson-probe-build.log`) |
| Qt conversion probe runs | `$D/probe` | `RUN_EXIT=0`; boolean -> DEFAULT, number -> itself (`qtjson-probe-run.log`) |
| Reader history | `git log -L207,225:src/core/ControlCommandsNoteExpression.cpp --oneline` | `GIT_LOG_EXIT=0`; one commit, it added the sentinels (`git-log-readStreamPoint.log`) |
| Test target builds | `cmake --build build --target ControlNoteExpressionCommandsTest -j4 > .../build-1-test-red.log 2>&1` | `BUILD_EXIT=0` |
| Family, no product change | `ctest -R ControlNoteExpressionCommandsTest --output-on-failure` (from `build/tests`) | `CTEST_EXIT=0`, 1/1 passed (`test-1-red.log`) |
| New slot, no product change | `./ControlNoteExpressionCommandsTest expressionStreamRefusesBooleanTickAndValue` | `SLOT_EXIT=0` (`test-3-slot-all-assertions.log`, `MODULATION_EVIDENCE note-expression-stream-booleans`) |
| Family after the final test edit | same `ctest -R` | `CTEST_EXIT=0`, 1/1 passed (`test-4-family-no-fix.log`) |
| Bug shape injected to prove the test bites | mutation below, then `cmake --build build --target ControlNoteExpressionCommandsTest -j4 > .../build-3-mutation.log 2>&1` | `BUILD_EXIT=0` |
| New slot against the injected bug shape | `./ControlNoteExpressionCommandsTest expressionStreamRefusesBooleanTickAndValue` | `SLOT_EXIT=1`: `Actual (bad.errorKind): 0`, `Expected (ControlErrorKind::InvalidArgs): 3`, `Loc: [...:289]` (`test-5-slot-mutation.log`) |
| Product file restored | `git apply -R .../logs/mutation.patch` | `REVERSE_APPLY_EXIT=0` (`git status` then lists only the test file) |
| Rebuild after restore | `cmake --build build --target ControlNoteExpressionCommandsTest -j4 > .../build-4-restored.log 2>&1` | `BUILD_EXIT=0`; recompiles `ControlCommandsNoteExpression.cpp.o` |
| Slot after restore | `./ControlNoteExpressionCommandsTest expressionStreamRefusesBooleanTickAndValue` | `SLOT_EXIT=0` (`test-6-slot-restored.log`) |
| Family after restore | `ctest -R ControlNoteExpressionCommandsTest --output-on-failure` | `CTEST_EXIT=0`, 1/1 passed (`test-7-family-restored.log`) |
| Scope gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40 > .../feature-check-1.log 2>&1` | `EXIT=0`; all eight rows PASS (`feature-check-1.log`) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40 new-p22-40 > .../submit-check-1.log 2>&1` | `EXIT=0`; `RESULT: PASS - submit` (`submit-check-1.log`, at commit `2210ecbf8a`) |

There is no product patch to reverse for procedure step 4b, because the verdict is not-real and no
product line changed. I proved the test can fail instead by injecting the code shape the finding
describes: `logs/mutation.patch` replaces the two sentinels with `toDouble(0.0)` / `toDouble(0.0)` -
`toDouble()`'s own default, i.e. a non-number read as the number 0. Under that mutation the finding's
exact point `{"tick": true, "value": false}` is accepted as tick 0 / value 0 and the new test fails
with exit 1; restored, it passes with exit 0. So the test detects the reported defect if it were ever
introduced, and the sentinel defaults are what prevent it.

## What changed, and registration

Only `tests/src/core/ControlNoteExpressionCommandsTest.cpp` (+57 lines, one slot
`expressionStreamRefusesBooleanTickAndValue`): the finding's exact point, each half alone on another
axis, a non-object point, a boolean in the axis slot (refused by the schema `array` rule), `has_stream`
still false after all four refusals, and the numeric `tick 0 / value 0` point accepted and read back -
the boundary that separates data from a non-number. No product file changed: `git diff --stat` lists
that test file alone. The file is not new, so it needs no `tests/fork-sources.txt` or
`tests/upstream-modifications.txt` entry; it is already registered in `tests/all-sources.txt:2982` and
`tests/CMakeLists.txt:694`.

## Self-check

- **RED/GREEN reversal (ASK 1).** Not applicable to a not-real verdict: no product hunk exists to
  revert, and the test passes without one (`SLOT_EXIT=0`, `CTEST_EXIT=0` above). The nearest honest
  proof is the forward mutation: with the reader changed to the finding's code shape the same test
  exits 1 at line 289 (errorKind 0 instead of 3), and exits 0 after `git apply -R` (both logged).
- **Determinism (ASK 2).** The slot drives the registry with literal JSON values through the existing
  fixture (`buildClipWithNote`), asserts error kinds and stored arrays, and has no clock, sleep, timer
  or thread: nothing is sampled or awaited, so there is nothing to race.
- **Cause and completeness (ASK 3).** No fix was made because there is no defect. I walked the reader's
  chain (`handler` :318 -> `replaceStreamAxis` :249 -> `readStreamPoints` :227 -> `readStreamPoint` :208)
  and both sibling paths: the per-note axes go through the schema's `integer` rule and the stream axes
  through the schema's `array` rule plus this reader. All three refuse a boolean; the new test covers
  the stream reader and the axis-level refusal.
- **Collateral damage (ASK 4).** No product code, no project format and no command schema changed, so
  old projects load exactly as before; the test only adds assertions and no limit or check was added or
  loosened.
- **Not-real evidence (ASK 5).** Qt's documented contract for `QJsonValue::toDouble` plus the measured
  probe, and the reader's out-of-range sentinels at
  [ControlCommandsNoteExpression.cpp:211-215](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:211),
  with `logs/git-log-readStreamPoint.log` showing the sentinels were there from the first commit that
  contains the function.

## Other findings

Not fixed here, reported only:

- `note.expression_set`'s handler reads its axes with bare `toDouble()`
  ([ControlCommandsNoteExpression.cpp:384-392](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:384)),
  whose default is 0 for a non-number. It is safe today only because the same command declares
  `integerProperty` and the schema refuses a non-Double first; the handler-level default is latent
  fragility, not a present defect.
- `readStreamPoint()` rounds fractional points with `std::lround`
  ([:222-223](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-40/src/core/ControlCommandsNoteExpression.cpp:222)),
  so `{"tick": 5.7, "value": 63.6}` is stored as tick 6 / value 64. Outside this finding's subject and
  unchanged.
