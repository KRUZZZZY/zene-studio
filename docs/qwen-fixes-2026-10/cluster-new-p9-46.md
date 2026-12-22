FIXED

# Cluster new-p9-46 — MIDI capture span arithmetic can overflow signed ticks

Finding (Luna patrol, "BUG 14", historical `src/core/ControlCommandsMidi.cpp:251`):
`tick_t` is signed 32-bit, so `newest - oldest` can overflow for events near
opposite tick limits, and the rounding arithmetic in `clipLengthFor` can
overflow for a large positive span; suggested fix is wider arithmetic plus a
range-check before converting back to `tick_t`.

## Verdict and evidence

**FIXED** — with one half already fixed on this branch, verified below.

- `tick_t` is `std::int32_t`: `include/LmmsTypes.h:35`.
- Status span (the remaining half): the old line was
  `const tick_t span = snapshot.events.empty() ? 0 : newest - oldest;`
  in `midi.retro_capture_status`. Measured with that code: a window holding
  `INT32_MIN` and `INT32_MAX` produced `ticks_span` **-1** and the checked
  reply broke its own schema (`result.ticks_span: -1 is below the minimum 0`,
  `test-1.log` / `test-4.log`); in an unchecked run the same wrapped span
  feeds `seconds_span` negative (`TimePos::ticksToMilliseconds(span, tempo)`,
  `include/TimePos.h:155-157`).
- The stamped tick is not bounded to a song position: the ALSA sequencer
  records its own queue tick and raw clients record the transport tick, and
  the ring retains the most recent events across a transport jump (the same
  evidence as cluster new-p16-11, `docs/qwen-fixes-2026-10/cluster-new-p16-11.md:24-29`;
  producer entry `RetroMidiCapture::capture(event, tick)`,
  `src/core/RetroMidiCapture.cpp:110-130`). So one retained window can hold
  both extremes, which is exactly what the regression test drives.
- `clipLengthFor` rounding (the other half) is **already 64-bit on this
  branch**: `src/core/ControlCommandsMidi.cpp:346-361` computes `bar`,
  `span` and `rounded` in `std::int64_t` and caps at `MaxSongLength`. The
  pre-existing slot `aWindowStampedPastTheTimelineClampsItsLengthInsteadOfWrapping`
  (`tests/src/core/RetroMidiCaptureCommandsTest.cpp:753-798` in the base file)
  passes before and after this change (it is in the 20 passed in the RED run,
  `test-1.log`), so no second change was made there.
- The span's declared contract: `ticks_span` is
  `integerProperty(0, MaxSongLength)` (`src/core/ControlCommandsMidi.cpp:237`);
  `MaxSongLength = 9999 * DefaultTicksPerBar` = 1,919,808 (`include/Song.h:81`).
  Replies are held to that schema when `ZENE_CONTROL_CHECK_RESULTS` is set
  (`include/ControlResultCheck.h:58-62`, tests run with it on), so an
  uncapped span above it turns a successful status into a typed failure —
  the same reason `clipLengthFor` caps at `MaxSongLength`.

## Fix

`src/core/ControlCommandsMidi.cpp:252-262,287-289` (status handler only):

- `span64` = `max<int64>(0, (int64)newest - oldest)` — the subtraction can
  reach 4,294,967,295, which fits `int64` and never overflows.
- `ticks_span` = that value capped at `MaxSongLength` before converting to
  `tick_t`, matching its schema maximum and `clipLengthFor`'s cap.
- `seconds_span` = `TimePos::ticksToMilliseconds((double)span64, tempo)/1000`
  using the existing `double` overload (`include/TimePos.h:160`), so the
  seconds value (unbounded `numberProperty()`, `src/core/ControlCommandsMidi.cpp:238`,
  and what the GUI menu shows, `src/gui/MainWindow.cpp:1751-1754`) stays
  correct for the full span instead of inheriting the tick_t wrap or the cap.

Behaviour outside the overflow/saturation region is unchanged: for every
span ≤ `MaxSongLength`, `span64`, the capped `tick_t` and the seconds value
are identical to the old computation.

## Sibling paths checked (same window, same pattern)

- `clipLengthFor` (above): already 64-bit, capped; its only caller is
  `midi.retro_capture_to_clip` (`src/core/ControlCommandsMidi.cpp:468`).
- `session.capture_to_slot` via `readRetroWindow`
  (`src/core/ControlCommandsMidi.cpp:513-524`): its window-derived length is
  already 64-bit and capped (`src/core/ControlCommandsSessionCapture.cpp:138-141`);
  `RecordingPassTest` passes in the family run.
- `windowBounds` (`src/core/ControlCommandsMidi.cpp:119-128`) itself does
  only min/max, no subtraction; after this change every tick subtraction in
  `ControlCommandsMidi.cpp` is in `int64` (lines 258-262, 356-359).
- `midi.retro_capture_arm` does no tick arithmetic.

