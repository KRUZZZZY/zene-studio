FIXED

Cluster `new-p10-350-port`: **REAL**. A time typed into the sample editor's range fields reached
`std::llround` unguarded, so text whose frame count overflows `qint64` was accepted instead of
refused. The field then clamped the wrapped value into its own `[minimum, maximum]` (0..source
frames), which is the "accepted as zero" symptom. The guard follows the upstream fix
(`83113eda16`) in what it rejects; the clock is now read by per-shape helpers, split on this
branch because Gate 4 measured `timeFrom` at CCN 12.

## Send-back (round 2) addressed

- **Gate 4 was red on the previous commit.** With a real `lizard`, `tests/complexity-gate.sh
  --check` reported `REGRESSION: new function over target: lmms::gui::samplerange::timeFrom@131-149
  @src/gui/SampleRangeFields.cpp (CCN 12)` and exited 1 (logs/gate-1-complexity-before.log). The
  previous round's "all 8 gates PASS" was a **vacuous** pass: `lizard` was not installed, the gate
  printed no `REGRESSION:` line, and `feature_check.py`'s ratchet row only looks for those lines.
  Corrected this round: `lizard` was installed (`python3 -m venv /tmp/lgvenv` + `pip install
  lizard`; logs/venv-1-create.log, EXIT=0) and `PATH=/tmp/lgvenv/bin:$PATH` was exported for both
  the gate and `feature_check.py`. The complexity row below is measured, not empty.
- **`timeFrom` split into small helpers**: `parseSeconds`, `groupSeconds`,
  `hoursMinutesSeconds`, `minutesSeconds` and `clockSeconds`; `timeFrom` keeps the regex, the match
  test and the `checkedFrameOfSeconds` call. Measured by lizard on the file
  (logs/gate-3-lizard-file.log): `timeFrom` 3, `clockSeconds` 2, `hoursMinutesSeconds` 6,
  `minutesSeconds` 5, `groupSeconds` 2, `parseSeconds` 2; the highest CCN in the file is
  `frameFromText` 9. `tests/complexity-gate.sh --check` now exits 0
  (logs/gate-2-complexity-after.log). `tests/complexity-baseline.tsv` is untouched.
- **The byte-identity claim is withdrawn.** It described the previous, unsplit revision. The
  product file is no longer byte-identical to the upstream post-image; the behaviour it enforces is
  the same set of refusals, and the split leaves every shape's bounds unchanged (`clockShapesRead
  AsBefore`, below).

## Evidence for REAL (code before the fix, at the base commit 3436a808b6)

- `src/gui/SampleRangeFields.cpp:59-62` at the base: `frameOfSeconds()` computed
  `std::llround(seconds * max(1, sampleRate))` with no finiteness and no range check. `llround` of
  an out-of-range double is undefined.
- `src/gui/SampleRangeFields.cpp:116-129` at the base: `timeFrom()` parsed the clock's three groups
  with `toDouble()` and no `ok` flags (:122-124) and passed `h * 3600 + m * 60 + s` straight to
  `frameOfSeconds` (:126), so a failed or out-of-range parse was still a frame.
- Contract: `include/SampleRangeFields.h:68-71` — `frameFromText` returns "False for text that is
  none of them"; a 40-digit clock is not a representable frame.
- Why it reads as zero: `SampleFrameField::valueFromText` (`src/gui/SampleRangeFields.cpp:307-312`)
  clamps the parsed frame into the spin box range (`std::clamp<qint64>(frame, minimum(), maximum())`
  at :311, minimum 0, maximum the source frame count, set at `src/gui/SampleEditorDialog.cpp:291`).
- This box reproduces the wrap: `frames=4.410000e+44 llround=-9223372036854775808
  clamped_to_field=0` (logs/gui-2-llround-symptom.log, EXIT=0; `40 x '9'` at 44.1 kHz through the
  same expression and the same clamp).
- Not ALREADY-FIXED: `git merge-base --is-ancestor 83113eda16 HEAD` exited **1**, and the file at
  the base has neither the check nor the `ok` flags shown above.
- RED on the unfixed product (logs/test-3-reversed.log): `FAIL! :
  SampleEditorDialogTest::hugeTypedTimesAreRejected() '!samplerange::frameFromText(QString(40,
  QLatin1Char('9')), ctx, Unit::Time, &frame)' returned FALSE. ()` at
  `tests/src/gui/SampleEditorDialogTest.cpp(320)`, `Totals: 28 passed, 1 failed`, ctest EXIT=8.

