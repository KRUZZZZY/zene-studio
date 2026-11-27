FIXED

Open item, disclosed up front: the pre-submit check's single remaining FAIL is `gates (feature_check.py)`,
and it is the harness, not this change — `feature_check.py` crashes in this lane while checking out the base
commit into the read-only `gate-baselines/` tree (its own `warm_feature_baselines.py` documents that failure
mode). Every gate row it would print was run on its own: see "Commands and exit codes" and the Self-check.

# Cluster new-p16-11 — Retro-capture bar rounding can overflow signed ticks

Finding (Luna patrol, "BUG 7", historical line `src/core/ControlCommandsMidi.cpp:339`): the default clip length
of `midi.retro_capture_to_clip` rounded the captured window up to whole bars in signed `tick_t`.

## Verdict and evidence

**FIXED** — the rounding runs in 64 bits and the result is capped at `MaxSongLength`.

- `tick_t` is `std::int32_t`: `include/LmmsTypes.h:35` (`using tick_t = std::int32_t;`).
- The old expression (HEAD `23cd3568d9`, `src/core/ControlCommandsMidi.cpp:328-340`) was
  `return std::max<tick_t>(bar, ((span + bar - 1) / bar) * bar);` with
  `const tick_t span = std::max<tick_t>(0, windowEnd - windowStart);`. For `span > INT32_MAX - bar + 1`,
  `span + bar - 1` overflows signed `tick_t` (undefined in C++; wraps on this build), the division and the
  multiplication stay negative and the one-bar minimum wins: a window of ~2.1 billion ticks became a
  **one-bar** clip, dropping every tick in it.
- The stamped tick is not a song position and nothing bounds it to `MaxSongLength`:
  the ALSA sequencer records its own queue tick (`ev->time.tick`, `src/core/midi/MidiAlsaSeq.cpp:1001-1005`)
  and the raw clients record the transport tick `Song::process` publishes
  (`src/core/MidiClient.cpp:320-323` → `src/core/Song.cpp:521` → `RetroMidiCapture::publishedTick()`).
  The ring keeps the most recent events across a transport jump (`include/RetroMidiCapture.h:74-80`), so one
  window can hold a tick near 0 and a tick near `INT32_MAX` — the case the tests drive.
- Measured this session with the fix reverted: the same window produced `length` **192** (one 192-tick bar)
  for `midi.retro_capture_to_clip` (`test-4b-unfixed-1.log`, `test-red-1.log`).
- The sibling path over the SAME window, `session.capture_to_slot`, computed
  `(span / bar + 1) * bar` in `tick_t` (`src/core/ControlCommandsSessionCapture.cpp:133` at HEAD) and with
  the fix reverted produced a **negative** clip length **-2147483584** (`test-4b-unfixed-1.log`,
  `test-red-2.log`). It is fixed in this change so the two paths into the retro window stay consistent.

Why `MaxSongLength` is the cap (not `INT32_MAX`):

- The command's own reply schema declares the field: `length` = `integerProperty(0, MaxSongLength)`
  (`src/core/ControlCommandsMidi.cpp:415-428`), and replies ARE held to it in-process (tests run with
  `ZENE_CONTROL_CHECK_RESULTS=1`, `tests/CMakeLists.txt:2542-2550`, `include/ControlResultCheck.h:10-12,59-62`);
  a length above it turns a successful capture into a typed "broke its own resultSchema" failure.
- The same command's `length` ARGUMENT is `integerProperty(1, MaxSongLength)`
  (`src/core/ControlCommandsMidi.cpp:413`), and `clip.add` / `clip.resize` cap a clip length at the same
  number (`src/core/ControlCommandsClip.cpp:96,248`). A default length the explicit path cannot express was
  the inconsistency; the computed default now obeys the same bound.
- `MaxSongLength = 9999 * DefaultTicksPerBar` = 9999 × 192 = 1919808 (`include/Song.h:81`,
  `include/TimePos.h:38`).

## Changes

| File | What |
| --- | --- |
| `src/core/ControlCommandsMidi.cpp:324-351` | `clipLengthFor`: `bar`, `span` and the rounding in `std::int64_t`; result capped with `std::min<std::int64_t>(rounded, MaxSongLength)`. The explicit `length` argument path is unchanged. `#include <cstdint>` added. |
| `src/core/ControlCommandsSessionCapture.cpp:131-141` | the window-derived default pattern length in `std::int64_t`, capped at `MaxSongLength`. The explicit `bars` path (`bars * bar`) is unchanged. `#include <cstdint>` added. |

