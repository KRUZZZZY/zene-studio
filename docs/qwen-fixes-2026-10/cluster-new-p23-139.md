FIXED

# cluster new-p23-139 - Zyn scheduled MIDI events survive an oversized render period

Verdict: **REAL**, fixed at the cause, with a regression test that fails without the fix
(EXIT=8) and passes with it (EXIT=0).

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-139`,
branch `bugs/qwen-new-p23-139`, cut from the train commit `3436a808b65a59d362b15837adc1308ea67bf675`
(`050/m0-train-53`).

## Evidence: the defect

`plugins/ZynAddSubFx/LocalZynAddSubFx.cpp:327-337` (the guard, before this change):

```cpp
if (out.frames() > static_cast<f_cnt_t>(m_transportSize))
{
        assert(out.frames() <= static_cast<f_cnt_t>(m_transportSize));
        std::fill_n(out.bufferPtr<0>(), out.frames(), 0.f);
        std::fill_n(out.bufferPtr<1>(), out.frames(), 0.f);
        return;
}
```

The events that wait for their frame in the period are appended by
`LocalZynAddSubFx::processMidiEvent()` (`LocalZynAddSubFx.cpp:236-258`, `m_scheduled[m_scheduledCount++] = scheduled;`
at line 250) and consumed only by the normal render path, which ends with `m_scheduledCount = 0;`
(line 362 in the fixed file, line 358 before it). The oversized-period branch returns **before** that
reset, so `m_scheduledCount` stayed greater than zero across the call: every event queued for the period
that was never rendered was applied at its (clamped) frame in the next rendered period, out of its period
and after newer events that were queued behind it.

Both paths into the render are covered by the same function: `ZynAddSubFxInstrument::processImpl()` for the
in-process synth (`plugins/ZynAddSubFx/ZynAddSubFx.cpp:371`, `m_localPlugin->process(out)`) and the client
process (`plugins/ZynAddSubFx/RemoteZynAddSubFx.cpp:152`, `LocalZynAddSubFx::process(...)`). The fix therefore
reaches the local and the remote hosting mode alike.

`m_transportSize` is declared at `plugins/ZynAddSubFx/LocalZynAddSubFx.h:114` and set by
`LocalZynAddSubFx::setBufferSize()` (`LocalZynAddSubFx.cpp:123`) from
`Engine::audioEngine()->framesPerPeriod()` (`ZynAddSubFx.cpp:661`), so in a normal run the guard never fires;
it fires only when a caller renders a period longer than the announced transport block (the case the guard
was added for: a write past the caller's planes if the synth rendered it).

## The fix

`plugins/ZynAddSubFx/LocalZynAddSubFx.cpp:330-336`:

```cpp
        // This period is not rendered, so the events that were scheduled for it go with it:
        // applied later they would take effect at frames that belong to another period. The
        // array itself needs no clearing - m_scheduledCount alone decides what is applied.
        m_scheduledCount = 0;
