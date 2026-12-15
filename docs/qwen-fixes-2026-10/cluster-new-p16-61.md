FIXED

# Cluster new-p16-61 — DrumSynth integer settings can overflow during parsing

## Verdict: REAL

The historical `src/core/DrumSynth.cpp:301` is `GetPrivateProfileInt` at `src/core/DrumSynth.cpp:361` on this branch.
Before this fix it read every integer `.ds` setting with:

```cpp
char tmp[16];
int i = 0;
GetPrivateProfileString(sec, key, "", tmp, sizeof(tmp), file);
if (sscanf(tmp, "%d", &i) != 1) { i = def; }
return i;
```

`sscanf`'s conversion count is 1 for `2147483648` just as it is for `128`; the count says nothing about whether the
converted value fits in the `int` it is stored into, and C says that conversion's result is undefined when it does not.
The value is not unreachable: `char tmp[16]` holds up to 15 characters, and `%d`'s overflow happens with 10.

It is observable, not only theoretical: the new regression renders `[Tone] Level=4294967296` on this platform and the
tone comes out silent, because the conversion leaves `0` behind where the declared default is `128`. That is the RED run
in `test-1-red.log` (EXIT=3): `int-max-plus-one`, `two-to-the-32` and `below-int-min` fail, `int-max` passes.

## Fix

`src/core/DrumSynth.cpp:361-379` now parses with `std::strtol` (base 10), rejects an empty conversion (`end == tmp`),
a `long` overflow (`errno == ERANGE`) and anything outside `numeric_limits<int>` (`:371-375`), and returns the declared
default `def` in those cases. `<cerrno>` (`:30`) and `<cstdlib>` (`:33`) were added.

The prefix semantics of the old parse are kept: `strtol` stops at the first non-digit exactly as `sscanf("%d")` did, so
`Level=12abc` still reads as 12 and only the out-of-range values change. Every in-range value an existing file may hold
parses to the same number as before, including `Level=50000` of `DrumSynthLevelTest` and `Level=2147483647` (the
`int-max` row of the new test).

### Callers and siblings (checked, unchanged)

| Call site | Setting | Declared default | Out-of-range fallback |
| --- | --- | --- | --- |
| `src/core/DrumSynth.cpp:497` | `General.Filter` (×2) | 0 | 0 |
| `:501` | `General.HighPass` | 0 | 0 |
| `:506` | `Noise.On` | 0 | 0 |
| `:507` | `Noise.Level` | 0 | 0 |
| `:508` | `Noise.Slope` | 0 | 0 |
| `:528` | `Tone.On` | 0 | 0 |
| `:530` | `Tone.Level` | 128 | 128 |
| `:558` | `Overtones.On` | 0 | 0 |
| `:560` | `Overtones.Level` | 128 | 128 |
| `:564-584` | `Overtones.Method` / `Wave1` / `Wave2` / `Param` / `Track1` / `Track2` / `Filter` | 2 / 0 / 0 / 50 / 0 / 0 / 0 | same |
| `:603-623` | `NoiseBand(.2).On` / `.Level` / `.dF` | 0 / 128 / 50 | same |
| `:630-652` | `Distortion.On` / `Rate` / `Bits` / `Clipping` | 0 / 0 / 0 / 0 | same |

Every caller's `def` is the format's documented default, so the fallback is the same one `new-p10-137` established for
malformed values (`docs/qwen-fixes-2026-10/cluster-new-p10-137.md`).

Siblings: `storeEnvelopeValue` (`:172`) and `GetPrivateProfileFloat` (`:381`) keep `sscanf`. Neither can overflow an
integer: the envelope tokens are 8 bytes of `%f` into a `float`, and `GetPrivateProfileFloat` already turns every result
that a `float` cannot represent into the default through `!std::isfinite(f)` at `:387`. Changing them would alter
behaviour outside this bug, so they are left as they are.

## Test

`tests/src/core/DrumSynthTest.cpp:390-392` declares, and `tests/src/core/DrumSynthTestParts1.h:317-361` implements,
`profileIntegerOutsideTheIntRangeUsesItsDeclaredDefault`, a four-row data-driven case through the public
`DrumSynth::GetDSFileSamples` path. Its helper `writeToneLevelFixture` (`tests/src/core/DrumSynthTest.cpp:103`) writes
one file with the `[Tone] Level` line and one without it, so the second file renders at the declared default. The case
asserts that the default render is audible (not a silent baseline that would pass trivially), and then:

