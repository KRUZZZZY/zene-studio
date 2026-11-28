FIXED

# Cluster 5463 - PortAudio capture is absent from the input path's live state

## Verdict: REAL, fixed

## Evidence
- Before: `src/core/audio/AudioPortAudio.cpp` (constructor, success tail) set `m_inputChannels` / `m_supportsCapture` and called `prepareCapture()` but never called `AudioInputPath::publishOpen()` / `publishUnavailable()` / `publishClosed()`. JACK does (`src/core/audio/AudioJack.cpp:130`, `:344-346`) and so does ALSA (`src/core/audio/AudioAlsa.cpp:371-533`). `AudioInputPath::recordableChannelCount()` (`src/core/AudioInputPath.cpp:242-253`) only trusts `live.open && live.channels`, otherwise returns `DefaultChannels` (2, `include/AudioInputPath.h:96`), so channels 2.. of a wider PortAudio input were refused for routes.
- Earlier note `docs/bunny-fixes-2026-10-05/engine/batch-23.md` said PortAudio was not built in this tree; `build/lmmsconfig.h:31` now has `#define LMMS_HAVE_PORTAUDIO`, so the file compiles and is testable.
- RED (test before fix): `AudioPortAudioInputPathTest` failed 3 of 3 cases at `live.captureCapable` ("PortAudio implements capture but did not say so"), see `logs/test-1-red.log`.

## Fix (`src/core/audio/AudioPortAudio.cpp`)
- Two small helpers in the anonymous namespace: `publishCapture()` (open with the granted channel count and rate, or unavailable with a reason when no input device was opened) and `publishCaptureRefused()` (PortAudio's own error text).
- Constructor: publishes open/unavailable after a successful open; publishes unavailable with PortAudio's text on the three failure returns (device count, format unsupported, open stream).
- Destructor: `publishClosed("closed")` after `Pa_CloseStream`, only when `m_supportsCapture` (a device that never opened keeps its refusal reason).
- Realtime: all calls are in the constructor/destructor (UI thread), none in `processCallback`; `AudioInputPath` contract (`include/AudioInputPath.h:61-66`) is respected.

## Regression test
`tests/src/core/AudioPortAudioInputPathTest.cpp` (registered in `tests/CMakeLists.txt` under `if(LMMS_HAVE_PORTAUDIO)` and `tests/fork-sources.txt`). PortAudio is faked by defining `Pa_*` in the test, so there is no hardware, timing or thread:
- `openFourChannelInputIsPublishedAndClosed`: 4-channel input -> `live().open`, channels 4, `recordableChannelCount()==4`; after destruction back to 2; reopen with 6 -> 6.
- `noInputDeviceIsPublishedAsUnavailable`: unmatched/zero-channel input -> capture capable, not open, reason set, stale 4-channel state cleared.
- `refusedStreamIsPublishedWithItsReason`: `Pa_OpenStream` fails -> reason carries PortAudio's text and survives destruction.

## Commands (EXIT codes copied from this session)
| Step | Command | EXIT |
|---|---|---|
| RED build (target appears after automatic regeneration triggered by building an existing test) | `cmake --build build --target AudioPortAudioInputPathTest -j4 > logs/build-1-red.log` | 0 |
| RED run | `cd build/tests && ctest -R '^AudioPortAudioInputPathTest$' --output-on-failure > logs/test-1-red.log` | 8 (3 failed) |
| GREEN build | `cmake --build build --target zene AudioPortAudioInputPathTest -j4 > logs/build-3-green.log` | 0 |
| GREEN run | `ctest -R '^AudioPortAudioInputPathTest$' ... > logs/test-3-green.log` | 0 |
| Family | `ctest -R 'AudioInputPath\|CapturePublisher\|RecordingInputPath\|AudioAlsaCaptureError\|AudioDeviceDiagnostics\|InputMeter' > logs/test-3-family.log` | 0 (6/6 passed) |
| 4b revert | `git diff -- src/core/audio/AudioPortAudio.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b rebuild + run without fix | `cmake --build build --target AudioPortAudioInputPathTest -j4 > logs/build-4-revert.log`; `ctest -R '^AudioPortAudioInputPathTest$' > logs/test-4-revert.log` | build 0, test 8 (FAILED) |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b rebuild + run with fix | `cmake --build build --target zene AudioPortAudioInputPathTest -j4 > logs/build-5-reapply.log`; `ctest ... > logs/test-5-reapply.log` | build 0, test 0 |
| Gates (first run, new test untracked) | `python3 .../feature_check.py <worktree> > logs/gates-1.log` | 0, PASS |
| Gates (after commit) | same, `logs/gates-2.log` | 1: fork-sources and all-sources-reproduce FAIL, the derived `tests/all-sources.txt` lacked the new test |
| Gates (after adding the line to `tests/all-sources.txt`, committed) | same, `logs/gates-3.log` | 0, RESULT: PASS (8 PASS) |

## Self-check
- Fails without the fix, passes with it: `logs/test-4-revert.log` EXIT=8 (fix reverted via `git apply -R logs/fix.patch`, 3 cases failed); `logs/test-5-reapply.log` EXIT=0 after `git apply`. First RED (`test-1-red.log`) was also EXIT=8.
- Deterministic: no clock, sleep or thread. `Pa_*` are replaced by fakes defined in the test executable (`isFormatSupportedResult`, `openStreamResult` are the injected values); the stream is never started, so `processCallback` never runs.
- Cause and siblings: the cause is the missing publish in `AudioPortAudio`; JACK (`AudioJack.cpp:130,344`) and ALSA (`AudioAlsa.cpp:371-533`) are the siblings and already publish. All three `AudioPortAudio` failure returns and the destructor are covered. `AudioSdl` sets `m_supportsCapture` (`AudioSdl.cpp:111`) and does not publish either; I did not change it (a separate backend, outside this finding).
- No collateral damage: no saved format or config key changes; `AudioInputPath::configuredPlan()` is only read (to carry the configured left/right pair, as JACK does). The only observable change is `AudioInputPath::live()` / `recordableChannelCount()` while a PortAudio device is the active backend. Output-only PortAudio setups keep the default 2 and now additionally report an "unavailable" reason.
- Verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE question does not apply.

## Notes
- No new control command; no audio-thread change; the `Pa_*` fakes live only in the test executable.
- Local TSan does not run here; the design has no new shared state (the publisher is already mutex-guarded and is called only outside the PortAudio callback).
- Delegation: Haiku was unavailable. DeepSeek ran two build/test jobs: the first was blocked by the configure guard (no reconfigure needed; building an existing test regenerates the tree); the second built and ran the green test and family. I re-ran every number quoted above myself, and wrote the logs, because DeepSeek reported the log folder as read-only from its shell (it is writable from mine).

## Other findings
- `AudioSdl` sets `m_supportsCapture = true` (`src/core/audio/AudioSdl.cpp:111`) but, by grep of `AudioInputPath::publish`, does not publish its capture state: probably the same defect for SDL.
- `docs/bunny-fixes-2026-10-05/engine/batch-23.md` still says PortAudio is not built in this tree; stale, not touched.
