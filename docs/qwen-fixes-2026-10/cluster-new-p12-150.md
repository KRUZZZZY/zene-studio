FALSE-POSITIVE

# Cluster new-p12-150: "NES filter becomes unstable at high sample rates"

## Evidence

- `plugins/Nes/Nes.h:62`: `const float NES_SIMPLE_FILTER = 1.f / 20.f;`. It is a compile-time constant (0.05), not a user-adjustable parameter. The finding's "any `NES_SIMPLE_FILTER` value above about 0.459" cannot occur: nothing varies it.
- `plugins/Nes/Nes.cpp:97`: `m_nsf = NES_SIMPLE_FILTER * ( m_samplerate / 44100.0 );`
- `plugins/Nes/Nes.cpp:407` and `:425`: `std::lerp(pin, last, m_nsf)` is `y[n] = (1-m_nsf)*x[n] + m_nsf*y[n-1]`. It is a one-pole IIR with its pole at `m_nsf`, so it is stable for `m_nsf < 1`.
- `include/AudioEngine.h:86`: `SUPPORTED_SAMPLERATES = {44100, 48000, 88200, 96000, 192000}`. The setup dialog (`src/gui/modals/SetupDialog.cpp:623`) and the export dialog (`src/gui/modals/ExportProjectDialog.cpp:112`) offer only these rates.
- Resulting `m_nsf` (computed with `python3`: `0.05*sr/44100`):
  - 96 kHz: 0.1088
  - 192 kHz (the highest supported rate): 0.2177
  - `m_nsf` reaches 1 only at `44100/0.05` = 882 000 Hz, which is 4.6 times the highest supported rate.
- So at 96 kHz the filter is well inside the stable region. The finding's "when" is wrong, because it assumed `NES_SIMPLE_FILTER` was about 0.46 or more, and it is 0.05.

Non-bug observation: scaling the coefficient linearly with the sample rate does not keep a fixed time constant. A constant time constant would need `pow(0.05, 44100/sr)`. That changes the filter's tone at non-44.1 kHz rates, and it is not an instability. Changing it would alter the sound of existing projects, so it is out of scope for this finding.

No product code changed and no test was added. Nothing was built or run: the verdict rests on the code and constants cited above (the numbers come from a one-line `python3` calculation).

## Other findings

- Linear sample-rate scaling of the NES filter coefficient (see above) is a tonal inconsistency across sample rates, not an instability.
- `AudioEngine.cpp:492-493` floors the configured `samplerate` at 44100 but has no upper bound. A hand-edited config above 882 kHz would be the only way to reach `m_nsf >= 1`. That is not a supported setup.

## Self-check

- Regression test fail/pass: not applicable. The verdict is FALSE-POSITIVE, there is no product change to revert, and no test was written (`submit_check.py` reported it as a claim-only closure).
- Determinism: no test was added.
- Cause and completeness: no fix. The only users of `m_nsf` are `plugins/Nes/Nes.cpp:97`, `:407` and `:425`; the same pattern in `tests/reference/Nes/Nes.cpp` is a frozen reference and untouched.
- Collateral damage: none, because no product file changed. The fork-sources registration of this report is the only non-doc edit.
- Code that shows the verdict: `plugins/Nes/Nes.h:62` (constant 0.05), `plugins/Nes/Nes.cpp:97,407,425` (one-pole filter, stable while `m_nsf < 1`), `include/AudioEngine.h:86` (rates up to 192000, giving `m_nsf` = 0.218).

## Commands

- `python3 submit_check.py <worktree> new-p12-150 > logs/submit-1.log 2>&1`: EXIT=0, `RESULT: PASS - submit`. It includes the feature_check gates, all PASS.

Delegation: none. Haiku was unavailable this session. DeepSeek was not used because there were no builds or tests to run, since the verdict needs no product change.
