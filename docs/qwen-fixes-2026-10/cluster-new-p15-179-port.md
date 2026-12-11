FIXED

Cluster `new-p15-179-port`: "Port: Extremely large time text overflows frame
conversion". **REAL.** A huge time typed into a MusicalTime field reached an
unchecked double-to-`tick_t` cast in `TempoMap::tickAtSeconds`, which is
undefined behaviour past `INT32_MAX` (INT32_MIN on x86-64) and wrapped to a
negative tick; from a late origin the wrap landed on a small positive tick a
field accepted. Fixed at both layers: `TempoMap::tickAtSeconds` saturates at
`MaxTick` through a checked clamp, and `MusicalTime::timeFrom` refuses a typed
span whose end is past the last tick instead of accepting the saturated tick.
A prior port (`new-p10-350`) already guarded the sample editor's
seconds-to-frames leg (`checkedFrameOfSeconds`); this cluster is the adjacent
seconds-to-ticks leg it left open.

## Evidence for REAL (code before the fix)

- `src/core/TempoMap.cpp:306` (pre-fix): `cursor + static_cast<tick_t>(segmentTicks(...))`
  converted an unbounded double to `int32` (`include/LmmsTypes.h:35`,
  `tick_t = std::int32_t`). `1e9` seconds at 120 BPM is already 9.6e10 ticks,
  far past the grid (scratch repro this session, EXIT=0: every huge case cast
  to `-2147483648`).
- `src/core/MusicalTime.cpp:231` (pre-fix): `timeFrom` fed typed seconds
  straight into that conversion; its only guard was `tick < 0`, which the wrap
  from a late origin defeats (see RED below).
- RED on the unfixed product (logs/test-3-red3.log, ctest EXIT=8):
  `TempoMapTest::tickAtSecondsSaturatesPastTheTickGrid` — actual
  `-2147482879` for `infinity()`, expected `2147483647`; and
  `RecordingPassTest::hugeTypedTimesAreRefusedAtTheTickGrid` —
  `positionFromText("999999999:00:00", origin=MaxTick-1000)` returned TRUE
  (accepted as a wrapped position near tick 1002).

## Fix

- `src/core/TempoMap.cpp`: new `clampedTick()` (checked before the cast:
  non-positive/NaN -> 0, at/past `MaxTick` -> `MaxTick`, else truncating cast);
  `tickAtSeconds` refuses non-positive/NaN input up front (`!(seconds > 0.0)`
  covers NaN), keeps the cursor addition in double so it cannot overflow
  `tick_t`, and returns `MaxTick` immediately when the estimate saturates
  (skipping the +/-1 correction, which would read past the grid).
  `tickAtFrame` inherits the saturation through `tickAtSeconds`.
- `src/core/MusicalTime.cpp`: `timeFrom` refuses (`false`, `*out` untouched)
  when the target time is non-finite or at/past `secondsAt(MaxTick)`. Callers
  already treat `false` as "keep the old value" (`SampleFrameField::valueFromText`
  `:310`, `TakeLanesPanel` field `:80`, Inspector/Transport fields), so a huge
  typed time is an intermediate/rejected edit, never a silent jump.
- No header changed; only the two `.cpp` bodies. Both are fork sources already
  listed in `tests/fork-sources.txt` (`src/core/MusicalTime.cpp`,
  `src/core/TempoMap.cpp`); divergence rows appended to
  `tests/upstream-modifications.txt` in this commit (file ends with a newline).

## Completeness: callers and siblings

Every `tickAtSeconds`/`tickAtFrame` caller (fff + tree scan):

- `src/gui/SampleRangeFields.cpp:92` (`tickOfFrame`): frames-bounded input;
  seconds now saturate at `MaxTick` instead of wrapping negative — the field
  clamps to its spin range as before.
- `src/core/BounceInPlace.cpp:224`, `src/core/VideoReference.cpp:126`,
  `src/core/ControlCommandsVideoRender.cpp:122`: render/video paths bounded
  by real frame/tick counts; saturation is unreachable there and strictly
  safer than the INT32_MIN wrap.
- `src/core/MusicalTime.cpp:117` (`tickAtSeconds` helper): the typed-text
  path, guarded by the new `timeFrom` refusal, so saturation never reaches a
  field as an accepted huge position.

Sibling typed inputs that were already bounded and stay unchanged:
`secondsFrom` (`MusicalTime.cpp:213-222`, `toInt` hours + <60 tails),
`ticksFrom` (`:192-199`, `toLongLong` + `<= MaxTick`), `decimalBarsFrom`
(`:201-208`), `barsBeatsFrom`/`partIn` (`:238-270`), and the sample editor's
`checkedFrameOfSeconds` (`SampleRangeFields.cpp:66-77`, prior port). The
`SampleRangeFields::tickOfFrame` song-less cast (`:91`) takes a frame count
from a real clip, not typed text. `frameOfSeconds`/`clockText` `llround`
calls take frame/tick-bounded values (max tick ~1.2e13 frames at the 10 BPM
floor); the only unbounded typed-time leg was the two fixed here.

