FIXED

# Cluster new-p17-93 - Mackie Select LEDs never reflect track selection

Verdict: **FIXED**. The finding is REAL: the surface's feedback pass sent the Mute, Solo and Rec LEDs of
every strip and never a Select LED, although Select is decoded and the protocol already encodes its LED.

## Where the bug was, and why it is real

- `src/core/McuSurface.cpp:287-289`: `sendStrip()` ended its LED work with `sendLed(Mute ...)`,
  `sendLed(Solo ...)`, `sendLed(Rec ...)` (lines 286-288 before the include this fix adds at `:40`).
  `sendLed()` (`src/core/McuSurface.cpp:267-273`) had exactly two callers - `sendStrip()` and
  `sendFeedback()`'s global Play/Record pair (`:312-313`) - so no path in the product could ever emit
  note 24+strip, the Select LED's note.
- `src/core/McuSurface.cpp:235`: the Select button is decoded and runs `window.select` with the strip's
  track id, so the button acted and then stayed dark.
- `src/core/McuProtocol.cpp:47-48` maps `Kind::Select` to notes 24..31 and `ledEvent()` (`:124-136`) encodes
  them (velocity 127 lit, 0 dark); `include/McuProtocol.h:43-44` states the contract: "Feedback is the same
  notes (velocity 127 lit, 0 dark)". No document or AGENTS.md fact lists the Select LED as unsupported, so
  the dark LED was a defect, not intended behaviour.
- The cause: the feedback pass had no view of the selection. `window.select`
  (`src/gui/ControlCommandsSelection.cpp:83-103`) and a click on a track header
  (`src/gui/shell/ShellSelection.cpp:169-191`) both write the one selection the Inspector follows,
  `gui::ShellSelection` (`include/ShellSelection.h:51-55`), and nothing on the surface's side read it.

## The fix (smallest change at the cause)

- `src/core/McuSurface.cpp:290-293`: `sendStrip()` now sends
  `sendLed(mcu::Kind::Select, strip, track != nullptr && gui::ShellSelection::instance()->track() == track)`,
  with the include of `ShellSelection.h` at `:40`. It reads the selection the Select button itself writes
  instead of keeping a second copy of it, so the surface LED, the Inspector and an agent's `window.select`
  cannot disagree. A clip selection lights its own track (the same `m_track`); a mixer-channel selection
  (`setChannel`) has no track, so every Select LED goes dark; a strip past the song's tracks has no track and
  never lights.
- `include/McuSurface.h:87-91`: `sendFeedback()` moved from `private` to `public` (access and comment only,
  no behaviour) so the regression drives the pass itself instead of sleeping on the 40 ms timer - the same
  seam `MidiSurfaceInput::drainPending()` already gives the remote-control surfaces.
- Bucket (`m_sentLeds`) is keyed by note, and Select is note 24+strip - distinct from Mute 16, Solo 8 and
  Rec 0 - so no LED can shadow another; `setBank()` already clears the cache and re-sends every strip, which
  is why the LED follows a page move.
- Nothing else changed: no command added or altered (`ControlCommandsSnapshot` untouched), no undo step
  added, no GUI file touched, no persistence. The MIDI-thread path (`processInEvent` -> `mcu::decode` ->
  `MpscQueue`) is untouched; `sendStrip()` runs only from the UI-thread timer, and the new expression is a
  `QPointer` read.

## The regression test

`tests/src/core/McuSurfaceFeedbackTest.cpp` (existing file for the area): helper `settle()` at `:58-66`,
selection reset in `cleanup()` at `:100-102`, and two slots - `theSelectLedFollowsTheSelection` (`:283-298`)
and `theSelectLedFollowsTheTrackAcrossABankMove` (`:304-317`).

| Case | What it drives | What it proves |
|---|---|---|
| normal | selection set to strip 1's track, then to strip 2's | exactly one static state changes per pass (+1, then +2 = old LED dark, new lit), each with the exact `events_out` delta |
| idempotent | same selection, another pass | the LED is sent once and then latched (+0) |
| cleared | `setTrack(nullptr)` | the lit LED is turned off (+1) |
| reconfiguration | `setBank(1)`, then the selection one track on | after a page move the LED sits on the strip the selected track moved to: moving it is +2, not 0 |
| execution thread | the pass is the timer's own method, called directly | no event loop turns inside the slot, so the 40 ms timer cannot interleave: no sleeps, no wall clock |

