FIXED

Cluster `new-p10-350-port`: **REAL**. A time typed into the sample editor's range fields reached
`std::llround` unguarded, so text whose frame count overflows `qint64` was accepted instead of
refused. The field then clamped the wrapped value into its own `[minimum, maximum]` (0..source
frames), which is the "accepted as zero" symptom. The fix is the accepted upstream change, ported
by hand to this branch and byte-identical to it (`src/gui/SampleRangeFields.cpp` blob
`5f76adf26a`, the post-image of `83113eda16`).

## Evidence for REAL (code before this commit)

- `src/gui/SampleRangeFields.cpp:59-62` at `HEAD`: `frameOfSeconds()` computed
  `std::llround(seconds * max(1, sampleRate))` with no finiteness and no range check. `llround` of
  an out-of-range double is undefined.
- `src/gui/SampleRangeFields.cpp:116-129` at `HEAD`: `timeFrom()` parsed the clock's three groups
  with `toDouble()` and no `ok` flags (:122-124) and passed `h * 3600 + m * 60 + s` straight to
  `frameOfSeconds` (:126), so a failed or out-of-range parse was still a frame.
- Contract: `include/SampleRangeFields.h:68-71` — `frameFromText` returns "False for text that is
  none of them"; a 40-digit clock is not a representable frame.
- Why it reads as zero: `SampleFrameField::valueFromText` (`src/gui/SampleRangeFields.cpp:271-275`)
  clamps the parsed frame into the spin box range (`std::clamp<qint64>(frame, minimum(), maximum())`,
  minimum 0, maximum the source frame count, set at `src/gui/SampleEditorDialog.cpp:291`).
- This box reproduces the wrap: `frames=4.410000e+44 llround=-9223372036854775808
  clamped_to_field=0` (logs/gui-2-llround-symptom.log, EXIT=0; the value is `40 x '9'` at 44.1 kHz
  through the same expression and the same clamp).
- Not ALREADY-FIXED: `git merge-base --is-ancestor 83113eda16 HEAD` exited **1**, and the file at
  `HEAD` has neither the check nor the `ok` flags shown above.
- RED on the unfixed product (logs/test-1-red.log): `FAIL! :
  SampleEditorDialogTest::hugeTypedTimesAreRejected() '!samplerange::frameFromText(QString(40,
  QLatin1Char('9')), ctx, Unit::Time, &frame)' returned FALSE. ()` at
  `tests/src/gui/SampleEditorDialogTest.cpp(320)`, `Totals: 27 passed, 1 failed`, ctest EXIT=8.

## Fix

- New `checkedFrameOfSeconds()` (`src/gui/SampleRangeFields.cpp:66-77`): returns false unless the
  frames are finite, >= 0 and strictly below `double(qint64 max)`. The bound is strict because
  `double(LLONG_MAX)` rounds up to 2^63; only then does it `llround`.
- `timeFrom()` (`src/gui/SampleRangeFields.cpp:131-149`): the hours, minutes and seconds `toDouble`
  calls take `ok` flags and any failed parse returns false; the absent minutes group is 0, not a
  failure; the total goes through `checkedFrameOfSeconds`.
- `frameOfSeconds()` (`:60-63`) is unchanged; the tick path keeps using it (see Completeness).

## Completeness: callers and siblings

- `timeFrom()` has one caller: the time branch of `frameFromText()` (`src/gui/SampleRangeFields.cpp:228-232`),
  which feeds `SampleFrameField::valueFromText` (`:271`) and `validate` (`:278`). No other product
  caller exists (fff multi_grep for `samplerange::frameFromText`/`stepFrames`).
- The sibling into the same conversion is the bars|beats path: `barsFrom` (`:152`) ->
  `frameOfTick` (`:95`) -> `frameOfSeconds`. It cannot overflow a frame count here: `tick_t` is
  `std::int32_t` (`include/LmmsTypes.h:35`), `MaxTick` is 2,147,483,647 ticks
  (`src/core/MusicalTime.cpp:45`), every typed part is parsed with `toInt` and bounded by
  `MaxTick` / the meter (`src/core/MusicalTime.cpp:238-262`), and decimal bars are bounded by
  `MaxTick` too (`:205`). At the 10 BPM floor (`include/Song.h:78`) that is 8 ticks a second, so
  2.15e9 ticks = 2.7e8 s = 1.2e13 frames, five orders of magnitude below 2^63. The test pins it:
  the largest bar (`11184810.1.1`) and a `1.5 bars` length still parse (test lines 336-340).
- The samples unit already checked `toLongLong` (`src/gui/SampleRangeFields.cpp:121-128`), so an
  overflowing `123... smp` was refused before and after.
- `stepFrames` (`:235-245`) is the other caller of `frameOfTick`; it converts the constant 12-tick
  step, not typed text.