User-path note: the sample editor's clock leg already refuses huge text
(prior port, pinned by `SampleEditorDialogTest::hugeTypedTimesAreRejected`,
still passing below); this fix covers the MusicalTime fields (Inspector,
transport position, take-lane field, item list) and the shared converter.

## Test matrix

`tests/src/core/TempoMapTest.cpp:853`, `tickAtSecondsSaturatesPastTheTickGrid`:

| Path | Input | Expected | RED (unfixed) |
|---|---|---|---|
| exhaustion | `infinity()` on mapped + empty map | `MaxTick` | `-2147482879` |
| exhaustion | `1e30` | `MaxTick` | cast INT32_MIN |
| failure | `NaN`, `-1e30` | `0` | cast INT32_MIN / corrected negative |
| boundary, exact | `secondsAtTick(MaxTick)` round-trips | `MaxTick` | passed before and after |
| sibling | `tickAtFrame(INT32_MAX frames)` | `MaxTick` | cast path |

`tests/src/core/RecordingPassTest.cpp:347`,
`hugeTypedTimesAreRefusedAtTheTickGrid` (120 BPM, deterministic, no clock):

| Path | Input | Expected |
|---|---|---|
| exhaustion | `999999999:00:00` position + length at origin 0 | refused, `*out` untouched |
| exhaustion | 400 x `'9'` bare seconds | refused |
| wrap-to-positive | same huge clock at origin `MaxTick-1000` | refused (RED: accepted) |
| boundary, just under | `positionText(MaxTick-1000)` round-trip | accepted, same tick |

Regression coverage exists upstream-of-this-change in
`theTimeFormatReadsAndTypesMusicalTime` (round-trips at 0..12345) and passes
unchanged; the new slots fail without the product diff (see 4b).

