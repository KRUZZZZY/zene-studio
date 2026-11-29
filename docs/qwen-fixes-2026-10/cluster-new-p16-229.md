FIXED

# cluster new-p16-229: a very low Sfxr pitch froze the synth state

new-p16-229: FIXED

## Decision: REAL

Before the fix (base 34b5e30a24), `SfxrInstrument::playNoteImpl` in `plugins/Sfxr/Sfxr.cpp:508-513` computed each
period's synth frames as `trunc(trunc(frequency/baseFreq*frameNum) / rateScale)`. When that came out as 0,
`renderPitched` (`plugins/Sfxr/Sfxr.cpp:459-463`) wrote silence and returned without calling `SfxrSynth::update`.
That happens for a low key, a high output rate, a short period or a high base note. The same zero comes back every
period, so the synth never advanced: the note stayed silent and its envelope never reached its end. Example: key 0
against base note 108 at 44.1 kHz with 256-frame periods asks for about 0.5 synth frames per period, which truncated
to 0 every time.

## Round 2 (reviewer's scope note addressed)

Round 1 added a fractional carry to every period. That changed ordinary notes: a note one semitone above base went
from 271 synth frames per period to an occasional 272. Round 2 narrows the fix to the zero case only:

- `synthFramesForPeriod()` first computes the original truncating count bit for bit (`originalSynthFrames()`).
  It also applies the original new-p16-228 ceiling clamp, done in double before the conversion. When the original
  count is at least 1, or clamped, the period renders exactly that count and the carry is cleared. Ordinary notes
  render exactly what they always did.
- Only when the original count is 0, `carriedSynthFrames()` adds the exact count (pitch ratio times frames over the
  rate ratio, in double) to the note's `pitchCarry`. It renders the integer part and keeps the remainder. A
  non-positive or non-finite exact count clears the carry. An empty period (ceiling 0) leaves the carry alone.
- When a period renders no synth frame, `renderPitched` holds the last frame the note played (`SfxrNoteState::held`)
  instead of writing silence. That continues the function's own sample-and-hold mapping. Periods that render frames
  write exactly the same output as before; they only record their last output frame.

## Fix (plugins/Sfxr/Sfxr.cpp only; Sfxr.h unchanged)

- `SfxrNoteState` (anonymous namespace) is what `m_pluginData` now holds: the note's `SfxrSynth`, `pitchCarry` and
  `held`. All users of Sfxr's `m_pluginData` were updated: creation, the `isPlaying` check, the `renderPitched` call
  and `deleteNotePluginData`. The test harness frees the note only through `deleteNotePluginData`.
