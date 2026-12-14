FALSE-POSITIVE

new-p10-500: FALSE-POSITIVE

# Cluster new-p10-500: "Empty sample can make `beatLen()` divide by zero"

## Verdict

The divisor in `AudioFileProcessor::beatLen()` cannot be zero, so there is no divide by zero, no
`NaN`, and no undefined `floor(NaN)` cast in this branch. No product code was changed.

The finding (historical line `plugins/AudioFileProcessor/AudioFileProcessor.cpp:289`) now lives at
`plugins/AudioFileProcessor/AudioFileProcessor.cpp:437-459`. The quotient is built at `:449-450`:

```cpp
const auto sampleRateRatio = static_cast<double>(Engine::audioEngine()->outputSampleRate())
    / m_sampleRate.load(std::memory_order_relaxed);
```

`m_sampleRate` is a mirror of the installed sample's own rate. It is declared at
`plugins/AudioFileProcessor/AudioFileProcessor.h:226`, initialised from `m_sample.sampleRate()`, and
written in exactly one place, `replaceSample()` (`plugins/AudioFileProcessor/AudioFileProcessor.cpp:518-519`),
from the sample that was just installed. `m_sample` itself is assigned only there (`:518`). So the
divisor is always the rate of a buffer that came from one of two factories, and both guarantee a
positive rate:

1. **An empty sampler, and every failed decode, carries the engine's rate, never 0.**
   `SampleBuffer::emptyBuffer()` hands back the shared default buffer, whose rate is
   `engineSampleRate()`: the engine's output rate, or the lowest supported rate (8000) before
   `Engine::init()` (`src/core/SampleBuffer.cpp:95-109`, the member default at
   `include/SampleBuffer.h:111`). The finding's trigger, "a newly created sampler whose sample rate is
   zero", therefore does not exist. Measured: an empty sampler answers `beatLen() == 0` on this branch
   with no product change (`emptySamplerHasNoNoteLength` PASS in `test-1-red.log`).
2. **Project-embedded audio cannot carry a non-positive rate.** `loadSettings()`'s `sampledata`
   branch builds the sample with `SampleBuffer::fromBase64()` (`AudioFileProcessor.cpp:379`), which
   replaces any rate `<= 0` with the engine rate and says why in the comment above the check
   (`src/core/SampleBuffer.cpp:145-172`, check at `:157`; projects reach it through
   `src/core/SampleClip.cpp:1117` too).
3. **A file cannot carry a non-positive rate.** `setAudioFile()` builds the sample with
   `SampleBuffer::fromFile()` (`AudioFileProcessor.cpp:491`, installed at `:497`), which returns the
   decoder's rate (`src/core/SampleBuffer.cpp:141-142`), and every decoder either refuses a
   non-positive rate or synthesises at the engine's rate: libsndfile's open is checked
   (`src/core/SampleDecoder.cpp:132-142`, rate at `:174`), `.ds` files are synthesised at
   `engineRate` (`src/core/SampleDecoder.cpp:192-201`), and the Ogg path cannot hand back a rate it
   never reached because `ov_open_callbacks()` refuses the stream first
   (`src/core/SampleDecoder.cpp:204-249`, the check at `:212`). This was not
   assumed - it was measured, for all three shapes, in this lane's build:

   | Crafted file | Result |
   | --- | --- |
   | WAV, **rate field** zeroed (byte rate left correct) | refused: `QWARN "Failed to load sample ..."`, frames 0, the replacement buffer carries 44100 (`test-2-probe.log`) |
   | WAV, **byte-rate field** zeroed (rate left correct) | decodes: 88200 frames at 44100 (`test-2-probe.log`) - so it is the rate, not the byte rate, that is refused |
   | CAF, `mSampleRate = 0.0` | refused, frames 0, rate 44100 (`test-3-probe-caf.log`) |
   | CAF, `mSampleRate = 44100.0` (control) | decodes: 1000 frames at 44100 (`test-3-probe-caf.log`) |
   | Ogg Vorbis, identification-header rate `0` with a recomputed page CRC | refused, frames 0, rate 44100 (`test-5-probe-ogg-verbose.log`) |
   | Ogg Vorbis, the same encoder output unpatched (control) | decodes: 88200 frames at 44100 (same log) |

   The sampler driven with that zero-rate stream answers `beatLen=0` (same log), i.e. even a decoder
   that let a 0 through today would land on the empty-rate path, not on a division.

