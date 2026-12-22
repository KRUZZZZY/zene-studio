ALREADY-FIXED

# cluster gui-1201-session-speak-the-focused-mixer-strip-s--e7d694fc07a6 — Speak Meter had no visible output

## Verdict: ALREADY-FIXED on this branch (the captured failure is real; the e7 tree already fixes it)

Luna's finding describes the train-58 code correctly: the GUI action called `meter.speak` through
`runCommand(..., showResult = false)` and the command's only output was `a11y::announceStatus()`, which
says nothing unless an assistive technology is running. That defect is no longer present in this tree.
It was fixed on this branch by commit `0851b320ad` ("fix(gui): show Speak Meter's sentence beside the
mixer, not only to a screen reader"), an ancestor of HEAD `e7d694fc07`. The branch also carries that
commit's regression test, `MixerMeteringTest::theMeterSentenceIsShownBesideTheMixer`, and I proved below
that the test fails when the fix is reverted and passes with it. I changed no product or test file this
session: the commit this report lands in adds this document only.

### The code as it is now (HEAD `e7d694fc07`)

- `src/gui/MixerView.cpp:309-325` — one handler serves both entry points: the Ctrl+Shift+M shortcut on
  the `QAction` (`:302-308`) and the strip's context menu, which adds the *same* action
  (`src/gui/MixerChannelView.cpp:503`). It reads the command's own reply and floats the sentence:
  - `:319` `const QString spoken = report.result.value(QStringLiteral("spoken")).toString();`
  - `:320` `if (!report.ok || spoken.isEmpty()) { return; }`
  - `:323` `TextFloat::displayMessage(QString(), spoken, QPixmap(), 8000, this);`
- `tests/src/gui/MixerMeteringTest.cpp:885` — `theMeterSentenceIsShownBesideTheMixer`: presses the real
  action (`speakMeterAndReadNotice()`, `:197`, which calls `action->trigger()`), reads the notice the
  application actually put up from the widget tree (`noticeText()`, `:180`), and requires the peak, the
  master LUFS-S or the reason it is unavailable, and exactly one announcement per press. The first
  assertion is `:907`.

### Why the historical symptom was real (code that made it silent)

- `src/gui/CommandRun.cpp:112` — `announce()` returns early for `(result.ok && !call.showResult)`, so the
  `showResult = false` call left nothing on screen for a successful read (a refusal would still show).
- `src/gui/AccessibleMode.cpp:250` — `announceStatus()` returns before raising anything when
  `!QAccessible::isActive()`. With no screen reader the command's own announcement (in
  `src/core/ControlCommandsMeterSpeech.cpp`, the `a11y::announceStatus(...)` call that composes the
  sentence) produced no event and no visible text.
- Pre-fix source (`git show 0851b320ad^:src/gui/MixerView.cpp`) had exactly the shape the finding
  names: `runCommand(this, CommandCall{…"meter.speak"…}, {}, QString(), false);` and nothing else.

The app's own command-status surface is the floating notice (`CommandRun.cpp:120`); the main window's
status bar exists (`src/gui/MainWindow.cpp:243,749,1678`) and keeps its permanent "No sound output: Dummy"
widget, which is what the sweep saw continuing to show the Dummy notice. The visible answer to Speak
Meter is the notice, and it now appears.

## Retest against this exact revision