## Fix

- `checkedFrameOfSeconds()` (`src/gui/SampleRangeFields.cpp:66-77`): returns false unless the
  frames are finite, >= 0 and strictly below `double(qint64 max)`. The bound is strict because
  `double(LLONG_MAX)` rounds up to 2^63; only then does it `llround`.
- The clock's three shapes, one helper each:
  - `parseSeconds()` (`:131-138`) — one group's text as a number, false when it is not one;
  - `groupSeconds()` (`:141-145`) — a group of the match, true and unchanged when absent;
  - `hoursMinutesSeconds()` (`:148-157`) — `h:mm:ss`, minutes and seconds under 60;
  - `minutesSeconds()` (`:160-168`) — `m:ss` (seconds under 60) or a bare number of seconds (any
    size);
  - `clockSeconds()` (`:171-174`) — dispatches on `capturedStart(2)`.
- `timeFrom()` (`:177-185`): the regex, the match test, `clockSeconds`, then
  `checkedFrameOfSeconds`. `frameOfSeconds()` (`:60-63`) is unchanged; the tick path keeps using it
  (see Completeness).

## Completeness: callers and siblings

- `timeFrom()` has one caller: the time branch of `frameFromText()` (`src/gui/SampleRangeFields.cpp:265`),
  which feeds `SampleFrameField::valueFromText` (`:307`) and `validate` (`:314`). No other product
  caller exists (fff multi_grep for `samplerange::frameFromText`/`stepFrames`).
- The sibling into the same conversion is the bars|beats path: `barsFrom` (`:188`) ->
  `frameOfTick` (`:95`) -> `frameOfSeconds`. It cannot overflow a frame count here: `tick_t` is
  `std::int32_t` (`include/LmmsTypes.h:35`), `MaxTick` is 2,147,483,647 ticks
  (`src/core/MusicalTime.cpp:45`), every typed part is parsed with `toInt` and bounded by
  `MaxTick` / the meter (`src/core/MusicalTime.cpp:238-262`), and decimal bars are bounded by
  `MaxTick` too (`:205`). At the 10 BPM floor (`include/Song.h:78`) that is 8 ticks a second, so
  2.15e9 ticks = 2.7e8 s = 1.2e13 frames, five orders of magnitude below 2^63. The test pins it:
  the largest bar (`11184810.1.1`) and a `1.5 bars` length still parse (test lines 336-340).
- The samples unit already checked `toLongLong` (`src/gui/SampleRangeFields.cpp:121-128`), so an
  overflowing `123... smp` was refused before and after.
- `stepFrames` (`:271-280`) is the other caller of `frameOfTick`; it converts the constant 12-tick
  step, not typed text.
- No header changed, so no other including target needed a rebuild; both targets that link the
  object (`zene`, `SampleEditorDialogTest`) were rebuilt in every step below.

## Test matrix

`tests/src/gui/SampleEditorDialogTest.cpp:309-347`, slot `hugeTypedTimesAreRejected`:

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

`tests/src/gui/SampleEditorDialogTest.cpp:349-370`, slot `clockShapesReadAsBefore` (the split's
behaviour pin; passes on the base and after the fix):

| Shape | Input | Expected | Line |
|---|---|---|---|
| bare seconds, above 60 | `90`, `61` | accepted as seconds (90 * Rate, 61 * Rate) | 357-360 |
| `m:ss` with seconds >= 60 | `1:75` | refused | 361 |
| `h:mm:ss` with minutes >= 60 | `1:75:00` | refused | 362 |
| `h:mm:ss` with seconds >= 60 | `1:00:75` | refused | 363 |
| `m:ss` | `1:30` | 90 * Rate | 364-365 |
| `h:mm:ss` | `1:02:03` | 3723 * Rate | 366-367 |
| `m:ss.mmm` | `0:00.250` | Rate / 4 | 368-369 |