The intended contract is the one the code already states at `src/core/SampleBuffer.cpp:150-156`: "a
rate that is not positive ... would build a buffer whose frames-per-tick is 0, and the clip mapping
divides by that rate (`Engine::framesPerTick`) ... the buffer always carries a rate the mapping can
divide by". `Engine::framesPerTick` and `beatLen()` divide by the same value; the rule is enforced at
the factories, not at each divisor, so `beatLen()` relying on it is by design.

The empty-sample half of the finding is not a defect either. With a positive rate and
`duration == 0` (an empty sample: `endFrame() == startFrame() == 0`), the product is
`0 * freqFactor * ratio = 0`, which is the `0` every caller reads as "use the default note length"
(`src/tracks/InstrumentTrack.cpp:752-762`; the answer becomes a note's length in
`src/core/NotePlayHandle.cpp:536-543`). No `NaN` appears because nothing is infinite.

## Callers and siblings

- Callers of the answer: `src/tracks/InstrumentTrack.cpp:752-762` (one call site, `:756`) returns
  `len` only when `len > 0` and otherwise falls back to `m_soundShaping.envFrames()`; the note path is
  `src/core/NotePlayHandle.cpp:536-543`. `0` is the defined "keep the default" answer, not an error.
- Siblings: `beatLen` is overridden once in the product
  (`plugins/AudioFileProcessor/AudioFileProcessor.h:75`); `Instrument::beatLen` is `return 0`
  (`src/core/Instrument.cpp:110-113`). There is no second division to keep consistent.
- The wider type, for the record: `f_cnt_t` is `std::uint64_t` (`include/LmmsTypes.h:43`), so a
  `NaN`/negative cast (`cvttsd2si`) would produce `0x8000000000000000`, a **positive** `f_cnt_t` that
  `len > 0` would not filter - the note would get an essentially infinite length. That is the reason
  a guard would matter if the state were reachable. It is not reachable, which is why no guard is
  added here.

## Why there is no fix and no regression test

A guard of the form `if (sampleRate <= 0 || duration <= 0) { return 0; }` cannot change any reachable
behaviour: for a positive rate with `duration == 0` the function already returns 0, and no reachable
state has a non-positive rate. To make a test that fails without such a guard I would have to build a
`Sample` with rate 0 in C++ and push it into the plugin, which no product path can do - the test would
prove nothing about the product. I did not add a defensive guard for a state the product cannot enter
(`Do not guess a fix`).

The finding's own regression test was written first and run anyway, as the RED step, because it is
also the experiment that decides reachability: it crafted a WAV stating 0 Hz, asserted the buffer
decodes with rate 0, and asserted `beatLen() == 0`. It **FAILED (EXIT=8) on its precondition** - the
decoder refuses the file (`test-1-red.log`: `'buffer->size() > 0' returned FALSE`, plus the
`QWARN "Failed to load sample"` above it). That failure is the evidence that the state is
unreachable, not a product defect. The probe tests were then reverted (`git restore`, EXIT=0); the
commit contains only this report.

Because no product file changed, procedure step 4b has nothing to reverse: there is no `fix.patch`,
no reverted build and no restored build to report. The equivalent evidence - "does the suspicious
state change anything?" - is the probe table above, run against the shipping module.

## Test matrix

| Path | What it would have to show | Result on this branch |
| --- | --- | --- |
| Normal: a decoded sample with a positive rate | `beatLen()` = remaining frames x rate ratio | Unchanged; the sampler's own tests pass (`SamplerVoiceReuseTest`, `SamplerEnvelopeTest`, `test-7-family.log`) |
| Failure: a source with no frames (empty sampler, failed decode, refused file) | a defined `0`, not `NaN` | `beatLen() == 0`, measured with no product change (`test-1-red.log`, `test-5-probe-ogg-verbose.log`) |
| Failure: a source whose stated rate is not positive | cannot be produced by file, project data, default or command | measured for WAV, CAF, Ogg (table above); refused at `fromBase64` by code |
| Exhaustion | not applicable: `beatLen()` takes no resource and has no limit to exhaust | - |
| Reconfiguration: `setAudioFile()` while a note sounds | the mirror follows the installed buffer under the model guard | existing `setAudioFilePublishesUnderOneModelGuard` and `replacingTheSampleKeepsASoundingNoteOnItsSource` PASS (`test-1-red.log`) |
| Audio thread | nothing new may allocate, lock, wait, log or emit | no product change; `beatLen()` reads two atomics and does arithmetic, as before |
| Supported platforms (Qt 5.15 / MSVC / macOS) | no new API, no POSIX assumption | no product change, so no platform risk; the probes used only `QFile`, `SampleBuffer` and QtTest |