```

Why dropping, not deferring: the guard renders **silence** for that period, so the events have no frame that
belongs to it any more. Applying them later is exactly the defect (an event fires in a period it was not
scheduled for, and later events that were queued behind it are reordered against it). The array needs no
zeroing because only `m_scheduledCount` decides what the render loop applies (`LocalZynAddSubFx.cpp:350`);
the next `processMidiEvent()` overwrites from index 0.

Realtime: the added line is one store of an existing `std::size_t` member on the path that already ran the
guard - no allocation, no lock, no wait, no I/O, no logging, no signal. No control command and no undo step
are involved.

## The regression test

`tests/src/plugins/ZynAddSubFxInstrumentTest.cpp:378-399`,
`ZynAddSubFxInstrumentTest::anOversizedPeriodDropsItsScheduledEvents()`:

- `const auto reference = renderPeriod(instrument, frames);` - one period of the instrument with nothing
  scheduled (`frames = Engine::audioEngine()->framesPerPeriod()`).
- `handleMidiEvent(MidiEvent{MidiNoteOn, 0, 60, 100}, TimePos(), 128)` - a note queued for frame 128 of the
  next period (injected offset, no timing).
- `renderPeriod(instrument, 2 * frames)` - twice the transport size, which makes the guard fire. The case
  requires this render to be all zeros (`isSilent`), so it also proves the guard was the path taken: if the
  period had been rendered normally the note would sound.
- `renderPeriod(instrument, frames)` - must equal the reference frame for frame (`sameSamples`, 1e-9 per
  sample); without the fix this period starts with the note that was due in the period that never played.

Determinism: no wall clock, no sleep, no thread, no race. The offset (128) and the period sizes (`frames`,
`2 * frames`) are injected; the audio device is stopped in `initTestCase()`, so the only renderer is the
test's own `processImpl()` call.

## Test matrix

| path | how it is covered | result |
|---|---|---|
| normal path (period == transport size) | `theScheduledFrameDecidesWhereTheNoteStarts`, `theScheduledFrameOnABlockBoundaryStartsInThatBlock` - unchanged and passing | PASS |
| failure path (period > transport size) | `anOversizedPeriodDropsItsScheduledEvents` - new | PASS with fix, FAIL without |
| exhaustion (full handoff queue, full scheduled list) | `aRefusedNoteOffIsCountedAndTheKeyIsNotStuckAfterwards`, `theEighteenthSameChannelRecoveryCutStaysAfterItsQueuedNote` - unchanged and passing; the full-list fallback in `processMidiEvent()` (apply at once) is untouched | PASS |
| reconfiguration (buffer size changes) | `ZynNoteOffTest` (`setBufferSize()` keeps the last valid size) - passing | PASS |
| audio thread | added line is a scalar store on an existing audio-thread path; no allocation/lock/wait/log | n/a |
| platforms | plain C++20 (`std::size_t` assignment); no Qt, no platform API, nothing Windows/Qt5-specific | n/a |

## Commands and exit codes (copied from the logs in the run folder)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-139.r1/logs/`.

| step | command | log | exit |
|---|---|---|---|
| RED build | `cmake --build build --target ZynAddSubFxInstrumentTest -j4` | `build-1-red.log` | `EXIT=0` |
| RED test | `cd build/tests && ctest -R ZynAddSubFxInstrumentTest --output-on-failure` | `test-1-red.log` | `EXIT=8` |
| GREEN build | `cmake --build build --target ZynAddSubFxInstrumentTest -j4` | `build-2-green.log` | `EXIT=0` |
| GREEN test | `cd build/tests && ctest -R ZynAddSubFxInstrumentTest --output-on-failure` | `test-2-green.log` | `EXIT=0` |
| 4b patch | `git diff -- plugins/ZynAddSubFx/LocalZynAddSubFx.cpp > logs/fix.patch` | `fix.patch` (15 lines) | `DIFF_EXIT=0` |
| 4b revert | `git apply -R logs/fix.patch` | - | `REVERT_EXIT=0` |
| 4b rebuild | `cmake --build build --target ZynAddSubFxInstrumentTest -j4` | `build-3-reverted.log` | `EXIT=0` |
| 4b test | `cd build/tests && ctest -R ZynAddSubFxInstrumentTest --output-on-failure` | `test-3-reverted.log` | `CTEST_EXIT=8` |
| 4b restore | `git apply logs/fix.patch` | - | `APPLY_EXIT=0` |
| 4b rebuild | `cmake --build build --target ZynAddSubFxInstrumentTest -j4` | `build-4-reapplied.log` | `EXIT=0` |
| 4b test | `cd build/tests && ctest -R ZynAddSubFxInstrumentTest --output-on-failure` | `test-4-reapplied.log` | `CTEST_EXIT=0` |
| product build | `cmake --build build --target zene zynaddsubfx -j4` | `build-5-zene.log` | `EXIT=0` |
| family build | `cmake --build build --target ZynNoteOffTest ZynSeparateProcessTest ZynAddSubFxInstrumentTest -j4` | `build-6-zyn-family.log` | `EXIT=0` |
| family test | `cd build/tests && ctest -R Zyn --output-on-failure` | `test-6-zyn-family.log` | `EXIT=0` (3/3 passed) |
| gate | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | `EXIT=0` |
| submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-139` | `gate-2-submit.log` | see Self-check |

RED failure text (`test-1-red.log` and `test-3-reverted.log`, identical):

```
FAIL!  : ZynAddSubFxInstrumentTest::anOversizedPeriodDropsItsScheduledEvents() 'sameSamples(reference, after, 0, frames)' returned FALSE. (a note scheduled for the oversized period was applied in the next period)
   Loc: [../../tests/src/plugins/ZynAddSubFxInstrumentTest.cpp(397)]