## Regression test

`tests/src/core/RetroMidiCaptureCommandsTest.cpp:800-839`, slot
`statusSpanAcrossExtremeTicksDoesNotWrapNegative`: arms the real capture,
fills the ring to capacity with control-change events stamped at
`INT32_MIN` through the real producer `RetroMidiCapture::capture()`, adds
one at `INT32_MAX`, then invokes `midi.retro_capture_status`. Asserts the
reply is `ok`, `ticks_span == MaxSongLength`, and `seconds_span` matches
`TimePos::ticksToMilliseconds(4294967295 ticks, song tempo)/1000` within
0.01 s and is positive. Deterministic: injected ticks and tempo, no
wall-clock, sleeps, threads or races; the ring-fill also covers the
capacity-exhaustion path (drop-oldest leaves both extremes retained).
Normal path is covered by the existing slots (`armDisarmAndStatusThroughTheCommands`,
`captureThenToClipWritesTheWindowIntoOneClip`), which pass unchanged.

Test matrix: normal path (existing slots, pass) — failure/extreme ticks
(new slot, RED then GREEN) — exhaustion (ring filled to capacity in the
new slot) — reconfiguration (arm → status → disarm inside the new slot;
the result is captured before disarming) — audio thread (unchanged: this
is a UI-thread control handler, `ControlRegistry::dispatch` →
`runOnUiThread`; the edit adds only integer/double arithmetic, no
allocation, lock, logging or wait) — platform (existing offscreen Qt test
target, no new dependency).

## Commands and exit codes

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-46.r1/logs`;
builds from the worktree root, tests from `build/tests`.

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `cmake --build build --target RetroMidiCaptureCommandsTest -j4 > logs/build-1.log 2>&1` | 0 |
| RED test | `ctest -R '^RetroMidiCaptureCommandsTest$' --output-on-failure > logs/test-1.log 2>&1` | 8 — `statusSpanAcrossExtremeTicksDoesNotWrapNegative` FAIL: `ticks_span: -1 is below the minimum 0`; 20 passed, 1 failed |
| GREEN build | `cmake --build build --target zene RetroMidiCaptureCommandsTest -j4 > logs/build-2.log 2>&1` | 0 |
| GREEN test | `ctest -R '^RetroMidiCaptureCommandsTest$' --output-on-failure > logs/test-2.log 2>&1` | 0 |
| family build | `cmake --build build --target MidiRetroCaptureTest RetroMidiRingTest RecordingPassTest RetroTakeDefaultPathTest RetroAudioCaptureTest -j4 > logs/build-3.log 2>&1` | 0 |
| family test | `ctest -R '^(RetroMidiCaptureCommandsTest\|MidiRetroCaptureTest\|RetroMidiRingTest\|RecordingPassTest\|RetroTakeDefaultPathTest\|RetroAudioCaptureTest)$' --output-on-failure > logs/test-3.log 2>&1` | 0 (6/6 passed) |
| 4b save fix | `git diff -- src/core/ControlCommandsMidi.cpp > logs/fix.patch` | 0 |
| 4b reverse | `git apply -R logs/fix.patch` | 0 |
| 4b unfixed build | `cmake --build build --target zene RetroMidiCaptureCommandsTest -j4 > logs/build-4.log 2>&1` | 0 |
| 4b unfixed test | `ctest -R '^RetroMidiCaptureCommandsTest$' --output-on-failure > logs/test-4.log 2>&1` | 8 (same single failure: `ticks_span: -1`) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b fixed build | `cmake --build build --target zene RetroMidiCaptureCommandsTest -j4 > logs/build-5.log 2>&1` | 0 |
| 4b fixed test | `ctest -R '^RetroMidiCaptureCommandsTest$' --output-on-failure > logs/test-5.log 2>&1` | 0 |
| snapshot canary | `ctest -R '^ControlCommandsSnapshot$' --output-on-failure > logs/test-6.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 (all rows PASS; see Self-check for the post-report rerun) |

## Self-check

- **Regression test FAILs without the fix and PASSes with it.** RED
  (`test-1.log`) and 4b-unfixed (`test-4.log`): ctest EXIT 8, only the new
  slot fails, `ticks_span: -1 is below the minimum 0`, 20 passed / 1 failed.
  GREEN (`test-2.log`), 4b-fixed (`test-5.log`) and family (`test-3.log`):
  EXIT 0.
- **Deterministic, no timing**: injected `INT32_MIN`/`INT32_MAX` stamps via
  `RetroMidiCapture::capture()`, expected seconds computed from the song's
  tempo by the existing `TimePos` conversion; no sleeps, threads or clocks.
  No skip markers were added.