## Commands and exit codes

All commands were run in
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-500`
(branch `bugs/qwen-new-p10-500`, base/HEAD `23cd3568d9a36b46186ada831ed4f536e29749f2`). `L` is
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-500.r1/logs`.

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target SamplerVoiceReuseTest -j4 > $L/build-1-red.log 2>&1` | 0 | `build-1-red.log` |
| 2 | `cd build/tests && ctest -R SamplerVoiceReuseTest --output-on-failure > $L/test-1-red.log 2>&1` | 8 (the crafted 0 Hz WAV is refused: `'buffer->size() > 0' returned FALSE`; `emptySamplerHasNoNoteLength` PASS) | `test-1-red.log` |
| 3 | `cmake --build build --target SamplerVoiceReuseTest -j4 > $L/build-2-probe.log 2>&1` | 0 | `build-2-probe.log` |
| 4 | `cd build/tests && ctest -R SamplerVoiceReuseTest --output-on-failure > $L/test-2-probe.log 2>&1` | 8 | `test-2-probe.log` (WAV rate vs byte rate probe) |
| 5 | `cmake --build build --target SamplerVoiceReuseTest -j4 > $L/build-3-probe-caf.log 2>&1` | 0 | `build-3-probe-caf.log` |
| 6 | `cd build/tests && ctest -R SamplerVoiceReuseTest --output-on-failure > $L/test-3-probe-caf.log 2>&1` | 8 | `test-3-probe-caf.log` (CAF rate 0.0 refused, 44100 accepted) |
| 7 | `python3 $L/make-zero-rate-ogg.py $L/ogg` | 0 | printed `probe.ogg: rate=44100 ...; probe-zero-rate.ogg: rate=0, crc=0xefa66856` |
| 8 | `cmake --build build --target SamplerVoiceReuseTest -j4 > $L/build-4-probe-ogg.log 2>&1` | 0 | `build-4-probe-ogg.log` |
| 9 | `cd build/tests && ctest -R SamplerVoiceReuseTest --output-on-failure > $L/test-4-probe-ogg.log 2>&1` | 0, but it printed only the summary, so I reran it with `-V` (run 10) to capture the probe's `qInfo` lines | `test-4-probe-ogg.log` |
| 10 | `cd build/tests && ctest -R '^SamplerVoiceReuseTest$' -V > $L/test-5-probe-ogg-verbose.log 2>&1` | 0 | `test-5-probe-ogg-verbose.log` (Ogg rate 0 refused; sampler `beatLen=0`) |
| 11 | `git restore --worktree -- tests/src/core/SamplerVoiceReuseTest.cpp` | 0 | probe tests removed |
| 12 | `cmake --build build --target SamplerVoiceReuseTest -j4 > $L/build-5-clean.log 2>&1` | 0 | `build-5-clean.log` (clean source) |
| 13 | `cmake --build build --target SamplerEnvelopeTest -j4 > $L/build-6-envelope.log 2>&1` | 0 | `build-6-envelope.log` (that target had never been built in this lane) |
| 14 | `cd build/tests && ctest -R '^(SamplerEnvelopeTest\|SamplerVoiceReuseTest)$' --output-on-failure > $L/test-7-family.log 2>&1` | 0 | `test-7-family.log` (2/2 passed) |
| 15 | `git status --short` after 11 and after 14 | 0, no output | worktree clean |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-500 > $L/submit-check-1.log 2>&1` | 1 | `submit-check-1.log`: 5 PASS, one FAIL (the gate wrapper, see Gates), five ASK items answered below |

Test runs 2, 4 and 6 also report `1 failed` - always the temporary probe test, and in run 2 the
failure is the one that proves the refused 0 Hz file. Every probe test was removed before the commit;
no test is added by this report.

## Gates

`feature_check.py` **cannot run inside this agent session**: it computes its ratchet baseline with
`git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach <base>`, the
session's command guard refuses that checkout (it refuses every `git checkout` in a Bunny lane), and
the cache it would write into is on a read-only mount. The exact output is in
`feature-check-1.log`:

```
bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2'
  is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
...
subprocess.CalledProcessError: Command '[...]' returned non-zero exit status 97.
```

