FIXED

# cluster new-p16-229: a very low Sfxr pitch froze the synth state

new-p16-229: FIXED

## Decision: REAL

Before the fix (base 34b5e30a24), `SfxrInstrument::playNoteImpl` in `plugins/Sfxr/Sfxr.cpp:508-513` computed each
period's synth frames as `trunc(trunc(frequency/baseFreq*frameNum) / rateScale)`. When that came out as 0,
`renderPitched` (`plugins/Sfxr/Sfxr.cpp:459-463`) wrote silence and returned without calling `SfxrSynth::update`.
That happens for a low key, a high output rate, a short period or a high base note. The same count comes back every
period, so the synth never advanced: the note stayed silent and its envelope never reached its end. Example: key 0
against base note 108 at 44.1 kHz with 256-frame periods asks for about 0.5 synth frames per period, which truncated
to 0 every time. The red run below shows it: the note stayed silent while the reference synth had frames to play.
Counts that were not zero also dropped their fractional part every period.

## Fix (plugins/Sfxr/Sfxr.cpp only; Sfxr.h unchanged)

- `SfxrNoteState` (anonymous namespace) is now what `m_pluginData` holds. It contains the note's `SfxrSynth`, a
  `pitchCarry` (the fraction of a synth frame earlier periods still owe) and `held` (the last frame the note played).
  All three users of `m_pluginData` were updated: creation, the `isPlaying` check and `deleteNotePluginData`.
  No other code reads Sfxr's `m_pluginData`.
- `synthFramesForPeriod()` takes the exact count (pitch ratio times frames, divided by the rate ratio, in double)
  plus the carry. It renders the integer part and carries the fraction into the next period. The new-p16-228
  ceiling clamp is unchanged and still runs in double before the conversion. A clamped or non-positive count resets
  the carry, and an empty period (ceiling 0) leaves the carry alone.
- When a period's count is 0, `renderPitched` fills the period with the held frame. That continues the
  sample-and-hold mapping the function already uses inside a period. It does not allocate.
- Realtime: the new code adds no allocation, lock, wait or log. `SfxrNoteState` is allocated at the same point where
  `SfxrSynth` was allocated before (the note's first period).
- Unchanged behaviour: for integer pitch ratios the count is the same as before, and the existing tests
  `normalPitchedNoteIsRenderedUnchanged` and `periodsPastTheEndOfTheSoundStaySilent` still pass bit-exact. Notes above
  the bound and the 1e30 Hz case still clamp to the same ceiling. No saved data, project format or control command
  changed.

## Regression test

`tests/src/plugins/SfxrPitchBoundTest.cpp`, slot `lowPitchedNoteAdvancesTheSynthThroughZeroFramePeriods`:
- key 0 against base note 108, about 0.5 synth frames per period;
- the test asserts first that the per-period count is in (0, 1);
- it plays 12 periods and compares each one bit-for-bit with a reference `SfxrSynth` advanced by the carried count,
  holding the last frame when a period renders none;
- at the end it asserts that the synth advanced and that the note was audible.

It is deterministic: no timing and no skips.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-229.r1/logs)

- RED, test only: `cmake --build build --target SfxrPitchBoundTest -j4 > .../build-2.log 2>&1` EXIT=0;
  `cd build/tests && ctest -R SfxrPitchBoundTest --output-on-failure > .../test-2.log 2>&1` EXIT=8:
  `FAIL! : lmms::SfxrPitchBoundTest::lowPitchedNoteAdvancesTheSynthThroughZeroFramePeriods() 'sameFrames(note.buffer(), expected)' returned FALSE. (period 1 must render the carried synth frames)`
- GREEN: `cmake --build build --target SfxrPitchBoundTest sfxr -j4 > .../build-5.log 2>&1` EXIT=0;
  `ctest -R SfxrPitchBoundTest --output-on-failure > .../test-4.log 2>&1` EXIT=0 (100% tests passed out of 1).
- Step 4b, proving the test catches the bug:
  - `git diff -- plugins/Sfxr/Sfxr.cpp > .../fix.patch && git apply -R .../fix.patch` EXIT=0.
  - `cmake --build build --target SfxrPitchBoundTest -j4 > .../build-6.log 2>&1` EXIT=0.
  - `ctest -R SfxrPitchBoundTest --output-on-failure > .../test-5-red.log 2>&1` EXIT=8. Totals: 7 passed, 1 failed,
    0 skipped. The failure is the new slot at `SfxrPitchBoundTest.cpp(368)`.
  - `git apply .../fix.patch` EXIT=0.
  - `cmake --build build --target SfxrPitchBoundTest sfxr -j4 > .../build-7.log 2>&1` EXIT=0.
  - `ctest -R SfxrPitchBoundTest --output-on-failure > .../test-6-green.log 2>&1` EXIT=0.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1`
  EXIT=0. Every row passes (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files").
  Overall: RESULT: PASS.

Registration: `plugins/Sfxr/Sfxr.cpp` already had a line in `tests/upstream-modifications.txt`. The new-p16-229 reason
was added to that line. The change adds no new product file.

Delegation:
- Sonnet wrote the regression test and the fix to my design, and ran the RED and GREEN builds and tests (build-1..4,
  test-1..3).
- Haiku ran the rebuild, the step-4b reverse and reapply with its builds and tests (build-5..7, test-4..6) and the
  gates (gates-1).
- I reviewed both diffs and added the one-line empty-period guard in `synthFramesForPeriod`. Haiku's rebuild ran
  after that edit, so step 4b covers it.

## Self-check

- **Fails without the fix, passes with it.** With the product change reverted (`git apply -R fix.patch`, then a
  rebuild), `ctest -R SfxrPitchBoundTest` gave EXIT=8 (test-5-red.log). Totals: 7 passed, 1 failed. The failure is
  `lowPitchedNoteAdvancesTheSynthThroughZeroFramePeriods`, "period 1 must render the carried synth frames". With the
  fix reapplied (`git apply fix.patch`, then a rebuild) it gave EXIT=0 (test-6-green.log).
- **Deterministic.** The test drives `SfxrInstrument::playNote` one period at a time on a stopped audio device
  (`initTestCase` calls `stopProcessing()`). The inputs are fixed: key 0, base note 108, the engine's
  `framesPerPeriod()` and the output rate. It compares the output bit-for-bit against a reference `SfxrSynth`
  advanced by the same float and double arithmetic. It has no sleeps, no wall-clock reads, no threads, and no
  QSKIP or QEXPECT_FAIL.
- **At the cause and complete.** The cause was the truncated per-period count together with the early return on
  0 in `renderPitched`. Both are fixed: the count now carries its fraction, and a period of 0 holds the last frame
  instead of zeroing. I checked every user of Sfxr's `m_pluginData` (fff grep `m_pluginData` in plugins/Sfxr/: the
  allocation, the `isPlaying` check, the `renderPitched` call and `deleteNotePluginData`), and all now use
  `SfxrNoteState`. The test harness frees the note only through `deleteNotePluginData`. The new-p16-228 ceiling
  sibling is kept in the same helper, and its four tests pass unchanged.
- **No collateral damage.** No saved setting, project format or control command changed, so old projects load
  exactly as before. The ceiling is unchanged. For integer ratios the count is identical to before: the
  normal-note and end-of-sound tests still compare bit-exact against the old resampling. The only behaviour change
  is that fractional synth frames are carried across periods instead of dropped. That is the intended fix, and it
  makes pitch accurate for non-integer ratios. The audio path adds no allocation, lock or log.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the bug was shown to be
  real by the red run above.

## Other findings

- None found while working on this cluster.