- **Cause-level and complete**: the subtraction moved to `int64` at its
  single site (`ControlCommandsMidi.cpp:258-262`); `seconds_span` uses the
  full 64-bit span via the existing double overload (line 289). Siblings
  checked above: `clipLengthFor` and the session path were already 64-bit
  (evidence cited); `windowBounds` has no subtraction. No signature changed,
  so no caller rebuild beyond the one file was needed (zene + both test
  targets rebuilt).
- **No collateral damage**: no schema field added/removed/renamed and no
  command added (`ControlCommandsSnapshot` EXIT 0, `test-6.log`); no
  serialization, project loading or undo code touched; for spans ≤
  `MaxSongLength` every reported value is bit-identical to before. The only
  changed outputs are spans that previously overflowed (negative/UB) or
  exceeded the field's own declared maximum.
- **Realtime / undo / commands**: the edit is inside a control-command
  handler on the UI thread; it adds no allocation, lock, wait or log and
  touches no audio/MIDI-thread code (`RetroMidiCapture::capture()` and the
  ring are unchanged). The command stays non-mutating, so no undo entry
  exists or changes. Local TSan does not run on this box (brief); no
  shared state was added — `span64` is a handler-local.
- **Registration**: both changed files were already registered
  (`src/core/ControlCommandsMidi.cpp` in `tests/fork-sources.txt:1853` and
  `tests/upstream-modifications.txt:116`; the test file in
  `tests/fork-sources.txt`/`tests/all-sources.txt`), so no list edit was
  needed; the gates row `fork-sources` / `all-sources-reproduce` PASS.
- **Gates**: `feature_check.py` EXIT 0, every row PASS (`gates-1.log`,
  and again with this report added as the third changed file,
  `gates-2.log`): fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity (no new item), file-length (no new item). The changed files
  are already-over-500-line files on the base, and the gate reports no
  new item for them.
- **Sibling midi commands, one by one** (the completion check's ASK;
  registrations verified by search this session, and none of their files
  is in this change — `git diff --name-only 8e48d6bd35 HEAD` lists only
  the product file, the test file and this report):
  - `midi.retro_capture_status` — the fixed command
    (`src/core/ControlCommandsMidi.cpp:215,252-262,287-289`).
  - `midi.retro_capture_to_clip` — same file (`:402`); its length comes
    from `clipLengthFor`, already 64-bit and capped (`:346-361`, sole
    caller `:468`), and its pre-existing extreme-window slot passes.
    Its writer `window_start`/`window_end` fields are the separate
    Other finding below.
  - `midi.retro_capture_arm` — same file (`:164`); sets the arm flag and
    config key only, no tick arithmetic and no ring read (`:186-208`).
  - `midi.clients_list` (`src/core/ControlCommandsMidiReconnect.cpp:196`),
    `midi.reconnect_status` (same file `:130`),
    `midi.device_list` (`src/core/ControlCommandsSettings.cpp:407`),
    `midi.learn_toggle` (same file `:452`),
    `midi.reconnect_arm` (`src/core/ControlCommandsMidiReconnectEdit.cpp:63`)
    and `midi.reconnect_set` (same file `:209`) are registered in files
    this change does not touch; none takes a tick window or a clip
    length, none calls `clipLengthFor`, and none reads the retro ring,
    so the status-span overflow cannot reach them and none needed a
    matching change.
- **Verdict type**: FIXED, not ALREADY-FIXED or FALSE-POSITIVE, so the
  check's fifth ASK does not apply. The one already-fixed half
  (`clipLengthFor`, `src/core/ControlCommandsMidi.cpp:346-361`) is cited
  with its pre-existing passing slot above; the status-span half was
  reproduced failing (RED) before the fix.
- **Completion check** (`submit_check.py`): first run before committing
  (`submit-check-1.log`, EXIT 1) failed only the commit/clean-tree items
  and listed five ASK items; the first four are answered by the bullets
  above and the fifth by the bullet above it. The post-commit rerun
  (`submit-check-2.log`, EXIT 0) PASSes every row — commits, clean tree,
  report, tests added/changed, gates — and added the sibling-commands
  ASK answered by the bullet above; the rerun after that answer is in
  the run's log folder (`submit-check-3.log`).

## Other findings

- Per-note arithmetic in the clip writer has the same shape and was NOT
  fixed here (outside this finding, and its cap is not defined by any
  resultSchema): `appendNote` computes `offTick - onTick` and
  `onTick - windowStartTick` in `tick_t` (`src/core/RetroMidiClipWriter.cpp:105-106`).
  A single note held across >INT32_MAX ticks would wrap its length.
  Proposed narrow follow-up: compute both in `int64` there and clamp to a
  decided note-length bound, with a regression test driving
  `writeWindowToClip` with on/off at opposite extremes.
- `midi.retro_capture_to_clip` still reports writer `window_start` /
  `window_end` against `integerProperty(0, MaxSongLength)` without a cap
  (already noted by cluster new-p16-11); a note stamped past the timeline
  breaks that reply's own schema in checked runs. Different fields from
  this finding; left for its own fix.