- No header changed, so no other including target needed a rebuild; both targets that link the
  object (`zene`, `SampleEditorDialogTest`) were rebuilt in every step below.
- No control command, undo, save/load, audio-thread or realtime code is touched.

## Test matrix (tests/src/gui/SampleEditorDialogTest.cpp:309-347, slot `hugeTypedTimesAreRejected`)

| Path | Input | Expected | Line |
|---|---|---|---|
| exhaustion: clock finite in double, frames overflow | 40 x `'9'` | refused | 320 |
| exhaustion: clock past double range | 400 x `'9'` | refused (never 0) | 322 |
| exhaustion: huge hours, one colon | `999999999999999999999:00` | refused | 323 |
| exhaustion: huge hours, two colons | `999999999999999999999:00:00` | refused | 324 |
| boundary, just under: `2^63 - 2048` seconds at 1 frame/s | `2562047788015215:00:00` | accepted, frame `9223372036854773760` | 328-329 |
| boundary, just over: `2^63 + 2048` seconds at 1 frame/s | `2562047788015216:00:00` | refused | 330 |
| normal large value: about 1.6e17 frames at 44.1 kHz | `999999999:00:00` | accepted, frame > 0 | 332-333 |
| sibling: largest bar the tick parser allows | `11184810.1.1` | accepted, frame > 0 | 336 |
| sibling: a length in decimal bars | `1.5 bars`, length, at 0 | equals llround(secondsAtTick(288) * Rate) | 339-340 |
| real dialog, refusal keeps the range | type 40 x `'9'` into "Range start" | `view()->from()` stays 4410 | 343-344 |
| real dialog, normal typed time still applies | type `0:00.250` into "Range start" | `view()->from()` = Rate / 4 | 345-346 |

Failure and exhaustion are the same clock conversion; the reconfiguration paths are the unit
switch (the dialog test runs it in `Time`, and `typedValuesSetTheRange` switches to `Samples`) and
`setFormat`, which only calls `stepFrames` (unchanged). No audio-thread code exists on this path
(widget parsing only). Supported builds: only `<limits>`, `std::isfinite`, `std::llround` and
`Q_INT64_C` are used, all available to the Qt 5.15 / MSVC builds.

## Commands and exit codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-350-port.r2/logs`)

| Step | Command | Log | Observed | EXIT |
|---|---|---|---|---|
| RED build (unfixed product) | `cmake --build build --target zene SampleEditorDialogTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` | build-1.log | `Built target SampleEditorDialogTest` | 0 |
| RED test | `cd build/tests && ctest -R SampleEditorDialogTest --output-on-failure > logs/test-1-red.log 2>&1; echo EXIT=$?` | test-1-red.log | 27 passed, 1 failed; FAIL at line 320 | 8 |
| GREEN build | `cmake --build build --target zene SampleEditorDialogTest -j4 > logs/build-2-green.log 2>&1; echo EXIT=$?` | build-2-green.log | rebuilt `gui/SampleRangeFields.cpp.o`, relinked `zene` | 0 |
| GREEN test | `cd build/tests && ctest -R SampleEditorDialogTest --output-on-failure > logs/test-2-green.log 2>&1; echo EXIT=$?` | test-2-green.log | 1/1 passed | 0 |
| GREEN per-case | `cd build/tests && ./SampleEditorDialogTest > logs/test-3-green-detail.log 2>&1; echo EXIT=$?` | test-3-green-detail.log | `PASS : hugeTypedTimesAreRejected()`, `Totals: 28 passed, 0 failed` | 0 |
| family build | `cmake --build build --target SampleEditorDocsTest -j4 > logs/build-3-family.log 2>&1; echo EXIT=$?` | build-3-family.log | `Built target SampleEditorDocsTest` | 0 |
| family test | `cd build/tests && ctest -R SampleEditor --output-on-failure > logs/test-4-family.log 2>&1; echo EXIT=$?` | test-4-family.log | 2/2 passed | 0 |
| 4b save patch | `git diff -- src/gui/SampleRangeFields.cpp > logs/fix.patch` | fix.patch (57 lines) | product-only diff | 0 |
| 4b reverse | `git apply -R logs/fix.patch` | shell output this session | clean reversal, only the test file left modified | 0 |
| 4b reverse build | `cmake --build build --target zene SampleEditorDialogTest -j4 > logs/build-4-reversed.log 2>&1; echo EXIT=$?` | build-4-reversed.log | recompiled `gui/SampleRangeFields.cpp.o` | 0 |
| 4b reverse test | `cd build/tests && ctest -R SampleEditorDialogTest --output-on-failure > logs/test-5-reversed.log 2>&1; echo EXIT=$?` | test-5-reversed.log | `FAIL!` at `SampleEditorDialogTest.cpp(320)`, 27 passed, 1 failed | 8 |
| 4b reapply | `git apply logs/fix.patch` | shell output this session | clean application | 0 |
| 4b restore build | `cmake --build build --target zene SampleEditorDialogTest -j4 > logs/build-5-restored.log 2>&1; echo EXIT=$?` | build-5-restored.log | recompiled, relinked | 0 |
| 4b restore test | `cd build/tests && ctest -R SampleEditorDialogTest --output-on-failure > logs/test-6-restored.log 2>&1; echo EXIT=$?` | test-6-restored.log | 1/1 passed | 0 |
| gates | `FEATURE_CHECK_LOG_DIR=logs/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1-feature-check.log 2>&1; echo EXIT=$?` | gate-1-feature-check.log | all 8 gates PASS, `RESULT: PASS` | 0 |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 logs/sample-editor-shot.py build/zene logs/gui-shots > logs/gui-1-shot.log 2>&1; echo EXIT=$?` | gui-1-shot.log | editor `{from: 441, to: 882, length: 441, unit: samples}`; shots 815x331 and 1600x1000 | 0 |
| symptom | `logs/scratch/llround-check > logs/gui-2-llround-symptom.log 2>&1; echo EXIT=$?` | gui-2-llround-symptom.log | `llround=-9223372036854775808 clamped_to_field=0` | 0 |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-350-port` | check-3-final.log | run after this commit; its table is in the log | see log |

