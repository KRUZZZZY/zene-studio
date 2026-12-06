ALREADY-FIXED

# Cluster new-p16-227 - Sfxr converts an unbounded pitch frame count to `int32_t`

new-p16-227: ALREADY-FIXED

## Verdict evidence

The finding describes the pre-fix `SfxrInstrument::playNoteImpl` conversion at
historical `plugins/Sfxr/Sfxr.cpp:487`: an `int32_t` pitched-frame count formed
from pitch-ratio times period frames, then divided by the sample-rate ratio,
with no range or finite-value check. That conversion no longer exists on this
branch. The shipped plugin now computes the count in `double`, applies a
bounded ceiling in `double`, and only then converts to the frame type
`f_cnt_t` (`std::uint64_t`, `include/LmmsTypes.h:43`).

Current code, read this session:

- `plugins/Sfxr/Sfxr.cpp:451` - `constexpr f_cnt_t SfxrMaxSynthFramesPerOutputFrame = 64;`
  is the per-output-frame ceiling for synth frames.
- `plugins/Sfxr/Sfxr.cpp:456` - `renderPitched(...)` takes the pitched count as
  `f_cnt_t`, not `int32_t`.
- `plugins/Sfxr/Sfxr.cpp:508` - the pitch product is formed in floating point
  and widened to `double` before truncation:
  `_n->frequency() / baseFreq * static_cast<float>(frameNum)`.
- `plugins/Sfxr/Sfxr.cpp:509` - the sample-rate adjustment happens on that
  `double` count (through the original `float` division/truncations) and is
  guarded by `rateScale != 0.0f`. It happens *before* the clamp, so it cannot
  reintroduce an out-of-range integer conversion.
- `plugins/Sfxr/Sfxr.cpp:510-513` - the count is clamped in `double` before
  conversion to `f_cnt_t`:
  `pitchedCeiling = frameNum * 64`;
  `!(pitchedFrames < double(pitchedCeiling))` takes the ceiling; otherwise
  only a value with `0 < pitchedFrames < pitchedCeiling` (or `0` for a
  non-positive count) is converted. Case-by-case this covers every input the
  finding names:
  - finite but huge (e.g. an MTS-ESP/MTS session frequency accepted up to a
    float-maximum Hz, `src/core/SessionTuning.cpp:373-376`): at/above the
    ceiling, so the ceiling is taken and no out-of-range value is converted;
  - `+inf` and `NaN`: the `<` comparison is false, so the ceiling is taken;
  - `-inf` and finite negative counts: the `<` comparison is true, the
    `pitchedFrames > 0.0` test is false, and the count converted is `0`;
  - in-range counts: converted only when already inside `[0, pitchedCeiling]`.

The remaining `int32_t` narrowings are not the unbounded pitch count:
`SfxrSynth::update` takes `int32_t` (`plugins/Sfxr/Sfxr.h:87`), and its only
callers in the plugin are the block fill at `plugins/Sfxr/Sfxr.cpp:474`
(a block diff of at most the 256-frame stack block at `:464`) and the discard
tail at `:478`. The tail is bounded by the same ceiling: after the last output
frame, `pitched - blockEnd` is at most the distance from the last resampled
source frame to `pitched`, which is at most `pitched/frameNum <= 64` synth
frames. Both narrowings are therefore small bounded values, not a conversion
of the unbounded pitch product.