Failure and exhaustion are the same clock conversion; the reconfiguration paths are the unit switch
(the dialog test runs it in `Time`, and `typedValuesSetTheRange` switches to `Samples`) and
`setFormat`, which only calls `stepFrames` (unchanged). No audio-thread code exists on this path
(widget parsing only). Supported builds: only `<limits>`, `std::isfinite`, `std::llround` and
`Q_INT64_C` are used, all available to the Qt 5.15 / MSVC builds.

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-350-port.r3/logs`)

`WT` is `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-350-port`;
`LOG` is the folder above. Each command ran from `WT` unless it `cd`s to `build/tests`.

| Step | Command | Log | Observed | EXIT |
|---|---|---|---|---|
| lizard for the gate | `python3 -m venv /tmp/lgvenv && /tmp/lgvenv/bin/pip install lizard` | venv-1-create.log | `Successfully installed lizard-1.26.1` | 0 |
| Gate 4 before the split | `PATH=/tmp/lgvenv/bin:$PATH bash tests/complexity-gate.sh --check > LOG/gate-1-complexity-before.log 2>&1; echo EXIT=$?` | gate-1-complexity-before.log | `REGRESSION: ... timeFrom@131-149 ... (CCN 12)` | 1 |
| Gate 4 after the split | `PATH=/tmp/lgvenv/bin:$PATH bash tests/complexity-gate.sh --check > LOG/gate-2-complexity-after.log 2>&1; echo EXIT=$?` | gate-2-complexity-after.log | `PASS (check mode: no regressions; baseline not written)` | 0 |
| per-function CCN | `/tmp/lgvenv/bin/lizard src/gui/SampleRangeFields.cpp --CCN 1 > LOG/gate-3-lizard-file.log 2>&1` | gate-3-lizard-file.log | the CCN table quoted above; lizard exits 1 when it reports warnings (19 in this file) | 1 (warnings, not a gate) |
| GREEN build | `cmake --build build --target zene SampleEditorDialogTest -j4 > LOG/build-1.log 2>&1; echo EXIT=$?` | build-1.log | `Built target zene`, `Built target SampleEditorDialogTest` | 0 |
| GREEN test | `cd build/tests && ctest -R SampleEditorDialogTest --output-on-failure > LOG/test-1-green.log 2>&1; echo EXIT=$?` | test-1-green.log | 1/1 passed | 0 |
| GREEN per-case | `cd build/tests && ./SampleEditorDialogTest > LOG/test-2-green-detail.log 2>&1; echo EXIT=$?` | test-2-green-detail.log | `PASS : hugeTypedTimesAreRejected()`, `PASS : clockShapesReadAsBefore()`, `Totals: 29 passed, 0 failed` | 0 |
| 4b save patch | `git diff 3436a808b6 -- src/gui/SampleRangeFields.cpp > LOG/fix.patch` | fix.patch (102 lines) | product-only diff from the base commit | 0 |
| 4b reverse | `git apply -R LOG/fix.patch` | shell output this session | `timeFrom` back at :116, no `checkedFrameOfSeconds` | 0 |
| 4b reverse build | `cmake --build build --target zene SampleEditorDialogTest -j4 > LOG/build-2-reversed.log 2>&1; echo EXIT=$?` | build-2-reversed.log | both targets built | 0 |
| 4b reverse test | `cd build/tests && ctest -R SampleEditorDialogTest --output-on-failure > LOG/test-3-reversed.log 2>&1; echo EXIT=$?` | test-3-reversed.log | `FAIL!` at `SampleEditorDialogTest.cpp(320)`, 28 passed, 1 failed | 8 |
| 4b reapply | `git apply LOG/fix.patch` | shell output this session | `checkedFrameOfSeconds` back at :66 | 0 |
| 4b restore build | `cmake --build build --target zene SampleEditorDialogTest -j4 > LOG/build-3-restored.log 2>&1; echo EXIT=$?` | build-3-restored.log | both targets built | 0 |
| 4b restore test | `cd build/tests && ctest -R SampleEditorDialogTest --output-on-failure > LOG/test-4-restored.log 2>&1; echo EXIT=$?` | test-4-restored.log | `100% tests passed out of 1` | 0 |
| family test | `cd build/tests && ctest -R SampleEditor --output-on-failure > LOG/test-5-family.log 2>&1; echo EXIT=$?` | test-5-family.log | `100% tests passed out of 2` | 0 |
| gates | `PATH=/tmp/lgvenv/bin:$PATH FEATURE_CHECK_LOG_DIR=LOG/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOG/gate-4-feature-check.log 2>&1; echo EXIT=$?` | gate-4-feature-check.log; LOG/gates/complexity.log | 8 rows PASS, `RESULT: PASS`; the complexity log ends `PASS (check mode: no regressions)` after measuring the fork | 0 |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 LOG/sample-editor-shot.py WT/build/zene LOG/gui-shots > LOG/gui-1-shot.log 2>&1; echo EXIT=$?` | gui-1-shot.log | editor `{from: 441, to: 882, length: 441, unit: samples}`; shots 815x331 and 1600x1000 | 0 |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py WT new-p10-350-port` | check-1-final.log | run after this commit; its table is in the log | see log |

GUI evidence: `logs/gui-shots/sample-editor.png` is the real `SampleEditorDialog` rendered through
the control socket's `window.screenshot` with `window: "active"` after `window.sample_editor` opened
it on a bounced clip; the image shows Start `441 smp`, End `882 smp`, Length `441 smp`, Units
`Samples`. sha256 `b2e149b6b1ed12a15297b191579cb27c46f36dfa361e4cb7a959aa7888af4a46` (815x331 PNG;
`logs/gui-shots/main.png` sha256 `71569fe47324c36d8aabf15b2fba47feda50ccc073b2e3ff17e1d139a4e69375`,
1600x1000). It was re-rendered this round from the restored build (gui-1-shot.log, EXIT=0) and its
bytes are identical to the round-2 render of the same dialog.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
  (patch from the base commit): test-3-reversed.log, `FAIL!` at line 320, ctest EXIT=8. Restored:
  test-4-restored.log, 1/1 passed, EXIT=0; per-case `PASS : hugeTypedTimesAreRejected()` in
  test-2-green-detail.log, EXIT=0. The assertions that carry the proof are the parser ones (lines
  320-330); the dialog assertions (343-346) are a user-path guard.
- **Deterministic.** No clock, sleep, timer or thread is used. The seam is the pure parser
  `samplerange::frameFromText` with a fixed `Context` (sample rate 44100, and 1 at the exact
  2^63 boundary), and the dialog assertions type fixed strings with `QTest::keyClicks` into the
  real `SampleFrameField`. The only engine dependency, the song tempo for the bars and length
  checks, is the same fixed default the neighbouring `textReadsAndTypesInEachUnit` already uses.
- **Cause and complete, and Gate 4 non-vacuous.** The cause is the unchecked `llround` plus the
  unchecked `toDouble`; the guard is at that level, and the clock's shapes are read by helpers
  whose CCNs are 2-6 (`timeFrom` 3, highest in the file 9), measured with lizard and gated by
  `tests/complexity-gate.sh --check` exiting 0. The earlier vacuous "gates PASS" is corrected
  above: with lizard absent the ratchet row could not see the CCN 12 function. Callers
  (`valueFromText`, `validate`), the sibling tick path (numerically bounded, above), the samples
  path (already checked) and `stepFrames` are enumerated in Completeness.
- **No collateral damage.** In-range clock text runs the same arithmetic per shape (`h*3600 +
  m*60 + s`, `m*60 + s`, or `s`, times `max(1, sampleRate)`, then `llround`); only values at or
  past 2^63 frames or with a failed parse change from "accepted" to "refused".
  `clockShapesReadAsBefore` pins every shape's bound, including bare seconds above 60 (`90`, `61`),
  which the split must not reject. `999999999:00:00` (about 1.6e17 frames), the largest bar and a
  decimal-bars length are still accepted, and the dialog's normal typed value still applies. No
  saved data, project format or load path is touched; the parser is only fed by typing. No new
  limit applies to another caller: `checkedFrameOfSeconds` is called only from `timeFrom`, which
  can never produce a negative number (the regex has no sign), so the `>= 0` bound rejects nothing
  that reaches it. `tests/complexity-baseline.tsv` is untouched.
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