GUI evidence: `logs/gui-shots/sample-editor.png` is the real `SampleEditorDialog` rendered through
the control socket's `window.screenshot` with `window: "active"` after `window.sample_editor` opened
it on a bounced clip; the image shows Start `441 smp`, End `882 smp`, Length `441 smp`, Units
`Samples`. sha256 `b2e149b6b1ed12a15297b191579cb27c46f36dfa361e4cb7a959aa7888af4a46`
(815x331 PNG; `logs/gui-shots/main.png` sha256
`71569fe47324c36d8aabf15b2fba47feda50ccc073b2e3ff17e1d139a4e69375`, 1600x1000).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
  (4b): test-5-reversed.log, `FAIL!` at line 320, ctest EXIT=8. Restored (4b):
  test-6-restored.log, 1/1 passed, EXIT=0; per-case PASS in test-3-green-detail.log, EXIT=0. The
  same test also failed before the first build of the fix (test-1-red.log, EXIT=8).
- **Deterministic.** No clock, sleep, timer or thread is used. The seam is the pure parser
  `samplerange::frameFromText` with a fixed `Context` (sample rate 44100, and 1 at the exact
  2^63 boundary), and the dialog assertions type fixed strings with `QTest::keyClicks` into the
  real `SampleFrameField`. The only engine dependency, the song tempo for the bars and length
  checks, is the same fixed default the neighbouring `textReadsAndTypesInEachUnit` already uses.
- **Cause and complete.** The cause is the unchecked `llround` plus the unchecked `toDouble` in
  `timeFrom`; both are fixed at that level. Callers (`SampleFrameField::valueFromText`,
  `validate`), the sibling tick path (numerically bounded, above), the samples path (already
  checked) and `stepFrames` are enumerated in Completeness. The product file is byte-identical to
  the accepted upstream fix (`index 18595598a4..5f76adf26a`).
- **No collateral damage.** In-range clock text runs the same arithmetic (`h*3600 + m*60 + s`,
  times `max(1, sampleRate)`, then `llround`); only values at or past 2^63 frames or with a failed
  parse change from "accepted" to "refused". `999999999:00:00` (about 1.6e17 frames) is still
  accepted, the largest bar and a decimal-bars length are still accepted, and the dialog's normal
  typed value still applies. No saved data, project format or load path is touched; the parser is
  only fed by typing. No new limit applies to another caller: `checkedFrameOfSeconds` is called
  only from `timeFrom`, which can never produce a negative number (the regex has no sign), so the
  `>= 0` bound rejects nothing that reaches it.
- **ALREADY-FIXED/FALSE-POSITIVE:** not claimed; the RED run above shows the unfixed branch
  accepting the overflowing text.

## Other findings

- Not in this cluster, not fixed: `musicaltime::timeFrom` (`src/core/MusicalTime.cpp:227-235`)
  sends a typed time through `TempoMap::tickAtSeconds`, whose
  `static_cast<tick_t>(segmentTicks(...))` (`src/core/TempoMap.cpp:306`) converts an unbounded
  double to `int32` for huge input. A wrapped negative estimate is then refused by the
  `tick < 0` check, so I have not seen it reach the user; the conversion itself is still undefined
  for out-of-range input. Reading only, no test run, not part of this finding.
- `secondsAfterOrigin` (`src/gui/SampleRangeFields.cpp:80-85`) adds `context.origin + tick` in
  `tick_t` (int32); a clip starting near the tick bound plus a long typed range could wrap that
  addition. Not reachable with a normal project and not this finding; untested here.