Audio-thread: none. Both functions run on the UI/parse path
(`MusicalTime.h:46` "Called on the UI thread only"); the clamp is branch-only
arithmetic, no allocation/lock/log. Undo/commands: no new command, no undo
step; refusal keeps the field's previous value (one honest no-op edit).

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-179-port.r4/logs`)

| Step | Command | Log | Observed | EXIT |
|---|---|---|---|---|
| RED build | `cmake --build build --target TempoMapTest RecordingPassTest -j4 > LOG/build-1-red.log 2>&1; echo EXIT=$?` | build-1-red.log | built | 0 |
| RED run | `ctest -R "^(TempoMapTest\|RecordingPassTest)$" --output-on-failure > LOG/test-1-red.log 2>&1; echo EXIT=$?` (from `build/tests`) | test-1-red.log | TempoMapTest FAIL (infinity -> -2147482879); RecordingPassTest variant not yet tightened | 8 |
| RED2 run | `./RecordingPassTest hugeTypedTimesAreRefusedAtTheTickGrid > LOG/test-2-red2.log` | test-2-red2.log | slot passed (hours part overflowed `toInt` first) — string tightened to `999999999:00:00` | 0 |
| RED3 build+run | rebuild `RecordingPassTest TempoMapTest` (build-3-red3.log EXIT=0); `ctest -R "^(TempoMapTest\|RecordingPassTest)$" > LOG/test-3-red3.log` | test-3-red3.log | both slots FAIL as quoted above, 0% passed | 8 |
| GREEN build | `cmake --build build --target zene TempoMapTest RecordingPassTest -j4 > LOG/build-4-green.log 2>&1; echo EXIT=$?` | build-4-green.log | `zene` + both tests built | 0 |
| GREEN run | `ctest -R "^(TempoMapTest\|RecordingPassTest)$" --output-on-failure > LOG/test-4-green.log 2>&1; echo EXIT=$?` | test-4-green.log | 100% passed out of 2 | 0 |
| 4b save | `git diff -- src/core/TempoMap.cpp src/core/MusicalTime.cpp > LOG/fix.patch` | fix.patch (60 lines) | product-only diff | 0 |
| 4b reverse | `git apply -R LOG/fix.patch` | shell | reverted | 0 |
| 4b reverse build | `cmake --build build --target TempoMapTest RecordingPassTest -j4 > LOG/build-5-reversed.log 2>&1; echo EXIT=$?` | build-5-reversed.log | built | 0 |
| 4b reverse test | `ctest -R "^(TempoMapTest\|RecordingPassTest)$" --output-on-failure > LOG/test-5-reversed.log 2>&1; echo EXIT=$?` | test-5-reversed.log | both slots FAIL (same lines as RED3) | 8 |
| 4b reapply | `git apply LOG/fix.patch` | shell | restored | 0 |
| 4b restore build | `cmake --build build --target zene TempoMapTest RecordingPassTest -j4 > LOG/build-6-restored.log 2>&1; echo EXIT=$?` | build-6-restored.log | built | 0 |
| 4b restore test | `ctest -R "^(TempoMapTest\|RecordingPassTest)$" --output-on-failure > LOG/test-6-restored.log 2>&1; echo EXIT=$?` | test-6-restored.log | 100% passed | 0 |
| family | build `TempoMapPersistenceTest ControlTempoMapCommandsTest TempoMapPanelTest SampleEditorDialogTest` (build-7-family.log EXIT=0); `ctest -R TempoMap > LOG/test-8-family2.log` EXIT=0 (5/5); `ctest -R "^SampleEditorDialogTest$" > LOG/test-9-sample.log` EXIT=0 | test-8-family2.log, test-9-sample.log | 100% passed | 0 |
| gates | `FEATURE_CHECK_LOG_DIR=LOG/gates python3 .../feature_check.py <worktree> > LOG/gate-feature-1.log 2>&1; echo EXIT=$?` | gate-feature-1.log | 8 rows PASS, `RESULT: PASS` | 0 |
| lizard | `lizard src/core/TempoMap.cpp src/core/MusicalTime.cpp tests/... --CCN 1 > LOG/gate-lizard.log` | gate-lizard.log | `clampedTick` CCN 3, `tickAtSeconds` 6, MusicalTime `timeFrom` 5, new test slots CCN 1 | 1 (file warnings, not a gate) |

Note on the first family attempt (test-7-family.log, EXIT=8): three binaries
were simply not built yet in this worktree (`Not Run`), not failures; after
building them the family passes 5/5.

## Self-check

- **Regression test fails without the fix, passes with it.** Proven twice:
  the RED3 run on the unfixed product and the 4b reverse run (test-5-reversed.log,
  EXIT=8, both slots FAIL at the quoted lines) vs GREEN/restored runs
  (EXIT=0, 100%). The assertions are the parser/converter ones, deterministic
  fixed inputs at a fixed 120 BPM; no wall clock, sleep, timer or thread seam.
- **Cause and complete.** The cause is one unchecked double-to-`tick_t` cast
  in the shared converter; the clamp sits there so every caller (MusicalTime,
  sample-range ticks, bounce, video) inherits it, and the typed-text refusal
  sits in `timeFrom` so saturation is never presented as a valid huge
  position. All callers/siblings enumerated above; in-range arithmetic is
  byte-identical (truncation + the same +/-1 correction; the `MaxTick`
  early-return only fires where the old code read past the grid and wrapped).
- **No collateral damage.** Old projects load/save through untouched paths
  (fix is parse/conversion-time only). In-range typed times, the formatter
  round-trip near `MaxTick`, the largest bar, decimal bars and the sample
  editor's clock shapes all still pass (family + sample runs above). The new
  refusal applies only where no tick exists; the converter saturation only
  where the old result was undefined. No new limit reaches edit/command code
  (callers still validate against `MaxSongLength` etc. as before), and no
  saved-data shape changes.
- **Realtime/undo/commands.** UI-thread parse only; no allocation, lock, log
  or wait added; no control command added or changed, so the
  ControlCommandsSnapshot canary is untouched; refusal is a no-op edit (the
  field keeps its value), so undo stays one honest step. Local TSan does not
  run on this box (per the brief); the change is pure arithmetic inspection —
  no shared state, no race introduced.
- **ALREADY-FIXED/FALSE-POSITIVE:** not claimed; RED above shows the unfixed
  branch wrapping/accepting. The sibling sample-editor clock leg was already
  fixed by `new-p10-350` and is cited, not re-claimed.
- **Platforms:** only `<limits>`/`std::isfinite` (already used in this TU /
  neighbouring files), available to the Qt 5.15 and MSVC builds.

## Other findings

- Not in this cluster, not fixed (read-only notes from the sibling sweep):
  `SampleRangeFields::secondsAfterOrigin` (`src/gui/SampleRangeFields.cpp:84`)
  adds `context.origin + tick` in `tick_t`; a clip near the tick bound plus a
  long typed range could wrap that addition. The bars path there is bounded
  by the tick parser, so this needs a near-bound clip start to matter.
- `MusicalTime::timeText` / `SampleRangeFields::clockText` `llround` their
  seconds input; callers pass tick/frame-bounded values, so no typed-text
  path reaches them unbounded. Noted for the next patrol, not changed here.