- `Level=2147483648`, `Level=4294967296`, `Level=-2147483649` (`INT_MIN - 1`) must render exactly the declared-default
  samples. Pre-fix each of the three leaves a different wrong value behind (truncated to `INT_MIN`, `0`, `INT_MAX` on
  this platform, and a saturating implementation leaves `INT_MAX`/`INT_MIN`), and none of them is 128, so the row fails
  whatever the implementation's undefined result happens to be.
- `Level=2147483647` (`INT_MAX`, in range) must render the same frames but different samples from the default, which
  proves the range check does not reject values an `int` can hold.

Test matrix:

| Path | Coverage |
| --- | --- |
| Normal | `int-max` row; the existing `DrumSynthTest`/`DrumSynthLevelTest` cases that parse ordinary `.ds` files, including `Level=50000` and the shipped `verylong.ds` envelope. |
| Failure | The three out-of-range rows above: each falls back to the declared default. |
| Exhaustion | Not applicable: the getter holds a 16-byte stack buffer and allocates nothing; the renderer's allocation path is unchanged and `refusesAnEnvelopeWhoseRoundedLengthOverflows` still covers it. |
| Reconfiguration | The data rows parse the default file and the probe file in the same thread one after the other, so a value left by the previous parse cannot pass a row; `emptyEnvelopeFieldIgnoresAnEarlierParse` covers the thread-local reuse of the parse state. |
| Audio thread | No render or process code is touched; `GetPrivateProfileInt` runs on the loader thread and adds no allocation, lock or log. |
| Platforms | `strtol`, `errno` and `numeric_limits` are standard C/C++; no Qt-6-only API, no `long`-width assumption (the `ERANGE` check makes the check identical where `long` is 32-bit, as on MSVC/Windows and Qt 5 builds). |

## Commands and results

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-61`, logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-61.r1/logs`. Every command below wrote its own numbered log; the
`EXIT=` line is inside the log.

| # | Command | EXIT |
| --- | --- | --- |
| 1 | `cmake --build build --target DrumSynthTest -j4` (test added, product code unmodified) — `build-1-red.log` | 0 |
| 2 | `cd build/tests && ./DrumSynthTest profileIntegerOutsideTheIntRangeUsesItsDeclaredDefault` — `test-1-red.log` (RED: 3 passed, 3 failed) | 3 |
| 3 | `cmake --build build --target zene DrumSynthTest DrumSynthLevelTest -j4` (fix applied) — `build-2.log` | 0 |
| 4 | `cd build/tests && ./DrumSynthTest profileIntegerOutsideTheIntRangeUsesItsDeclaredDefault` — `test-2-green.log` (GREEN: 6 passed) | 0 |
| 5 | `cmake --build build --target ImportDetectionTest SampleBufferResampleTest -j4` — `build-3.log` | 0 |
| 6 | `cd build/tests && ctest -R '^(DrumSynthTest\|DrumSynthLevelTest\|ImportDetectionTest\|SampleBufferResampleTest)$' --output-on-failure` — `test-3-family.log` (4/4 passed) | 0 |
| 7 | `git diff -- src/core/DrumSynth.cpp > <logs>/fix.patch` — `fix.patch`, 41 lines | 0 |
| 8 | `git apply -R <logs>/fix.patch` | 0 |
| 9 | `cmake --build build --target DrumSynthTest -j4` — `build-4-reverted.log` | 0 |
| 10 | `cd build/tests && ./DrumSynthTest profileIntegerOutsideTheIntRangeUsesItsDeclaredDefault` — `test-4-reverted.log` (RED again: 3 passed, 3 failed) | 3 |
| 11 | `git apply <logs>/fix.patch` | 0 |
| 12 | `cmake --build build --target zene DrumSynthTest -j4` — `build-5-restored.log` | 0 |
| 13 | `cd build/tests && ./DrumSynthTest profileIntegerOutsideTheIntRangeUsesItsDeclaredDefault` — `test-5-restored.log` (6 passed) | 0 |
| 14 | `cd build/tests && ctest -R '^(DrumSynthTest\|DrumSynthLevelTest\|ImportDetectionTest\|SampleBufferResampleTest)$' --output-on-failure` — `test-6-family.log` (4/4 passed) | 0 |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — `gates-1.log` (`RESULT: PASS`, 8/8 gates PASS) | 0 |