Method: build the existing test target, run the suite (GREEN on the committed tree), then reverse only
the product hunk of `0851b320ad`, rebuild, run (RED), restore, rebuild, run (GREEN). Finally drive the real
`build/zene` with a real `Ctrl+Shift+M` key chord and capture the screen.

Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-speak-the-focused-mixer-strip-s--e7d694fc07a6.r1/logs`.

| # | Command (unpiped) | Exit | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target MixerMeteringTest -j4` | 0 | `build-1-test-target.log` |
| 2 | `cd build/tests && ctest -R '^MixerMeteringTest$' --output-on-failure` (committed tree) | 0 | `test-1-green.log` |
| 3 | `git diff 0851b320ad^ 0851b320ad -- src/gui/MixerView.cpp > logs/fix.patch` | 0 (`PATCH_EXIT=0`) | `proof-reversal.log` |
| 4 | `git apply -R logs/fix.patch` | 0 (`REVERT_EXIT=0`) | `proof-reversal.log` |
| 5 | `cmake --build build --target MixerMeteringTest -j4` (fix reverted) | 0 | `build-2-reverted.log` |
| 6 | `cd build/tests && ctest -R '^MixerMeteringTest$' --output-on-failure` (fix reverted) | **8** | `test-2-reverted-red.log` |
| 7 | `git apply logs/fix.patch` | 0 (`RESTORE_EXIT=0`) | `proof-reversal.log` |
| 8 | `cmake --build build --target MixerMeteringTest -j4` (restored) | 0 | `build-3-restored.log` |
| 9 | `cd build/tests && ctest -R '^MixerMeteringTest$' --output-on-failure` (restored) | 0 | `test-3-restored-green.log` |
| 10 | `cd <worktree> && <clef-venv>/python3 logs/gui-drive.py build/zene tests logs` (GUI harness) | 0 | `gui-harness-1.log` |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (twice: on the clean tree and with this report present) | 0 | `gates-1.log`, `gates-2.log` |

The RED run fails at the reported behaviour, in the existing regression test:

    FAIL!  : MixerMeteringTest::theMeterSentenceIsShownBesideTheMixer() '!shown.isEmpty()' returned FALSE. (Speak Meter left nothing beside the mixer)
       Loc: [../../tests/src/gui/MixerMeteringTest.cpp(907)]
    Totals: 38 passed, 1 failed, 0 skipped, 0 blacklisted
    0% tests passed, 1 tests failed out of 1
    EXIT=8

With the fix restored the same suite reports `100% tests passed out of 1` and `EXIT=0` (`test-3-restored-green.log`).

## Regression test matrix

The test exists on this branch and covers the paths below; I re-ran all of it in this session.

| Path | What the test does | Expected |
| --- | --- | --- |
| normal | arms the master tap, feeds 3 s of a 1 kHz tone through `MasterLoudnessTap::feed()`, presses the real action | a new visible notice starting `Channel <name> peak`, containing `dBFS`, `Master short-term loudness` and `LUFS` |
| failure / unavailable | disarms the tap, presses again | the notice contains `unavailable` and not `0.0 LUFS` |
| duplicate announcements | `a11y::announcementCount()` before and after the press | exactly +1 per press: the notice's own repeat is dropped by the repeat window |
| exhaustion / reconfiguration | nothing is acquired, timed or queued; a second press adds a second notice and the helper picks the new one by identity (`noticeText` compares widget pointers, not order) | nothing to exhaust; the notice auto-closes on its 8 s timer |
| strip selection | strip chosen with `setCurrentMixerChannel()`; `focusedChannelView()` falls back to the selected strip (`MixerView.cpp:702-714`, fallback at `:713`) | the focused strip's sentence, not a stale one |
| audio thread | the change is a GUI action handler; the test's signal enters through `feed()`, not a render callback | no allocation, lock, wait or log added on a render path |
| platform | `QString`, `QPixmap`, `TextFloat` only (the API `CommandRun.cpp:120` already uses on every platform) | builds on all supported platforms |

Determinism: no sleeps, no timers, no wall-clock reads and no event-loop spins. The sentence text comes
from a fixed 1 kHz tone fed through the tap's own seam at the tap's own sample rate; the notice is read
from the widget tree the press left behind.

## End-user evidence (the visible notice in the real app)

`logs/gui-harness-1.log` (EXIT=0) starts the real `build/zene` on a private Xvnc display, opens the Mix
view, focuses the mixer panel, clicks the master strip, presses a real `Ctrl+Shift+M` chord through the
X server's XTEST extension, and captures the screen before and after. The after-key capture
`logs/gui-after-key-screen.png` (sha256
`0089e0c3285c08efc6a0ece23fb4ef95e2b3b7c042fcff08b3700e08e3fb56c5`) shows, above the mixer:

    Channel Master peak -120.0 dBFS. Master short-term loudness unavailable: the master loudness tap is not armed.

That is the exact sentence the command composes and speaks, visible with no screen reader. `-120.0 dBFS`
and "unavailable" are honest for a fresh project on the Dummy device (no signal, tap not armed).

Observation for the record: the notice is its own tool/override window, so `window.screenshot
{window: main}` (`logs/gui-after-key.png`) cannot contain it; the whole-screen grab is the capture that
shows it. The main-window shot is kept beside it.