Provenance on this branch: the `int32_t` conversion was removed by commit
`52cbb7e7b3` ("cluster new-p16-228: bound the synth frames one Sfxr period
renders") and the clamp was moved in front of the `f_cnt_t` conversion by
`8ea0152e7e` ("cluster new-p16-228 round 2: clamp the pitch count before
converting it"). Both are ancestors of this branch's HEAD
`8e48d6bd35c7c62202d5d0f880e43926500f4e15` (ancestry-1.log in this run's log
folder: `ancestor-52cbb=yes`, `ancestor-8ea015=yes`, EXIT=0).

### Callers and siblings checked

- `renderPitched()` has exactly one caller, `SfxrInstrument::playNoteImpl`
  (`plugins/Sfxr/Sfxr.cpp:515`), which is the only note entry point the class
  overrides (`plugins/Sfxr/Sfxr.h:196`).
- `baseFreq` is `InstrumentTrack::baseFreq()` (`src/tracks/InstrumentTrack.cpp:202-212`):
  the keymap base frequency when the microtuner is enabled, else the default
  440 Hz. Zero/negative/non-finite results of `frequency()/baseFreq` still
  reach only float arithmetic at `:508` and are then handled by the clamp at
  `:511-513` as traced above.
- `frameNum` is `NotePlayHandle::framesLeftForCurrentPeriod()`
  (`src/core/NotePlayHandle.cpp:460-467`), i.e. at most one engine period.
- The frozen copy under `tests/reference/Sfxr/Sfxr.cpp:455-457` still shows
  the old `int32_t` lines. That file is a test reference implementation
  (compiled as the `partc_ref_sfxr` fixture), not the shipped plugin named in
  the finding (`plugins/Sfxr/Sfxr.cpp`, built as `libsfxr.so`); it was not
  changed, because the finding is about the shipped plugin and that fixture
  is intentionally the old behaviour for migration comparison.

## Existing regression test (no new test needed)

`tests/src/plugins/SfxrPitchBoundTest.cpp` already drives the shipping note
path and already contains the finding's acceptance case:

- normal pitch (ratio 4): `normalPitchedNoteIsRenderedUnchanged` (`:245`);
- above the bound (ratio 128): `pitchedNoteAboveTheBoundIsClampedToTheBoundedPitch` (`:198`);
- extreme default-tuning pitch (ratio 1530.6): `extremePitchedNoteRendersABoundedPeriod` (`:220`);
- sound-ended exhaustion: `periodsPastTheEndOfTheSoundStaySilent` (`:267`);
- accepted finite tuning frequency far past the frame-count range:
  `sessionPitchBeyondFrameCountRangeIsClampedBeforeConversion` (`:296`),
  which sets a note key to `1e30` Hz through
  `SessionTuning::setNoteFrequency` (line 301) and requires the bounded
  ceiling pitch and a non-silent period (lines 311-323). This is the direct
  counterpart of the finding's "very high but finite tuning frequency"
  case; the non-finite cases are covered by the comparison traced at
  `plugins/Sfxr/Sfxr.cpp:511-513` above, since `SessionTuning` itself refuses
  non-finite frequencies (`src/core/SessionTuning.cpp:373-376`), so an
  added NaN/inf note-frequency slot is not reachable through that accepted
  path in this harness.
- reconfiguration (engine sample rate): not exercised - `AudioEngine` has no
  public sample-rate setter used here; the test re-derives the rate-scaled
  count (`HeldNote::synthFramesForPeriod`, `:154-164`) and the clamp is
  applied after the rate adjustment at `:509-513`.
- audio thread: no product change in this unit. The existing fix is pure
  arithmetic on the render path (plus the pre-existing fixed stack block in
  `renderPitched`); it adds no allocation, lock, wait, log or signal.
- platforms: built and run on this Linux/Qt6 tree only; other platforms not run.

### Red/green proof performed this session

To show the existing test still catches the defect class, the product file
was temporarily restored to its pre-fix form (`52cbb7e7b3^`), the test was
rebuilt and run (it failed), and the file was then restored with
`git checkout` and re-verified green. No product file is changed by this
unit; the temporary revert was fully undone (`git status --porcelain` empty
for the product file after restore).

| # | Command (worktree root unless noted) | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target SfxrPitchBoundTest -j4` | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R SfxrPitchBoundTest --output-on-failure` | 0 | `test-1.log` - `1/1 Test #693: SfxrPitchBoundTest Passed`, `100% tests passed out of 1` |
| 3 | `git show 52cbb7e7b3^:plugins/Sfxr/Sfxr.cpp > plugins/Sfxr/Sfxr.cpp` | 0 | `prefix-revert.patch` (34-line product diff, 8 insertions / 26 deletions vs HEAD) |
| 4 | `cmake --build build --target SfxrPitchBoundTest -j4` (pre-fix product) | 0 | `build-2-prefix.log` |
| 5 | `cd build/tests && ctest -R SfxrPitchBoundTest --output-on-failure` (pre-fix product) | 8 | `test-2-prefix-red.log` - `FAIL! ... pitchedNoteAboveTheBoundIsClampedToTheBoundedPitch() 'sameFrames(...)' returned FALSE`, then `Received signal 11 (SIGSEGV)` in `SfxrSynth::update` from `extremePitchedNoteRendersABoundedPeriod` |
| 6 | `git checkout -- plugins/Sfxr/Sfxr.cpp` | 0 | clean `git status --porcelain` for the product file |
| 7 | `cmake --build build --target SfxrPitchBoundTest -j4` (restored) | 0 | `build-3.log` |
| 8 | `cd build/tests && ctest -R SfxrPitchBoundTest --output-on-failure` | 0 | `test-3.log` - `1/1 ... Passed`, `100% tests passed out of 1` |
| 9 | `cd build/tests && ./SfxrPitchBoundTest` | 0 | `test-4-direct.log` - all 5 slots PASS including `sessionPitchBeyondFrameCountRangeIsClampedBeforeConversion`, `Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted` |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |
| 11 | ancestry check (`git merge-base --is-ancestor` for `52cbb7e7b3` and `8ea0152e7e`) | 0 | `ancestry-1.log` |

Gates table (`gates-1.log`):

```
feature-check kads-new-p16-227 (base 8e48d6bd3, 0 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

The completion check (`submit_check.py`) was run after committing this
report; its output is reproduced in the session log, not re-typed here from
memory.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes).** There is no new product change in this unit (the
  verdict is ALREADY-FIXED), so the revert performed was of the original
  fix: restoring `52cbb7e7b3^:plugins/Sfxr/Sfxr.cpp` and rebuilding
  (`build-2-prefix.log` EXIT=0) made `ctest -R SfxrPitchBoundTest` fail
  with EXIT=8 (`test-2-prefix-red.log`: `FAIL!` on
  `pitchedNoteAboveTheBoundIsClampedToTheBoundedPitch`, then SIGSEGV in the
  extreme slot). After `git checkout` restored the shipped file
  (EXIT=0) and a rebuild (`build-3.log` EXIT=0), the same ctest passed
  (EXIT=0, `test-3.log`) and the direct binary run passed all slots
  including the `1e30` Hz session-pitch slot (EXIT=0, `test-4-direct.log`,
  `Totals: 7 passed, 0 failed`). The same test also passed before the
  temporary revert (`test-1.log` EXIT=0).
- **The test is deterministic: no wall-clock timing, sleeps or races.**
  The existing harness renders periods in the calling thread and compares
  them sample-for-sample against a reference `SfxrSynth`; the injected
  input is the accepted `1e30` Hz session frequency via
  `SessionTuning::setNoteFrequency` (`tests/src/plugins/SfxrPitchBoundTest.cpp:301`),
  with the session table reset afterwards and in `cleanupTestCase`.
  No sleeps, timers or threads are used to obtain the result.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The cause (unbounded float-to-`int32_t` pitch count, `:508-509` after the
  fix) is bounded in `double` before conversion (`:510-513`).
  `renderPitched` has the single caller at `:515`; `playNoteImpl` is the
  sole override (`plugins/Sfxr/Sfxr.h:196`); the two remaining `int32_t`
  narrowings into `SfxrSynth::update` (`:474`, `:478`) are bounded to the
  256-frame block and a <=64-frame tail respectively, as traced above.
  The old lines survive only in the frozen test reference
  (`tests/reference/Sfxr/Sfxr.cpp:455-457`), which is not the shipped
  plugin and was left alone deliberately.
- **No collateral damage: old projects still load, limits do not hit
  legitimate callers.** This unit changes no product code, no model and no
  save/load path, so projects load and render exactly as on this branch.
  The pre-existing ceiling (64 synth frames per output frame) only affects
  notes already asking for more than that ratio; the in-bound normal slot
  (`normalPitchedNoteIsRenderedUnchanged`, ratio 4) passes unchanged in
  both the reverted and restored runs above.
- **ALREADY-FIXED evidence (file:line).**
  `plugins/Sfxr/Sfxr.cpp:508-513` computes the pitch count and the
  sample-rate adjustment in `double` and converts to `f_cnt_t` only after
  the `pitchedCeiling` clamp at `:510`, with `+inf`/`NaN`/above-ceiling
  taking the ceiling and non-positive/`-inf` taking `0`; `:451` defines
  the ceiling; `:456` shows `renderPitched` takes `f_cnt_t`;
  `include/LmmsTypes.h:43` defines `f_cnt_t` as `std::uint64_t`.
  Ancestor commits `52cbb7e7b3` and `8ea0152e7e` are verified ancestors of
  HEAD in `ancestry-1.log`.
- **Audio thread / undo / commands.** No code added in this unit, so
  nothing new allocates, locks, waits or logs on the audio thread, no undo
  step changes, and no control command was added (the
  ControlCommandsSnapshot canary does not move). The pre-existing fix it
  relies on is arithmetic-only on the render path.
- **Portability.** No code changed; the existing test built and passed on
  this Linux/Qt 6.12 tree only. Qt 5.15/MSVC/macOS builds were not run in
  this session and are not claimed.
- **Proof manifest.** `logs/proof.json` for this unit carries
  `code-reference` artifacts (integer `line` per reference) for the clamp
  at `plugins/Sfxr/Sfxr.cpp:511`, the `double` computation at `:508`, and
  the bounded block narrowing at `:474`, and names the commit this report
  is committed with.

## Other findings

- `tests/reference/Sfxr/Sfxr.cpp:455-463` (the frozen migration reference)
  still contains the old unbounded `int32_t` conversion and a
  `new SampleFrame[pitchedFrameNum]` allocation. It is a test fixture for
  the old behaviour, not the shipped plugin, so it was not changed here;
  if that fixture is ever promoted to a live path it would need the same
  bounded-count treatment as `plugins/Sfxr/Sfxr.cpp:508-513`.
- Non-finite note frequencies are not exercised by a dedicated slot in
  `SfxrPitchBoundTest`: `SessionTuning` refuses non-finite frequencies at
  acceptance (`src/core/SessionTuning.cpp:373-376`), and the
  `+inf`/`NaN`/`-inf` handling at `plugins/Sfxr/Sfxr.cpp:511-513` is
  established by tracing the comparison, not by a direct note-frequency
  injection in this session.