## Command evidence

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-93`
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-93.r1/logs/` (`$L` below). Builds ran from the
worktree root, CTest and the test binary from `build/tests`. Every command was given a long timeout
(`timeout 2700`) because builds queue behind the shared build guard.

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| RED build (test + seam, no product fix) | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest -j4 > $L/build-1-red.log 2>&1; echo EXIT=$? >> $L/build-1-red.log` | 0 | `build-1-red.log` |
| RED, whole family | `timeout 2700 ctest -R '^McuSurfaceFeedbackTest$' --output-on-failure > $L/test-1-red.log 2>&1; echo EXIT=$? >> $L/test-1-red.log` | 8 | `test-1-red.log` - `Actual (settle(m_surface)): 35` / `Expected (sent + 1): 36` at `McuSurfaceFeedbackTest.cpp(293)`; `Actual 70` / `Expected 72` at `(317)` |
| Pre-existing failure baseline | `git checkout -- include/McuSurface.h tests/src/core/McuSurfaceFeedbackTest.cpp` then the build/ctest above | 0 / 8 | `build-2-baseline.log`, `test-2-baseline.log` - on the pristine branch the same binary fails the same unrelated slot (`recArmsTheTracksRecordRoute`, `...cpp(135)`); my files restored from `$L/backup/` afterwards |
| GREEN build | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest -j4 > $L/build-3-green.log 2>&1; echo EXIT=$? >> $L/build-3-green.log` | 0 | `build-3-green.log` (recompiled `core/McuSurface.cpp.o`) |
| GREEN, my two slots | `timeout 900 ./McuSurfaceFeedbackTest theSelectLedFollowsTheSelection theSelectLedFollowsTheTrackAcrossABankMove > $L/test-4-green-slots.log 2>&1; echo EXIT=$? >> $L/test-4-green-slots.log` | 0 | `test-4-green-slots.log` - `Totals: 4 passed, 0 failed` |
| Family binary | `timeout 2700 cmake --build build --target McuSurfaceTest -j4 > $L/build-4-mcusurfacetest.log 2>&1; echo EXIT=$? >> $L/build-4-mcusurfacetest.log` | 0 | `build-4-mcusurfacetest.log` |
| Family, both MCU tests | `timeout 2700 ctest -R 'McuSurface' --output-on-failure > $L/test-6-family2.log 2>&1; echo EXIT=$? >> $L/test-6-family2.log` | 8 | `test-6-family2.log` - `McuSurfaceTest ... Passed`; the only failure is the pre-existing `recArmsTheTracksRecordRoute` proven above |
| Reversal: save product patch | `git diff -- src/core/McuSurface.cpp > $L/fix.patch; echo DIFF_EXIT=$?` | 0 | `fix.patch` (23 lines) |
| Reversal: remove it | `git apply -R $L/fix.patch; echo APPLY_R_EXIT=$?` | 0 | - |
| Reversal build | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest -j4 > $L/build-5-4b-reverted.log 2>&1; echo EXIT=$? >> $L/build-5-4b-reverted.log` | 0 | `build-5-4b-reverted.log` |
| Reversal RED | `timeout 900 ./McuSurfaceFeedbackTest theSelectLedFollowsTheSelection theSelectLedFollowsTheTrackAcrossABankMove > $L/test-7-red-4b.log 2>&1; echo EXIT=$? >> $L/test-7-red-4b.log` | 2 | `test-7-red-4b.log` - both slots `FAIL!` on `35 != 36` and `70 != 72`, i.e. the missing LED, not a compile error |
| Reversal: restore it | `git apply $L/fix.patch; echo APPLY_EXIT=$?` | 0 | - |
| Restore build | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest -j4 > $L/build-6-4b-restored.log 2>&1; echo EXIT=$? >> $L/build-6-4b-restored.log` | 0 | `build-6-4b-restored.log` |
| Restore GREEN | same `./McuSurfaceFeedbackTest ...` as above | 0 | `test-8-green-4b.log` - `Totals: 4 passed, 0 failed` |
| Product binary | `timeout 2700 cmake --build build --target zene McuSurfaceTest McuSurfaceFeedbackTest -j4 > $L/build-7-zene.log 2>&1; echo EXIT=$? >> $L/build-7-zene.log` | 0 | `build-7-zene.log` - `zene` links the new `gui::ShellSelection` reference |
| Gates | `timeout 2700 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1.log 2>&1; echo EXIT=$? >> $L/gate-1.log` | 0 | `gate-1.log` - 8 rows, all PASS, `RESULT: PASS` |