Behaviour outside the overflow region is unchanged: for every span whose rounded length was already
≤ `MaxSongLength` the 64-bit result equals the 32-bit one bit for bit (the existing
`theDefaultLengthIsTheWindowRoundedUpToWholeBars` cases at 1, 1 and 2 bars still pass), and the
caller-supplied `length` / `bars` paths are untouched. No serialization, project loading, undo shape or
control command changed (`cmd.handler`, `cmd.mutating`, the Track checkpoint / `addUndoStep` are as they were).

## Regression tests

- `tests/src/core/RetroMidiCaptureCommandsTest.cpp:735-798`, slot
  `aWindowStampedPastTheTimelineClampsItsLengthInsteadOfWrapping`: fills a real ring, stamps controller events
  at 0 and at `INT32_MAX - 16` through the real producer `RetroMidiCapture::capture(event, tick)`, pins the
  capture edge with `RetroMidiCapture::publishTick(0)` (restored afterwards) and invokes the real command.
  Asserts `length == MaxSongLength` in the reply and on the created clip.
- `tests/src/core/RecordingPassTest.cpp:352-380`, slot
  `aWindowStampedPastTheTimelineClampsItsPatternLength`: the same window through `session.capture_to_slot`;
  asserts the reply's `length == MaxSongLength`.
- Deterministic: injected ticks, an injected capture edge, no sleeps, no wall-clock timing, no threads.
  Controller events are used so the note writer reports no note past the timeline — a note at the far tick
  would make the reply's own `window_end` exceed its schema and hide the length under a schema refusal
  (see Other findings).