- Realtime: the new code adds no allocation, lock, wait or log. `SfxrNoteState` is allocated where `SfxrSynth`
  already was (the note's first period). No saved setting, project format or control command changed.

## Regression tests (tests/src/plugins/SfxrPitchBoundTest.cpp)

- `lowPitchedNoteAdvancesTheSynthThroughZeroFramePeriods` is the bug's regression test.
  - Setup: key 0 against base note 108. It first asserts that a period needs a count in (0, 1).
  - Check: over 12 periods, each period must match bit for bit a reference `SfxrSynth` advanced by the carried
    count, holding the last frame through empty periods.
  - At the end, the synth must have advanced and the note must have sounded.
- `fractionalPitchedNoteKeepsItsOriginalFrameCounts` is the scope guard the reviewer asked for.
  - Setup: key DefaultKey+1 against base DefaultKey, a non-integer ratio (271.x synth frames per period).
  - Check: over 12 periods, each must match bit for bit the original truncating count (271 every period) from a
    persistent reference synth.
- Both are deterministic: periods are driven by hand on a stopped audio device, with fixed keys and the engine's
  period size. There are no timers, sleeps, threads or skips.

## Commands and EXIT codes

Round 2 logs are in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-229.r2/logs. Builds use
`cmake --build build --target ... -j4` from the worktree, and tests use
`ctest -R SfxrPitchBoundTest --output-on-failure` from build/tests.

- Scope guard RED against the round-1 product code:
  - `cmake --build build --target SfxrPitchBoundTest -j4 > .../build-1.log 2>&1` EXIT=0.
  - `ctest ... > .../test-1.log 2>&1` EXIT=8. Totals: 8 passed, 1 failed:
    `FAIL! : lmms::SfxrPitchBoundTest::fractionalPitchedNoteKeepsItsOriginalFrameCounts() 'sameFrames(note.buffer(), resampled(raw, frames))' returned FALSE. (period 4 must render the 271 synth frames it always did)`
- GREEN after narrowing:
  - `cmake --build build --target SfxrPitchBoundTest sfxr -j4 > .../build-2.log 2>&1` EXIT=0.
  - `ctest ... > .../test-2.log 2>&1` EXIT=0.
- Step 4b, against the original base (the whole product change):
  - `git diff 34b5e30a24 -- plugins/Sfxr/Sfxr.cpp > .../fix.patch && git apply -R .../fix.patch` EXIT=0.
  - `cmake --build build --target SfxrPitchBoundTest -j4 > .../build-3.log 2>&1` EXIT=0.
  - `ctest ... > .../test-3-red.log 2>&1` EXIT=8. Totals: 8 passed, 1 failed:
    `FAIL! : lmms::SfxrPitchBoundTest::lowPitchedNoteAdvancesTheSynthThroughZeroFramePeriods() 'sameFrames(note.buffer(), expected)' returned FALSE. (period 1 must render the carried synth frames)`.
    The scope guard passes on the original code, as it should.
  - `git apply .../fix.patch` EXIT=0.
  - `cmake --build build --target SfxrPitchBoundTest sfxr -j4 > .../build-4.log 2>&1` EXIT=0.
  - `ctest ... > .../test-4-green.log 2>&1` EXIT=0 (100% tests passed out of 1).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1`
  EXIT=0. Every row passes (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files").
  Overall: RESULT: PASS.
- Round 1 (r1 logs) had already shown the low-pitch test red at EXIT=8 without the product change, and green at
  EXIT=0 with it.

Registration: the existing `plugins/Sfxr/Sfxr.cpp` line in `tests/upstream-modifications.txt` carries the narrowed
new-p16-229 reason. The change adds no new product file.

Delegation:
- Sonnet narrowed the product helper to the zero-count case to my design, wrote the scope-guard test, and ran
  build-1..2 and test-1..2.
- Haiku ran the step-4b reverse and reapply against base 34b5e30a24 with its builds and tests (build-3..4,
  test-3..4) and the gates.
- I reviewed the diffs against the original arithmetic, checked the logs, and wrote the registration reason, the
  report, the manifest and the commit.

## Self-check

- **Fails without the fix, passes with it.** With the whole product change reverted to base 34b5e30a24,
  `ctest -R SfxrPitchBoundTest` gave EXIT=8 (test-3-red.log): the low-pitch slot failed and the other 8 passed. With
  the change reapplied it gave EXIT=0 (test-4-green.log). The scope guard also failed (EXIT=8, test-1.log) against
  the round-1 over-broad carry, and passes now.
- **Deterministic.** Both tests drive `SfxrInstrument::playNote` one period at a time on a stopped audio device
  (`initTestCase` calls `stopProcessing()`). The inputs are fixed keys and base notes, the engine's
  `framesPerPeriod()` and its output rate. Each period is compared bit for bit with a reference `SfxrSynth`. There
  are no sleeps, wall-clock reads, threads, QSKIP or QEXPECT_FAIL.
- **At the cause and complete.** The cause was the zero count, which made `renderPitched` return without advancing
  the synth. Only that case now carries the fraction and holds the last frame. I checked every user of Sfxr's
  `m_pluginData`: creation, the `isPlaying` check, the render call and `deleteNotePluginData` (fff grep
  `m_pluginData` in plugins/Sfxr/), and all use `SfxrNoteState`. The new-p16-228 ceiling sibling sits in the same
  helper with the same clamp, and its tests pass unchanged.
- **No collateral damage.** Periods whose original count is at least 1 render the same count and the same output,
  which the scope guard pins over 12 periods. The ceiling, the saved settings, the project format and the control
  commands are unchanged, so old projects load exactly as before. The audio path adds no allocation, lock or log.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the red run shows the bug
  is real.

## Other findings

- None found while working on this cluster.