`fix.patch` reverses only `src/core/McuSurface.cpp`, the behavioural change. The `include/McuSurface.h`
hunk is the access-only move of `sendFeedback()` out of `private`; reversing it as well would make the
regression fail to *compile* (the seam is gone) instead of failing on its assertion, so the behavioural
hunk is the meaningful reversal. Both files are in the commit and in this report.

## Self-check

- **The regression test fails with the product change reverted and passes with it.** Reverted
  (`test-7-red-4b.log`, EXIT=2) both slots fail on their `events_out` deltas (`35 != 36`, `70 != 72`);
  restored (`test-8-green-4b.log`, EXIT=0) `Totals: 4 passed, 0 failed`. The first RED run, before the fix
  existed at all, is `test-1-red.log` (EXIT=8).
- **The test is deterministic.** It never waits: it calls `McuSurface::sendFeedback()` (`include/McuSurface.h:91`)
  itself, which is the timer's own pass, and a test slot runs no event loop, so the 40 ms `QTimer` cannot
  interleave. The selection is injected through its real writer
  (`gui::ShellSelection::setTrack`, the call the track-header click and `window.select` make). No sleeps, no
  `QTRY_*`, no wall-clock anywhere in the two slots.
- **The fix is at the cause and complete.** Callers/siblings checked: `sendLed()`'s only other caller is
  `sendFeedback()`'s global Play/Record pair (`:307-313`, not strip LEDs); the sibling LEDs Mute/Solo/Rec
  keep their note buckets (16/8/0) and Select takes 24 (`src/core/McuProtocol.cpp:47-48`), so no collision;
  `setBank()` clears `m_sentLeds`, covered by the bank case; `stripTrack()` returns `nullptr` for the master
  strip and past the song's tracks, and the LED is guarded on `track != nullptr`; `window.select`'s clip and
  channel forms reach the same `ShellSelection::track()` (`setClip` selects the clip's track, `setChannel`
  clears the track). The second path into the same state - a track header click - writes the same object
  (`src/gui/shell/ShellSelection.cpp:169-191`), so no third selection store was added.
- **No collateral damage.** No persistence, schema or limit added or changed, so saved projects load exactly
  as before (the change is feedback-only and the surface is device state, not project state); the only new
  expression reads a `QPointer`. The public `sendFeedback()` is additive; the timer's connection is
  unchanged (`src/core/McuSurface.cpp:91-95`). The pre-existing `recArmsTheTracksRecordRoute` failure is
  not mine and is listed below.
- **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE**, so the code-reference ask does not apply; the
  evidence that it was real is `src/core/McuSurface.cpp:287-289` before the fix (no Select LED) against the
  protocol contract at `include/McuProtocol.h:43-44`.
- **Qt 5.15 / MSVC / macOS portability.** Nothing Qt-6-only: `QPointer` and `QHash` as already used, no
  `QString::midRef`, no POSIX paths, no new API that differs between Qt 5 and 6.

## Other findings (not fixed here)

- `McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute` fails on this branch before my change:
  `FAIL! : McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute() 'recorder.track(route).isArmed()'
  returned FALSE` (`test-2-baseline.log` with both of my files restored to `HEAD`, `build-2-baseline.log`
  built from them; the same slot fails at `tests/src/core/McuSurfaceFeedbackTest.cpp(135)` there and at
  `(147)` afterwards - the line moved only because this report's test was added above it). It is a
  `track.set_arm`/recorder-route defect outside this cluster's scope, so I left it alone; it is why
  `ctest -R McuSurfaceFeedbackTest` still exits 8 (`test-6-family2.log`).