## Scope, siblings and collateral

- Both entry points into the changed handler are the one `QAction`: the shortcut (`MixerView.cpp:304-308`)
  and the strip menu (`MixerChannelView.cpp:503`). `meter.speak` has no other product caller (search of
  `src/`, `include/` finds only `MixerView.cpp:306,314`).
- The command itself is untouched (`src/core/ControlCommandsMeterSpeech.cpp`): still `not_mutating`, still
  one announcement per call, still reports null/unavailable rather than a plausible zero.
- `runCommand`'s own notice path (`CommandRun.cpp:108-121`) and `TextFloat` are shared with every command
  result and were not changed; a refusal is still shown by `runCommand` and the handler adds nothing
  (`!report.ok`).
- No new command (the `ControlCommandsSnapshot` canary does not move), no undo step (a read is
  `NotMutating`), no audio-thread code, no save/load or project-format change, no new limit or check, no
  new file, no header change.
- Registration: `src/gui/MixerView.cpp` is already listed in `tests/upstream-modifications.txt` for
  Q050-100 Speak Meter, and `tests/src/gui/MixerMeteringTest.cpp` is registered in `tests/CMakeLists.txt:1479`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `test-2-reverted-red.log`, `EXIT=8`, `FAIL!  : MixerMeteringTest::theMeterSentenceIsShownBesideTheMixer()
  '!shown.isEmpty()' returned FALSE. (Speak Meter left nothing beside the mixer)` at
  `MixerMeteringTest.cpp(907)`. Restored: `test-3-restored-green.log`, `EXIT=0`. The patch/revert/restore
  exit codes are in `proof-reversal.log` (`PATCH_EXIT=0`, `REVERT_EXIT=0`, `RESTORE_EXIT=0`).
- **The test is deterministic.** No sleeps, timers, wall-clock reads or event-loop spins: the strip is
  chosen with `setCurrentMixerChannel()`, the loudness value comes from a fixed 1 kHz tone fed through
  `MasterLoudnessTap::feed()` (the same rig as `speakMeterReportsTheFocusedChannelAndMasterLufs`), the
  action is pressed with `QAction::trigger()`, and the notice is read from the widget tree by widget
  identity.
- **The fix is at the cause and complete.** The silence had two parts — `showResult = false` at
  `MixerView.cpp:314` and `announceStatus()`'s `!QAccessible::isActive()` return at
  `AccessibleMode.cpp:250`. The handler now reads the command's `spoken` sentence and floats it
  (`:319-323`), for the shortcut and the strip menu alike (they are the same action). The command, its
  announcement and `runCommand` are unchanged, so the agent path and the screen-reader path still behave
  as before.
- **No collateral damage.** Only the GUI action handler changed in `0851b320ad` (product diff:
  `src/gui/MixerView.cpp`, +11/-1, plus the test and a report). No project data, save, load or limit is
  touched; a fresh project, an existing one and the agent's `meter.speak` all read the same values. The
  notice's `unavailable` wording keeps a disarmed tap from looking like a real zero.
- **Verdict evidence.** `src/gui/MixerView.cpp:319-323` (the sentence is read and floated),
  `tests/src/gui/MixerMeteringTest.cpp:885` (the test), the red/green reversal above, and the screenshot
  `logs/gui-after-key-screen.png` of the real app after a real Ctrl+Shift+M.
- **Gates.** `gates-1.log` (clean tree) and `gates-2.log` (with this report present): fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures PASS;
  complexity and file-length PASS (no new item in my files); `RESULT: PASS`, `EXIT=0` in both.

## Other findings (not fixed here)

- The earlier report on this cluster
  (`cluster-gui-1201-session-speak-the-focused-mixer-strip-s--005dcb217181.md:60`) says "this app has no
  status bar (`statusBar` has no match in `src/` or `include/`)". That is wrong: `src/gui/MainWindow.cpp:243`,
  `:749` and `:1678` use `statusBar()`. It does not change this verdict, because the visible surface the
  fix uses is the app's command-status notice.
- `TextFloat` notices are separate tool windows, so `window.screenshot {window: "main"}` cannot capture
  them; a whole-screen grab is needed. Worth knowing for other GUI sweeps.