## Commands and exit codes

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-11.r1/logs`; every command ran in
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-11` (tests from `build/tests`).

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `cmake --build build --target RetroMidiCaptureCommandsTest RecordingPassTest -j4 > LOGS/build-red-1.log 2>&1` | 0 |
| RED midi test | `cd build/tests && ctest -R '^RetroMidiCaptureCommandsTest$' --output-on-failure > LOGS/test-red-1.log 2>&1` | 8 (FAIL: `length` 192, expected 1919808) |
| RED session test | `cd build/tests && ctest -R '^RecordingPassTest$' --output-on-failure > LOGS/test-red-2.log 2>&1` | 8 (FAIL: `length` -2147483584) |
| GREEN build | `cmake --build build --target zene RetroMidiCaptureCommandsTest RecordingPassTest -j4 > LOGS/build-green-1.log 2>&1` | 0 |
| GREEN tests | `cd build/tests && ctest -R '^(RetroMidiCaptureCommandsTest\|RecordingPassTest)$' --output-on-failure > LOGS/test-green-1.log 2>&1` | 0 |
| family build | `cmake --build build --target RetroTakeDefaultPathTest MidiRetroCaptureTest RetroAudioCaptureTest RetroMidiRingTest SessionCommandArgsTest SessionCheckpointTest SessionModelTest -j4 > LOGS/build-green-2.log 2>&1` | 0 |
| family tests | `cd build/tests && ctest -R '^(RetroTakeDefaultPathTest\|MidiRetroCaptureTest\|RetroMidiCaptureCommandsTest\|RetroAudioCaptureTest\|RetroMidiRingTest\|RecordingPassTest\|SessionCommandArgsTest\|SessionCheckpointTest\|SessionModelTest)$' --output-on-failure > LOGS/test-green-3.log 2>&1` | 0 (9/9 passed) |
| 4b save fix | `git diff -- src/core/ControlCommandsMidi.cpp src/core/ControlCommandsSessionCapture.cpp > LOGS/fix.patch` | 0 |
| 4b reverse | `git apply -R LOGS/fix.patch` | 0 |
| 4b unfixed build | `cmake --build build --target zene RetroMidiCaptureCommandsTest RecordingPassTest -j4 > LOGS/build-4b-unfixed-1.log 2>&1` | 0 |
| 4b unfixed tests | `cd build/tests && ctest -R '^(RetroMidiCaptureCommandsTest\|RecordingPassTest)$' --output-on-failure > LOGS/test-4b-unfixed-1.log 2>&1` | 8 (both new tests fail: 192 / -2147483584) |
| 4b re-apply | `git apply LOGS/fix.patch` | 0 |
| 4b fixed build | `cmake --build build --target zene RetroMidiCaptureCommandsTest RecordingPassTest -j4 > LOGS/build-4b-fixed-1.log 2>&1` | 0 |
| 4b fixed tests | `cd build/tests && ctest -R '^(RetroMidiCaptureCommandsTest\|RecordingPassTest)$' --output-on-failure > LOGS/test-4b-fixed-1.log 2>&1` | 0 |
| gates (aggregate) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1` | 1 — the harness crashes before printing its table (see Self-check); rerun `LOGS/gates-2.log`, same EXIT 1 |
| gate: fork-sources | `bash tests/fork-sources-gate.sh > LOGS/gate-fork-sources.log 2>&1` | 0 |
| gate: all-sources-reproduce | `bash tests/all-sources-reproduce.sh > LOGS/gate-all-sources-reproduce.log 2>&1` | 0 |
| gate: no-upstream-regression | `bash tests/no-upstream-regression-gate.sh > LOGS/gate-no-upstream-regression.log 2>&1` | 0 |
| gate: check-namespace | `tests/scripted/check-namespace > LOGS/gate-check-namespace.log 2>&1` | 0 |
| gate: no-tautology | `bash tests/no-tautology-gate.sh > LOGS/gate-no-tautology.log 2>&1` | 0 |
| gate: doc-figures | `python3 tests/doc-figures-gate.py > LOGS/gate-doc-figures.log 2>&1` | 0 |
| gate: complexity | `bash tests/complexity-gate.sh --check > LOGS/gate-complexity.log 2>&1` | 2 — `complexity-gate: lizard is not installed — run: pip install lizard` (tool missing in the lane; no function added or branched by this change) |
| gate: file-length | `bash tests/file-length-gate.sh --check > LOGS/gate-file-length.log 2>&1` | 0 (`PASS (check mode: no regressions)`, no file of this change listed) |

Per-gate exit codes are also in `LOGS/gates-summary.txt`.

## Self-check

- **The regression tests FAIL with the product change reverted and PASS with it.**
  Reverted: `LOGS/test-4b-unfixed-1.log`, ctest EXIT 8 — `RetroMidiCaptureCommandsTest::aWindowStampedPastTheTimelineClampsItsLengthInsteadOfWrapping`
  got 192, `RecordingPassTest::aWindowStampedPastTheTimelineClampsItsPatternLength` got -2147483584.
  Restored: `LOGS/test-4b-fixed-1.log`, ctest EXIT 0. Same pair before the fix ever landed:
  `test-red-1.log` / `test-red-2.log` (EXIT 8) versus `test-green-1.log` (EXIT 0).
- **Deterministic**: the seam is the public producer `RetroMidiCapture::capture(const MidiEvent&, tick_t)`
  called with fixed ticks (0 and `INT32_MAX - 16`, `2147483631`), plus `RetroMidiCapture::publishTick(0)` to
  pin the capture edge, restored at the end. No wall-clock time, sleeps, threads or races.
- **Cause-level and complete; callers and siblings checked**:
  - `clipLengthFor` has ONE caller, `src/core/ControlCommandsMidi.cpp:458` (`midi.retro_capture_to_clip`);
    it was updated in place, no signature change, no other caller exists (fff: `clipLengthFor` appears in
    that file only).
  - The other path into the same retro window is `readRetroWindow` → `session.capture_to_slot`
    (`src/core/ControlCommandsSessionCapture.cpp:128-141`): same rounding, same overflow, fixed here.
  - `midi.retro_capture_status` computes a tick span but no bar rounding (`src/core/ControlCommandsMidi.cpp:252`),
    and `midi.retro_capture_arm` has no arithmetic — both unaffected.
  - The wider type the value flows into: `clip->changeLength(TimePos(length))` stores a `tick_t`
    (`src/core/Clip.cpp:307-314`), so a capped `tick_t` is what `TimePos` is given; `MaxSongLength` is the
    bound every other clip-length path uses (`src/core/ControlCommandsClip.cpp:96,248`).
- **No collateral damage**: no project-loading, save or serialization code touched; the caller-supplied
  `length` (`argsSchema` 1..MaxSongLength) and `bars` (1..64) paths are byte-identical; the clamp only
  replaces values that were wrapped (MIDI path) or negative (session path) or above the command's own
  published reply bound. `SessionCheckpointTest`, `SessionModelTest`, `RecordingPassTest`,
  `RetroAudioCaptureTest`, `RetroMidiRingTest`, `MidiRetroCaptureTest`, `RetroTakeDefaultPathTest`,
  `SessionCommandArgsTest` all pass (`test-green-3.log`, 9/9).
- **Realtime / undo / commands**: both edits are inside control-command handlers, which run on the UI thread
  (`ControlRegistry::dispatch` → `runOnUiThread`, `src/core/ControlRegistry.cpp:227,274`; declared in
  `include/ControlRegistry.h:168`). No audio
  thread, `process`/`render`/play-handle code touched; nothing added allocates, locks, waits, logs or emits a
  signal. Undo shape unchanged: the MIDI path keeps its single Track journal checkpoint + `__transaction`
  (`clip.delete`), the session path its single `addUndoStep`. No control command added, removed or renamed,
  so the `commands_snapshot.json` canary is untouched.
- **Sibling commands in the command files you changed, one by one** (the pre-submit list):
  - `midi.retro_capture_to_clip` — the fixed command (`clipLengthFor`, `src/core/ControlCommandsMidi.cpp:336-351`).
  - `midi.retro_capture_arm` — sets/reads the arm flag and writes the config key; no tick arithmetic at all
    (`src/core/ControlCommandsMidi.cpp:161-210`).
  - `midi.retro_capture_status` — reads the window and reports `ticks_span = newest - oldest` and
    `seconds_span`; it computes NO bar rounding and creates no clip, so the overflow cannot reach it
    (`:252-270`). Its `ticks_span` reply field is `integerProperty(0, MaxSongLength)` while the tick span is
    not clamped — a separate, unclamped reply field, noted under Other findings; not this fix's behaviour.
  - `midi.clients_list`, `midi.device_list`, `midi.learn_toggle`, `midi.reconnect_arm`,
    `midi.reconnect_set`, `midi.reconnect_status` are registered in files this change does not touch
    (`midi.device_list` and `midi.learn_toggle`: `src/core/ControlCommandsSettings.cpp:394,435`;
    `midi.clients_list` and `midi.reconnect_status`: `src/core/ControlCommandsMidiReconnect.cpp:193`;
    `midi.reconnect_arm`, `midi.reconnect_set`: `src/core/ControlCommandsMidiReconnectEdit.cpp:60`). None of
    them takes a tick window or a length, none calls `clipLengthFor`, and none reads the retro ring, so no
    overflow can reach them. `midi.retro_capture_arm` is `src/core/ControlCommandsMidi.cpp:161-210`.
  - `session.capture_to_slot` — the second fixed path (`src/core/ControlCommandsSessionCapture.cpp:131-141`).
  - `session.record_slot*` (audio) records FORWARD from the launch grid and has no retro window
    (`src/core/ControlCommandsSessionAudioRecord.cpp`); `session.set_grid`, `session.bind*`, `session.launch*`,
    `session.stop*`, `session.follow*` take no window length. Unaffected; `SessionCommandArgsTest`,
    `SessionCheckpointTest`, `SessionModelTest` pass.
  Both rounded lengths now use 64-bit arithmetic capped at `MaxSongLength`.
- **The completion check has one FAIL, and it is the aggregate gate script, not a code result**:
  `submit_check.py` → `FAIL gates (feature_check.py)` (`LOGS/submit-check-1.log`). `feature_check.py` itself
  cannot run in this lane and crashes before printing its table (next bullet); every row it would evaluate
  was run on its own and passes by its own criterion — six simple gates and file-length exit 0, and the
  complexity gate's tool is absent while this change adds no function and no branch. Nothing in the code can
  change that outcome from inside the lane.
- **Gates (aggregate script)**: `feature_check.py` exits 1 in this lane before it prints its table:
  ```
  bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2'
  is not allowed in a Bunny lane ... exit status 97
  ```
  (`LOGS/gates-1.log`, `LOGS/gates-2.log`). The cause is documented in the harness's own
  `warm_feature_baselines.py` docstring: inside a lane jail `gate-baselines/` is read-only and the bunny git
  guard refuses the base checkout, so an uncached base makes `feature_check.py` exit 1
  ("105 of 733 reviews by 2026-11-25"); the cache for base `23cd3568d9` does not exist and
  `gate-baselines/` is mounted read-only (`touch` → "Read-only file system"). Every row the script would
  evaluate was run on its own instead (`gates-summary.txt` and the `gate-*.log` files): the six simple gates
  and file-length exit 0; complexity cannot run because `lizard` is not installed in the lane. This change
  adds no function and no conditional (the only added lines are local `std::int64_t` variables and
  `std::min`/`std::max` calls inside two existing functions), so no complexity row can be new for these
  files, and `file-length` reports no regression at all.
## Other findings

- `midi.retro_capture_to_clip` reports `window_start` / `window_end` from the writer
  (`src/core/ControlCommandsMidi.cpp:384-385`) with the same `integerProperty(0, MaxSongLength)` bound
  (`:426-427`), but the writer takes the last NOTE event's tick verbatim
  (`src/core/RetroMidiClipWriter.cpp:71-77`). A window whose last note sits past `MaxSongLength` therefore
  breaks the command's own reply schema and is turned into a typed failure by the result check. Not fixed
  here (different field, and the honest answer may be a different bound, not a clamp).
- The same handler clamps the clip position only at zero (`src/core/ControlCommandsMidi.cpp:455-456`), so a
  window stamped past the timeline can create a clip at a position `clip.add` / `clip.move` would refuse.
  Left as it is: changing the position would drop the captured notes from where they were played.
- `tests/src/core/RecordingPassTest.cpp` is listed in both `tests/fork-sources.txt:2974` and
  `tests/all-sources.txt:3230`; both gates pass, so this is only a registration oddity to tidy separately.