The cached tree is already at that commit (measured: `git -C .../gate-baselines/tree rev-parse HEAD`
= `23cd3568d9a36b46186ada831ed4f536e29749f2`), and `23cd3568d9...json` is absent from the cache; my
attempt to write it with the gate's own functions failed with `OSError: [Errno 30] Read-only file
system` (`base-listing.log`), and `mount` shows
`/dev/nvme0n1p2 on /home/kruzzzzy/.local/share/zene-bunny-fix type btrfs (ro,...)`. I did not change
the gate or the baseline.

So I ran the eight gate commands `feature_check.py` drives, individually, from the worktree:

| Gate | Command | Exit | Log |
| --- | --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| complexity | `bash tests/complexity-gate.sh --check` | 2, then **0** | `gate-complexity.log` (exit 2: `lizard is not installed`), `gate-complexity-2.log` (after installing lizard into a scratch venv: `PASS (check mode: no regressions; baseline not written)`) |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log` (`PASS (check mode: no regressions; baseline not written)`) |

The complexity gate's first exit 2 is a missing tool, not a regression. It was installed with
`python3 -m venv $L/venv; $L/venv/bin/pip install --quiet lizard` (VENV_EXIT=0, PIP_EXIT=0 in
`lizard-install.log`); the venv is scratch and is removed at the end. No gate limit, baseline or
script was edited.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Not applicable: there is no product change, so there is nothing to revert. The finding's test was
  written and run first and failed (EXIT=8, `test-1-red.log`) on its own precondition - the crafted
  0 Hz file is refused by the decoder - which is the measurement that decides the verdict, not a
  defect to fix. The probe tests were then removed with `git restore` (EXIT=0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probes had none: the input
  was a file written by the test (`writeWav`), the same WAV with one 4-byte header field zeroed, a
  CAF built byte by byte in the test, and an Ogg built once by `make-zero-rate-ogg.py` with its page
  CRC recomputed. Every value was injected, no sampler state was shared, and each assertion is on a
  decoded buffer or on `beatLen()`'s return value.
- **The fix is at the cause and complete (every caller and sibling checked).** There is no fix. I
  checked the single call site (`InstrumentTrack.cpp:752-762`), the single override
  (`AudioFileProcessor.h:75`), the base class (`Instrument.cpp:110-113`), the only two installs of a
  sample (`AudioFileProcessor.cpp:379`, `:491/:497`), the single write of the mirror (`:518-519`) and
  the wider type (`LmmsTypes.h:43`). All of them are consistent with a positive rate.
- **No collateral damage.** No product, test, schema or registration file changed; the commit touches
  only this report. Old projects load exactly as before (the `sampledata` path is untouched), and no
  limit or check was added that could reject another caller.
- **FALSE-POSITIVE evidence (code or intended contract).** `AudioFileProcessor.cpp:437-459` (the
  division at `:449-450`), `AudioFileProcessor.h:226` (the mirror), `AudioFileProcessor.cpp:518-519`
  (its single writer), `SampleBuffer.cpp:95-109` and `SampleBuffer.h:111` (the empty buffer's rate),
  `SampleBuffer.cpp:145-172` with the contract at `:150-156` (the factory rule), `SampleDecoder.cpp:132-142,
  :174, :177-201, :204-249` (the decoders), plus the measured refusals in `test-2-probe.log`,
  `test-3-probe-caf.log` and `test-5-probe-ogg-verbose.log`.
- **Gates FAIL (`feature_check.py`).** Explained above: inside this agent session the wrapper cannot
  compute a base listing (its own `git checkout` is refused by the session's command guard, and the
  cache directory it would write is mounted read-only), and the base commit here is not among the
  cached listings, so it aborts before printing a table. Its eight gates were run one by one from the
  worktree and pass (complexity after installing its missing `lizard`). This is an environment
  limitation of the session, not a result of this change set (`git diff base..HEAD` has no product
  file); the same wrapper would fail identically on an untouched checkout of this commit.

## Other findings

- The same expression has a second unguarded divisor: `freqFactor` divides by `note->frequency()`
  (`AudioFileProcessor.cpp:444`). I found no path where a note's frequency is 0 (it derives from the
  MIDI key and the track's base frequency), so I did not touch it; if a future change ever lets a note
  carry frequency 0, the same `+inf -> f_cnt_t` undefined cast applies.
- `feature_check.py` cannot serve any agent session whose base commit is not already in
  `~/.local/share/zene-bunny-fix/qwen/gate-baselines`: the cache directory is mounted read-only and
  the wrapper's own `git checkout` into its cached tree is refused by the session's command guard, so
  it aborts before printing a table. Not fixed here (tooling outside the worktree).
- `SamplerEnvelopeTest` had a registered ctest entry but no built executable in this lane's
  `build/tests` (ctest reported "Not Run" on my first family run). Building the target fixed it; the
  test passes. Not a defect.