Totals: 13 passed, 1 failed, 0 skipped, 0 blacklisted
```

GREEN (`test-4-reapplied.log`): `100% tests passed out of 1`.

One recorded environment step that is not a regression: the first `ctest -R Zyn` run (`test-5-zyn-family.log`,
EXIT=8) reported `Could not find executable .../build/tests/ZynSeparateProcessTest`, because that test binary
had not been built in this build tree yet. It was built (`build-6-zyn-family.log`, `EXIT=0`) and the rerun
(`test-6-zyn-family.log`) passes 3/3.

Gate table (`gate-1.log`):

```
feature-check kads-new-p23-139 (base 3436a808b, 3 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Registration

- `plugins/ZynAddSubFx/LocalZynAddSubFx.cpp` is inherited code: one line added to
  `tests/upstream-modifications.txt` with the reason for this divergence (the file already had entries; this
  records this change too). The file ends with a newline.
- `tests/src/plugins/ZynAddSubFxInstrumentTest.cpp` is fork-NEW and already in `tests/fork-sources.txt`; the
  case was added to that file, so no new test file and no `tests/CMakeLists.txt` edit were needed.
- No header changed, so no additional targets had to be rebuilt for a declaration change; `zene` and
  `zynaddsubfx` were rebuilt and relinked anyway (`build-5-zene.log`, EXIT=0).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   RED without the fix: `test-1-red.log` `EXIT=8` (before the fix) and `test-3-reverted.log`
   `CTEST_EXIT=8` (after `git apply -R fix.patch`, `REVERT_EXIT=0`); both fail at
   `ZynAddSubFxInstrumentTest.cpp(397)` with the same message. GREEN with the fix: `test-2-green.log`
   `EXIT=0` and `test-4-reapplied.log` `CTEST_EXIT=0` (after `git apply fix.patch`, `APPLY_EXIT=0`). The
   patch contains only `plugins/ZynAddSubFx/LocalZynAddSubFx.cpp`; the test file was never reverted.
2. **The test is deterministic.** No wall clock, no sleep, no thread, no race and no audio device: the offset
   is an injected `128`, the period sizes are `frames` and `2 * frames` from `framesPerPeriod()`, and the
   engine's audio device is stopped in `initTestCase()`. The test drives `processImpl()` directly and compares
   rendered buffers (`sameSamples`, 1e-9); the silence check on the oversized period (`isSilent`) is exact
   because the guard writes `0.f`.
3. **The fix is at the cause and complete; callers and siblings checked.** The single consumer of
   `m_scheduledCount` is the render loop in `LocalZynAddSubFx::process()` (`LocalZynAddSubFx.cpp:350`), and the
   single producer is `processMidiEvent()` (`LocalZynAddSubFx.cpp:250`). The two callers of `process()` -
   `ZynAddSubFxInstrument::processImpl()` (`ZynAddSubFx.cpp:371`) and `RemoteZynAddSubFx::process()`
   (`RemoteZynAddSubFx.cpp:152`) - both go through the guarded function, so both get the reset. The other
   early return in the file, `renderFrames()` (`LocalZynAddSubFx.cpp:379-386`, `frames <= 0` at line 382), is
   *after* the scheduled-list loop and its reset, so it keeps its behaviour. `setBufferSize()`
   (`LocalZynAddSubFx.cpp:123-127`, cluster new-p23-141) still refuses non-positive sizes, so the guard cannot
   be driven by a stored invalid transport size.
4. **No collateral damage.** No signature, no serialized state, no XML, no command, no undo changed; the only
   behaviour that differs is the one in the finding: an oversized period now also discards the events that
   were scheduled for it, instead of applying them in a later period. Nothing rejects a caller that renders a
   normal period, and `old projects load as before` because no persisted field was touched. `ZynNoteOffTest`
   (buffer-size reconfiguration) and `ZynSeparateProcessTest` (the client process) both still pass
   (`test-6-zyn-family.log`, 3/3).
5. **Verdict evidence (not ALREADY-FIXED, not FALSE-POSITIVE).** REAL: the pre-fix source at
   `plugins/ZynAddSubFx/LocalZynAddSubFx.cpp:327-337` returned without resetting `m_scheduledCount`, and the
   RED run above shows the effect on the rendered audio.

Extra diagnostics from the send-back note:

- Checkpoint 1 (run alone, drop new-p23-140): this run is `new-p23-139` alone; no companion finding was
  touched. `new-p23-140`'s boundary case is untouched: `theScheduledFrameOnABlockBoundaryStartsInThatBlock`
  and the `--split` behaviour in `process()` are unchanged and pass.
- Checkpoint 2 (worktree from the current train, precondition): the worktree is on
  `bugs/qwen-new-p23-139` cut from `3436a808b6` (`050/m0-train-53`); `m_transportSize` exists at
  `plugins/ZynAddSubFx/LocalZynAddSubFx.h:114` and is read by the guard at `LocalZynAddSubFx.cpp:327`. No
  stale `zene-ui` HEAD and no `companions[].worktree` metadata was used.
- Checkpoint 3 (exact edit): `m_scheduledCount = 0;` with its comment above the silence fill in `process()`,
  now `LocalZynAddSubFx.cpp:330-333`. The array is not zeroed.
- Checkpoint 4 (exact test): `renderPeriod(frames)` reference, `handleMidiEvent` NoteOn key 60 vel 100 at
  offset 128, `renderPeriod(2 * frames)` all zeros, next `renderPeriod(frames)` equal to the reference -
  `ZynAddSubFxInstrumentTest.cpp:378-399`.
- Checkpoint 6 (model pin / exclude list): the pin is already in place - `BUG-PREFER.json` `models` is
  `["opencode-go/deepseek-v4.1-flash"]` (read this session). `prefer-models.txt` and `exclude-models.txt` are
  per-run files the dispatcher writes from the item (`qwenfix.py:1621` reads
  `run_dir / "exclude-models.txt"`, `qwenfix.py:1759-1760` writes `prefer-models.txt` from
  `item["prefer_models"]`); this run folder has neither, and `crouton-alpha-free` appears in none of the
  dispatcher config files checked (`lanes.json`, `AUTOSCALE.json`, `BUG-RANK.json`). Those are shared
  dispatch state owned by the queue, not repo files, so they were not edited from a bug lane. This round did
  change files (3), so the zero-changed-file re-dispatch rule did not apply.
- Note on the send-back text: it asked for the verdict line in
  `docs/qwen-fixes-2026-10/cluster-new-p14-149.md`; the completion check (`submit_check.py`,
  `REPORT_DIR + f"cluster-{unit}.md"`) and the procedure require `cluster-new-p23-139.md`, which is this file.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-139`
(`gate-2-submit.log`, `EXIT=0`), after the commit `442a3b58a9`:

```
PRE-SUBMIT CHECK for new-p23-139
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-139.md
  PASS  tests added or changed - tests/src/plugins/ZynAddSubFxInstrumentTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

The five ASK items above are answered, with their exit codes, in the `## Self-check` section.

The proof manifest is at
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-139.r1/logs/proof.json`. The documented
`schemas/proof.json` is not present on this box (the config directory holds only `state/runs`), so the field
names from the brief's example are used as given: `unit`, `worktree`, `commit`, `claim`, `artifacts` with
`kind`, `test_file`, `test`, `red_command`, `red_exit`, `green_command`, `green_exit`.

## Other findings

- The send-back note's checkpoint 6 refers to dispatcher state outside the worktree (per-run
  `prefer-models.txt` / `exclude-models.txt`, `BUG-PREFER.json`); the pin is already
  `opencode-go/deepseek-v4.1-flash` and no exclude file exists for this run. Changing the shared queue config
  from a bug lane was left to the queue owner.
- The brief's report path (`cluster-new-p14-149.md`) does not match the completion check
  (`cluster-new-p23-139.md`); the check's name was used.