Registration: `tests/upstream-modifications.txt` gained one line for `src/core/DrumSynth.cpp` (inherited file). The test
edits are in files already registered (`tests/fork-sources.txt:3004-3005`), so no other list changed.

## Other findings (not changed here)

- `src/core/DrumSynth.cpp:497`: `MainFilter = 2 * GetPrivateProfileInt(sec, "Filter", 0, dsfile);` overflows a signed
  `int` for an in-range `Filter` above `INT_MAX / 2`. It is a derived-value overflow for an in-range setting, not the
  parse-time overflow of this finding, and clamping `Filter` would change which values existing files accept.
- `src/core/DrumSynth.cpp:512-515`: with `[Noise] Slope=-2147483648` (in range) the `-NT / 105.f` at `:515` negates
  `INT_MIN`. Same family, same reason: an in-range value, in derived arithmetic rather than in the parse.
- `src/core/DrumSynth.cpp:282`: `f.open(QIODevice::ReadOnly);` ignores a `[[nodiscard]]` return value; the compiler
  warns on every build of the file. Pre-existing, outside this finding.

## Self-check

Answers, in the order the submit check asks them.

- **Verdict with evidence (the check's ALREADY-FIXED/FALSE-POSITIVE item):** not applicable, the verdict is FIXED for a
  REAL defect. The defective conversion was `sscanf(tmp, "%d", &i)` at pre-fix `src/core/DrumSynth.cpp:366`, now
  `src/core/DrumSynth.cpp:361-379`; its wrong result on unmodified product code is in `test-1-red.log` and
  `test-4-reverted.log` (`[Tone] Level=4294967296` renders unlike the declared default).
- **The regression test FAILS with the product change reverted and PASSES with it (exit codes):** test file changes
  committed at `tests/src/core/DrumSynthTest.cpp:390-392` and `tests/src/core/DrumSynthTestParts1.h:317-361`, product
  change in `<logs>/fix.patch`. RED `test-1-red.log` EXIT=3 (test written first, no product change) and
  `test-4-reverted.log` EXIT=3 (fix removed with `git apply -R`, rebuilt, `build-4-reverted.log` EXIT=0); GREEN
  `test-2-green.log` EXIT=0 and `test-5-restored.log` EXIT=0 (fix re-applied with `git apply`, rebuilt,
  `build-5-restored.log` EXIT=0).
- **The test is deterministic:** no wall-clock timing, sleeps, threads or races. The seam is the file input: fixed
  fixture strings written to a `QTemporaryDir`, then compared as whole rendered sample vectors; the "default" fixture is
  the same file with the `[Tone] Level` line omitted, so the expected value is the declared default 128, which no
  undefined result of the pre-fix conversion equals (this platform truncates to `INT_MIN`, `0` and `INT_MAX`). The case
  therefore does not depend on the implementation's choice of garbage.
- **The fix is at the cause and complete:** the conversion is replaced, not the count check; all 26 call sites were read
  and each `def` is the setting's documented default; the two `sscanf` siblings were checked and cannot overflow an
  integer (`storeEnvelopeValue` `:172`, `GetPrivateProfileFloat` `:381` with `isfinite` at `:387`) and are left
  untouched.
- **No collateral damage:** out-of-range values were undefined before, so no valid file loses a value; in-range values
  parse bit-for-bit as before (`int-max` row, `Level=50000` in `DrumSynthLevelTest`, `ImportDetectionTest`'s malformed
  and default fixtures, all green in `test-6-family.log`). No new limit rejects any caller: the only rejected values are
  the ones an `int` cannot hold.
- **Realtime/undo/commands:** no render, process, undo or control-command code was touched; the change adds no
  allocation, lock, wait or log to any audio path and no `ControlCommandsSnapshot` entry.
- **Registration and gates:** `tests/upstream-modifications.txt` line `6157` added with a reason; `feature_check.py`
  reports `RESULT: PASS` for all eight gates (`gates-1.log`, EXIT=0, and `gates-2.log`, EXIT=0, the run on the committed
  tree); `submit_check.py <worktree> new-p16-61` reports `RESULT: PASS - submit` (`submit-1.log` and `submit-2.log`,
  both EXIT=0).
