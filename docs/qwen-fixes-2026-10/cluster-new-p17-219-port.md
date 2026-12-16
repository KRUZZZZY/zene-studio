FIXED

# Port: Closed or unavailable capture state retains stale details

Verdict: REAL. `AudioInputPath::publishOpen` (`src/core/AudioInputPath.cpp:202-217`)
records the device, granted channels, granted rate, bus pair and sample format of the
device that opened. Its two siblings dropped only part of that when the capture went
away, so a closed or refused capture still reported the old device's granted details
through `record.input_get_state` (`src/core/ControlRecordingSupport.cpp:245-251`:
`capture_device`, `capture_rate`, `capture_left`, `capture_right`, `capture_format`):

- `publishClosed` (`src/core/AudioInputPath.cpp:234-242`, pre-fix) set only `open`,
  `reason` and `channels` — `rate`, `left`, `right` and `sampleFormat` kept the closed
  device's values (proven RED below: `live.rate == 48000` after close).
- `publishUnavailable` (`src/core/AudioInputPath.cpp:220-231`, pre-fix) zeroed `rate`
  but kept the previous device's `left`/`right`/`sampleFormat`.
- The `markCaptureFailed` overlay in `live()` (`src/core/AudioInputPath.cpp:183-189`,
  pre-fix) zeroed only `channels`, leaving the failed device's rate, format and pair.

All three close-out paths now drop the granted details the same way: rate 0, empty
format, and the default stereo pair (left 0, right 1 — the `Live` defaults in
`include/AudioInputPath.h:117-119`). The attempted device name and the reason are kept
(`publishUnavailable` sets `device`; `publishClosed` keeps the last device name, as
before). No header changed, no new lock or allocation: the publishes already held the
state mutex, and the overlay edits the copy `live()` already makes.

Sibling check: ALSA's `deviceTiming()` already gates the capture rate on
`m_captureOpen && m_captureGrantedRate > 0` (`src/core/audio/AudioAlsa.cpp:915-918`),
and `closeCapture()` zeroes `m_captureGrantedRate`/`m_captureChannels`
(`src/core/audio/AudioAlsa.cpp:583-584`), so the diagnostics path was already honest;
the stale details lived only in the shared `AudioInputPath` state, which is the single
convergence point for the ALSA, JACK (`src/core/audio/AudioJack.cpp:130,535`) and
PortAudio (`src/core/audio/AudioPortAudio.cpp:230`) publishers. Fixing it there covers
every backend; no per-backend change was needed.

## Regression test

`tests/src/core/RecordingInputPathTest.cpp::closedOrUnavailableCaptureRetainsNoStaleDetails`
(existing file/target, no new registration beyond this report in `tests/fork-sources.txt`
and the two `tests/upstream-modifications.txt` entries): opens a 4-channel 48 kHz
`float` capture on bus pair (2,3), closes it, reopens wider at 44.1 kHz `s16_le` and
refuses it, then reopens and fails it on the capture thread via `markCaptureFailed`.
Each closed-out state must report `open=false`, `channels=0`, `rate=0`, `left=0`,
`right=1`, empty `sampleFormat`, with the close/refusal reason (and, for the refusal,
the attempted device) intact. Deterministic: no threads, no clock, no hardware.

## Commands and EXIT codes

All build/test output in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-219-port.r2/logs/`.

| step | command | EXIT | log |
|---|---|---|---|
| RED build | `cmake --build build -j4 --target RecordingInputPathTest` | 0 | `build-1-red.log` |
| RED run (test only, no fix) | `ctest -R RecordingInputPathTest --output-on-failure` (from `build/tests`) | 8 | `test-1-red.log` — FAIL `live.rate`: actual 48000, expected 0, at `RecordingInputPathTest.cpp(406)` |
| GREEN build | `cmake --build build -j4 --target RecordingInputPathTest` | 0 | `build-2-green.log` |
| GREEN run | `ctest -R RecordingInputPathTest --output-on-failure` | 0 | `test-2-green.log` |
| 4b revert | `git diff -- src/core/AudioInputPath.cpp > …/fix.patch && git apply -R …/fix.patch` | 0 | — |
| 4b revert build | `cmake --build build -j4 --target RecordingInputPathTest` | 0 | `build-3-revert.log` |
| 4b revert run | `ctest -R RecordingInputPathTest --output-on-failure` | 8 | `test-3-revert.log` — same FAIL |
| 4b re-apply | `git apply …/fix.patch` | 0 | — |
| 4b re-apply build | `cmake --build build -j4 --target RecordingInputPathTest zene` | 0 | `build-4-reapply.log` |
| 4b re-apply run | `ctest -R RecordingInputPathTest --output-on-failure` | 0 | `test-4-reapply.log` |
| family build | `cmake --build build -j4 --target AudioAlsaCaptureErrorTest AudioPortAudioInputPathTest AudioJackPortRestartTest AudioDeviceDiagnosticsTest CapturePublisherTest` | 0 | `build-5-family.log` |
| family run | `ctest -R '^(RecordingInputPathTest\|AudioAlsaCaptureErrorTest\|AudioPortAudioInputPathTest\|AudioJackPortRestartTest\|AudioDeviceDiagnosticsTest\|CapturePublisherTest)$' --output-on-failure` | 0 | `test-5-family.log` — 6/6 passed |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` — all PASS |

## Self-check

- REAL with evidence: the RED run above (`test-1-red.log`, EXIT 8) shows `live.rate`
  still 48000 after `publishClosed`; the code cited shows why (pre-fix
  `publishClosed` never touched `rate`/`left`/`right`/`sampleFormat`).
- Regression test fails without the fix and passes with it: RED EXIT 8 (8 passed,
  1 failed), GREEN EXIT 0, and the 4b revert/re-apply pair reproduced both
  (`test-3-revert.log` EXIT 8, `test-4-reapply.log` EXIT 0).
- Fix at the cause, siblings checked: the three close-out paths in
  `src/core/AudioInputPath.cpp` (publishClosed, publishUnavailable, the live()
  failure overlay) are now consistent; ALSA `deviceTiming()` already guarded
  (`AudioAlsa.cpp:915`), JACK/PortAudio publish through the same functions.
- No collateral damage: saved projects/config untouched (no project data in this
  state); device name and reason preserved exactly as before; `open`/`channels`
  behaviour unchanged; counters (`framesCaptured`, `overruns`) untouched.
- Realtime/undo/commands: publishes already ran under the state mutex off the audio
  thread (header contract, `include/AudioInputPath.h:64-66`); the change adds four
  field writes inside the existing locked sections and four on the `live()` copy —
  no allocation, no new lock, no control command added, no undo surface.
- Registration: `tests/fork-sources.txt` gained this report; `tests/upstream-modifications.txt`
  gained the product and test entries; both list files end with a newline. Gates
  (`gates-1.log`, EXIT 0) all PASS, including complexity/file-length.
- Race note: local TSan does not run on this box; the change follows the existing
  mutex/atomic split (overlay writes only the caller-owned `live()` copy), so no new
  race surface. The capture thread's `markCaptureFailed` remains one atomic store.

## Other findings

None noticed in the searched area.
