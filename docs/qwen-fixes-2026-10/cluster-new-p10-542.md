FIXED

# cluster new-p10-542 — BitInvader's wavetable wrap is unbounded at an extreme note frequency

## Verdict

FIXED. `BSynth::nextStringSample` (`plugins/BitInvader/BitInvader.cpp:132-153`) now takes its
step from a frequency it reads once and only when that frequency, the sample rate and the
wavetable length are usable, and it wraps the read position with `std::fmod` plus one
correction instead of subtracting one period per iteration. The step is 0 for a frequency
that is not finite, not positive, or whose division overflows, so such a note holds its read
position instead of looping. Regression:
`BitInvaderAllocationTest::extremeNoteFrequencyKeepsTheRenderBounded`
(`tests/src/plugins/BitInvaderAllocationTest.cpp:384-415`), split into small helpers so the
complexity ratchet stays green (CCN 3, was 15), with a 2 s watchdog so the run without the
fix reports instead of hanging.

The product change is the commit before this report (`0201d517c4`); this round adds the
helper split of the regression and the evidence below.

## Evidence — the bug is real, not a false positive

The code the finding names, as it stood on this branch's base (`git show
3436a808b6:plugins/BitInvader/BitInvader.cpp`, lines 100-111):

```cpp
sample_t BSynth::nextStringSample( float sample_length )
{
	auto sample_step = static_cast<float>(sample_length / (sample_rate / nph->frequency()));

	// check overflow
	while (sample_realindex >= sample_length) {
		sample_realindex -= sample_length;
	}
	...
	const auto currentIndex = static_cast<int>(sample_realindex);
	sample_realindex += sample_step;
```

- `sample_step` is `sample_length * frequency / sample_rate`, so it grows with the note
  frequency without a bound. The wrap subtracts one period per iteration: at 1e30 Hz the
  first frame leaves `sample_realindex` at about 4.5e27 and the second frame would need
  ~2.3e25 iterations of 200 samples each. With `+inf`, `inf - 200` is still `inf`, so the
  loop never ends and the audio thread never returns.
- With `NaN` the loop does not run (`NaN >= length` is false) and
  `static_cast<int>(NaN)` is undefined; on this platform it yields `INT_MIN`, so
  `sample_shape[sample_index]` reads 8 GB below the array. A negative frequency steps the
  position below 0 and indexes out of bounds the same way. The clamp before the cast is what
  removes all three cases.
- Reachability of the state, not a hypothetical:
  - `src/core/NotePlayHandle.cpp:718` — `m_frequency = DefaultBaseFreq * std::exp2(pitch +
    instrumentPitch / (100 * 12.0f));`, where `pitch` includes `detune` from
    `m_baseDetuning->value()` (a note-automation value with no range check). An extreme
    detune overflows `exp2` to `+inf`; a `NaN` detune gives `NaN`. The handle is handed to
    `BitInvader::playNoteImpl` unchanged.
  - The session tuning table accepts any finite positive frequency a float holds; the
    regression asserts that such a frequency reaches the handle:
    `tuned.handle().frequency() > 1.0e29f` after
    `SessionTuning::setNoteFrequency(DefaultKey, 1e30, ...)`
    (`tests/src/plugins/BitInvaderAllocationTest.cpp:391-399`).
  - The only caller is `BitInvader::playNoteImpl`
    (`plugins/BitInvader/BitInvader.cpp:325`), one `nextStringSample` call per output frame
    on the audio thread.
- The run without the product change shows the hang: the test failed with
  `'finished' returned FALSE. (a malformed note frequency must not stall nextStringSample:
  the render did not finish inside the 2 s watchdog)` — `test-revert-1.log`, EXIT 8.

## The fix

`plugins/BitInvader/BitInvader.cpp:58-85` — two file-local helpers:

- `wavetableStep(sample_length, frequency, sample_rate)` (`:61-70`, CCN 6) reads the frequency
  once and returns `0` unless `std::isfinite(frequency) && frequency > 0 && sample_rate > 0 &&
  sample_length > 0`; it also rejects a step whose division overflows
  (`!std::isfinite(step) => 0`).
- `wrappedWavetableIndex(index, length)` (`:73-83`, CCN 6) wraps with `std::fmod`, corrects
  the sign `fmod` keeps from the dividend, corrects the one rounding case that lands exactly
  on `length`, and returns a value in `[0, length)` — `0` when there is no usable length.

`plugins/BitInvader/BitInvader.cpp:132-153` — `nextStringSample` (CCN 3) uses those two, so
the float-to-int cast is always performed on a value clamped into `[0, sample_length)`, and
`sample_length <= 0` can no longer reach the cast or a division.

Behaviour outside the bug is unchanged:

- A healthy note enters with its position already inside `[0, sample_length)`; `std::fmod` of
  such a value is that value, and the step formula is the same expression as before, so the
  rendered frames are bit-identical. The existing
  `soundingNoteKeepsItsNoteOnWavetable` slot still compares whole periods frame for frame and
  passes. The Part C harness agrees on a longer render:
  `PluginPortsMigrationTest::migratedPluginsPreserveBehaviour` PASSed, rendering 32768 samples
  through BitInvader and through the frozen pre-migration `partc_ref_bitinvader` module with
  the same digest — `bitinvader: 32768 samples | ... | sha256 migrated=4867c4e050125a70...
  reference=4867c4e050125a70...` (`test-partc-1.log:983`, slot result at line 999). That run
  is from round 7 and the product file has not changed since (`0201d517c4` holds it), so the
  comparison still covers this code; this round did not rebuild the Part C modules again.
- A frequency of exactly 0 (an unmapped microtuner key, `NotePlayHandle.cpp:695/711`) already
  produced step 0 before (`sample_length / (sample_rate / 0)` is `sample_length / inf`), and
  it still does; the read position stays at 0 and the same `sample_shape[0]` is returned.
- A very high but real pitch (e.g. 12.5 kHz: step about 57 of 200) wrapped in one subtraction
  before and wraps in one `fmod` now — same result.
- Audio thread: the change adds arithmetic only. `std::fmod` on floats allocates nothing,
  takes no lock, waits for nothing and logs nothing; `noteRenderMakesNoHeapAllocation` still
  measures 0 allocations per period.

## Test matrix

| path | covered by |
| --- | --- |
| normal render, unchanged output | `normalNoteFrequencyStillAdvancesTheWavetable` (phase moves at a real pitch), `soundingNoteKeepsItsNoteOnWavetable` (frame-exact), `noteRenderMakesNoHeapAllocation` (0 allocations), `PluginPortsMigrationTest::migratedPluginsPreserveBehaviour` (32768 samples, same sha256 as the frozen pre-migration module) |
| failure path: `+inf`, `1e30`, `NaN`, `-440` | `extremeNoteFrequencyKeepsTheRenderBounded` — 64 frames per pitch, each sample finite and one of the wavetable's own samples (a ramp wavetable, so a sample names the position read); the three pitches with no step must keep the position at sample 0 |
| exhaustion / top of the range | the `1e30` case in the same slot: the step is ~4.5e27, one `fmod` per frame, all samples in range |
| reconfiguration (`Sample length` knob) | `BitInvaderViewLengthTest` (graph resize) passes; a position from an older, longer wavetable is wrapped into the new length by the same `fmod` |
| degenerate length (`sample_length <= 0`) | `wrappedWavetableIndex` returns 0 — before the fix this looped forever (`0 >= 0`, `0 -= 0`); not reachable from the only caller (`m_graph.length()` is 4..200) |
| audio-thread constraints | `noteRenderMakesNoHeapAllocation` (allocation probe on the real note path) |
| supported platforms | `std::isfinite`/`std::fmod`/`std::thread`/`std::future` are standard C++20; no platform-specific code, and the test target is already registered for every platform (`tests/CMakeLists.txt:1718-1725, 2716-2725`) |

The test injects the pitch state instead of waiting for it: `frequency()` hands out the
handle's own `m_frequency` reference, so `PitchProbes::PitchProbes`
(`tests/src/plugins/BitInvaderAllocationTest.cpp:208-220`) writes the four values directly,
and the slot shows the `1e30` value reaches a real note through the session tuning table. The
2 s watchdog is a bound on a render that never returns, not a timing assertion: no sleeps, no
timing comparisons, and the worker's result is read only after `join`. If a render is stuck
the worker is detached and its two state holders are leaked on purpose, so the stuck worker
never reaches freed memory.

The checks are split so no new function is over the per-method ratchet target (CCN 10):
`extremeNoteFrequencyKeepsTheRenderBounded` is CCN 3, and the helpers `faultOf` (6),
`renderOnePitch` (3), `watchedRendersFinish` (3), `renderFaultMessage` (3),
`PitchProbes::PitchProbes` (2), `PitchProbes::keepAliveForAStuckWorker` (3) and
`finishesWithin` (2) are all inside it. Every assertion that was in the round-7 slot is still
there: the watchdog, the in-range check, the hold-the-position check and the messages.

## Commands and exit codes

All from the worktree root unless a `cd` is shown; every log is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-542.r8/logs/`.

| command | log | EXIT |
| --- | --- | --- |
| `cmake --build build --target BitInvaderAllocationTest BitInvaderLoadSettingsTest BitInvaderViewLengthTest -j4` (split test) | build-1.log | 0 |
| `cd build/tests && ctest -R BitInvader --output-on-failure --timeout 300` | test-green-1.log | 0 (3/3 pass) |
| `git diff 3436a808b6 -- plugins/BitInvader/BitInvader.cpp > .../logs/fix.patch` then `git apply -R .../logs/fix.patch` | patch-revert-1.log | 0 / 0 |
| `cmake --build build --target BitInvaderAllocationTest -j4` (fix reverted) | build-revert-1.log | 0 |
| `cd build/tests && ctest -R BitInvaderAllocationTest --output-on-failure --timeout 300` | test-revert-1.log | 8 (watchdog message above) |
| `git apply .../logs/fix.patch` | patch-reapply-1.log | 0 |
| `cmake --build build --target BitInvaderAllocationTest -j4` | build-reapply-1.log | 0 |
| `cd build/tests && ctest -R BitInvader --output-on-failure --timeout 300` | test-reapply-1.log | 0 (3/3 pass) |
| `bash tests/complexity-gate.sh --check` before the split | complexity-check-before.log | 2 (`lizard is not installed — run: pip install lizard`) |
| `PATH=<venv>/bin:$PATH bash tests/complexity-gate.sh --check` after the split | complexity-check-after.log | 0 (`PASS (check mode: no regressions; baseline not written)`) |
| `<venv>/bin/lizard tests/src/plugins/BitInvaderAllocationTest.cpp plugins/BitInvader/BitInvader.cpp` | lizard-ccn.log | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | 0 |
| both gates re-run after this report was written: `PATH=<venv>/bin:$PATH bash tests/complexity-gate.sh --check` and `python3 .../feature_check.py <worktree>` | complexity-check-final.log, gates-2.log | 0 / 0 |

The `lizard` used for the two rows above was installed for this session only, in a throwaway
virtualenv under the log folder (`venv/`, deleted after the runs); the worktree and the
repository's tools were not modified. Measured numbers (lizard output in `lizard-ccn.log`):

```
lmms::BitInvaderAllocationTest::extremeNoteFrequencyKeepsTheRenderBounded@384-415  CCN 3
lmms::faultOf@237-248                         CCN 6
lmms::renderOnePitch@251-263                  CCN 3
lmms::watchedRendersFinish@268-282            CCN 3
lmms::renderFaultMessage@285-299              CCN 3
lmms::PitchProbes::PitchProbes@208-220        CCN 2
lmms::PitchProbes::keepAliveForAStuckWorker@225-229  CCN 3
lmms::wavetableStep@61-70 (product)           CCN 6
lmms::wrappedWavetableIndex@73-83 (product)   CCN 6
lmms::BSynth::nextStringSample@132-153        CCN 3
```

Gate table (`gates-2.log`, the run after this report was written; `gates-1.log` reports the
same result for the code):

```
feature-check kads-new-p10-542 (base 3436a808b, 4 changed files; logs in .../build/feature-check)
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

`plugins/BitInvader/BitInvader.cpp` is already declared in `tests/upstream-modifications.txt`
(line 5457, Q050-486), so no ledger edit was needed. No new product file, no header change,
no control command.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `git diff 3436a808b6 -- plugins/BitInvader/BitInvader.cpp > fix.patch` EXIT 0 (61 lines),
  `git apply -R fix.patch` EXIT 0, build EXIT 0, `ctest -R BitInvaderAllocationTest` EXIT 8
  with `'finished' returned FALSE. (a malformed note frequency must not stall
  nextStringSample: the render did not finish inside the 2 s watchdog)`. Re-applied:
  `git apply fix.patch` EXIT 0, build EXIT 0, `ctest -R BitInvader` EXIT 0 (3/3 pass). Logs:
  `patch-revert-1.log`, `build-revert-1.log`, `test-revert-1.log`, `patch-reapply-1.log`,
  `build-reapply-1.log`, `test-reapply-1.log`.
- **The complexity ratchet passes, measured, not assumed.** The round-7 submit was sent back
  because `tests/complexity-gate.sh` measured the new slot at CCN 15. The slot now delegates
  to the helpers listed above; the same script, run here with lizard on `PATH`, reports
  `PASS (check mode: no regressions; baseline not written)` and exits 0
  (`complexity-check-after.log`), and lizard measures every new function at CCN 6 or less
  (`lizard-ccn.log`). The baseline was not touched, no gate was weakened, and every assertion
  from the round-7 test is still in the split version.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It injects the pitch
  values it needs — the four frequencies are written through the `frequency()` reference
  (`tests/src/plugins/BitInvaderAllocationTest.cpp:216`) and the `1e30` value is shown
  reachable through `SessionTuning::setNoteFrequency` (`:391-399`). The 2 s watchdog only
  stops a render that never returns (a `std::packaged_task` on one `std::thread`,
  `wait_for`, then `join`); it asserts nothing about speed, and no slot sleeps. The worker
  owns its render states, writes only the one report, and the main thread reads it after the
  join; on timeout the states are leaked so the detached worker sees no freed memory and the
  slot returns before touching the report.
- **The fix is at the cause and complete; every caller and sibling checked.**
  `nextStringSample` has exactly one caller, `BitInvader::playNoteImpl`
  (`plugins/BitInvader/BitInvader.cpp:325`); `sample_realindex` is read and written nowhere
  else (`plugins/BitInvader/BitInvader.h:65` declares it, `BitInvader.cpp:110` initialises
  it). The wider type is safe: the phase stays `float`, `wrappedWavetableIndex` returns
  `[0, sample_length)`, and the `int` cast and `sample_index` therefore stay inside
  `[0, wavetableSize)`. `tests/reference/BitInvader/BitInvader.cpp:103-110` is the frozen
  pre-migration baseline, built as the `partc_ref_bitinvader` module and compared
  sample-exactly against the product by `PluginPortsMigrationTest`; it must keep the old code
  to be a baseline, and the comparison passes with identical digests, so it is untouched.
- **No collateral damage.** Nothing persisted changes: no model, project, save or settings
  code is touched, so old projects load as before. The only values whose path changes are a
  frequency that is not finite or not positive, and a wavetable length of 0 or less — states
  that previously hung or indexed out of bounds. Values that legitimately exist all keep
  their behaviour: a real note (frequency > 0) renders the identical expression as before,
  a frequency of exactly 0 (unmapped microtuner key) still gives step 0, and a very high real
  pitch still wraps to the same sample. The frame-exact slot
  `soundingNoteKeepsItsNoteOnWavetable`, `noteRenderMakesNoHeapAllocation` and the 32768
  sample `PluginPortsMigrationTest` comparison against the frozen module all still pass.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — the verdict is FIXED, and the
  before code and the failing run above are the evidence for it.

Reviewer diagnostic checkpoint of round 7, items 1-3 (lane/model routing, the
`qwenfix.fix_one` no-commit retry and its preamble) are harness changes outside this
worktree (`/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/`); I did not edit them, and the
lane model identity is not exposed to the worktree, so I cannot record it from evidence. Item
4 is respected: this round is still the single bug new-p10-542. Item 5 is the change
described above.

## Other findings

- `src/core/NotePlayHandle.cpp:718` can still leave an infinite or `NaN` `m_frequency` in a
  handle (an unbounded detune overflows `exp2`), and that state reaches every consumer of
  `nph->frequency()`. This unit bounds BitInvader's own use of it; other consumers belong to
  their own clusters (for example `docs/qwen-fixes-2026-10/cluster-new-p10-320.md` for
  RackZoneFeed and `cluster-new-p16-228.md` for Sfxr).
- `tests/reference/BitInvader/BitInvader.cpp:103-110` still contains the unbounded loop. That
  copy is the frozen pre-migration baseline, not product code; it has to keep the old code for
  the sample-exact comparison, and that comparison passes (see above), so it is left as it is.
- `PluginPortsMigrationTest` also fails four slots that have nothing to do with this change:
  `malletsVoiceLimitIsEnforcedPerInstrument`, `malletsVoiceLimitSurvivesDeviceChange`,
  `nonRealtimeLadspaEffectsAreInvalid` (SWH Decimator fixture not loaded) and
  `slice8PluginsAreLiveAndExact` (malletsstk rendered silence) — round 7's log
  `test-partc-1.log:2536, 3306, 5641, 12595`. They render Mallets/STK and LADSPA fixtures,
  never a BitInvader, and share no code with this diff, so they are pre-existing on this box
  and belong to their own units. Not touched here.
- `tests/complexity-gate.sh` cannot run on a stock machine in this environment: lizard is not
  installed, so the gate exits 2 with `lizard is not installed — run: pip install lizard`
  (`complexity-check-before.log`). This session installed it into a throwaway venv under the
  log folder to measure; the repository was not changed.
