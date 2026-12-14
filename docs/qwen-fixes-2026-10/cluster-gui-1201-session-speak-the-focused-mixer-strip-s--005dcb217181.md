FIXED

# cluster gui-1201-session-speak-the-focused-mixer-strip-s--005dcb217181 — Speak Meter had no visible output

## Verdict: REAL, fixed

The finding is right about the cause and about the symptom. Speak Meter's GUI action called
`runCommand(..., showResult = false)`, and its only output besides that was
`a11y::announceStatus()`, which says nothing at all unless an assistive technology is running. With no
screen reader, Ctrl+Shift+M and the strip's **Speak Meter** entry produced no text anywhere: not a
spoken word, not a visible one. The fix floats the command's own sentence beside the mixer.

### Evidence (the code as it was on this branch)

- `src/gui/MixerView.cpp:313-314` (HEAD before this commit) — the action dispatched the command with
  the result suppressed: `runCommand(this, CommandCall{…"meter.speak"…}, {}, QString(), false)`.
- `src/gui/CommandRun.cpp:112` — `announce()` returns early for a success with
  `(result.ok && !call.showResult)`, so a successful read showed nothing. (A *refusal* is always shown:
  the condition only skips successes. That is why the handler shows nothing for a failure either — see
  the fix below.)
- `src/core/ControlCommandsMeterSpeech.cpp:93` — the command's own output is one announcement:
  `a11y::announceStatus(QCoreApplication::instance(), spoken, Politeness::Polite, Repeat::Allow)`.
- `src/gui/AccessibleMode.cpp:250` — `announceStatus()` returns before raising anything when
  `!QAccessible::isActive()`. No screen reader, no event, no visible text: the whole path is silent.
- `src/gui/AccessibleAnnouncements.cpp:167-186` — `shouldAnnounce()` records the text *before* that
  check, which is why `a11y::lastAnnouncement()` (the test hook) still saw the sentence and the
  Q050-100 tests stayed green while a person with no screen reader saw nothing.

The finding's own repro is therefore real, and its root cause line ("the action calls runCommand with
showResult=false, while meter.speak only sends an accessibility announcement") matches the code.

## Fix (at the cause)

`src/gui/MixerView.cpp:308-325` — the one handler both entry points use (the Ctrl+Shift+M shortcut on
the action, and the strip's context menu, which adds the *same* action: `src/gui/MixerChannelView.cpp:503`)
now reads the reply and floats the command's own `spoken` sentence beside the mixer:

```cpp
const ControlResult report = runCommand(this, CommandCall{QStringLiteral("meter.speak"),
    {{QStringLiteral("channel"), control::channelIdOf(channel)}}, {}, QString(), false});
const QString spoken = report.result.value(QStringLiteral("spoken")).toString();
if (!report.ok || spoken.isEmpty()) { return; }
TextFloat::displayMessage(QString(), spoken, QPixmap(), 8000, this);
```

Why this shape:

- **The words are the command's own.** `spoken` is the sentence `handleSpeak` composes and speaks
  (`ControlCommandsMeterSpeech.cpp:76-93`), so the visible text and the spoken text can never disagree,
  and the "unavailable" case reads as words ("the master loudness tap is not armed") rather than a
  plausible zero.
- **One announcement, not two.** `TextFloat::displayMessage` announces its own text
  (`src/gui/widgets/TextFloat.cpp:160-162`, title + ". " + message) and hides an empty title
  (`:113`). Passing no title makes that announcement the *identical* sentence the command just spoke,
  which the policy drops inside its one-second repeat window (`AccessibleAnnouncements.cpp:53,167-186`).
  The regression test asserts the count moves by exactly one per press.
- **Refusals are not doubled.** A refused read already shows through `runCommand`'s notice
  (`CommandRun.cpp:112-121`), so the handler adds nothing on `!report.ok`.
- **The app's own status surface.** `TextFloat` is what every other command result uses
  (`CommandRun.cpp:120`); this app has no status bar (`statusBar` has no match in `src/` or `include/`),
  so this is its status text.

Nothing else changed: no new command (the `ControlCommandsSnapshot` canary does not move), no undo
step (a read is `NotMutating`), no audio-thread code, no save/load path, no new file, no header change.
`src/gui/MixerView.cpp` is already registered in `tests/upstream-modifications.txt:5339` and the test
file already exists, so no registration line changes.

## Regression test

`tests/src/gui/MixerMeteringTest.cpp:885` — `theMeterSentenceIsShownBesideTheMixer`, with the helpers
`noticeText()` (`:180`), `speakMeterAndReadNotice()` (`:197`) and `feedTheShortTermWindow()` (`:207`).
It presses the real action (`view->speakMeterAction()->trigger()`) with the strip selected through
`setCurrentMixerChannel()`, and reads the notice the application actually put up
(`mainWindow()->findChildren<TextFloat*>()`, its visible label texts).

| Path | What the test does | Expected |
| --- | --- | --- |
| normal | arm the master tap and feed 3 s of a 1 kHz tone through `MasterLoudnessTap::feed()`, press Speak Meter | a new visible notice starting `Channel <name> peak`, containing `dBFS`, `Master short-term loudness` and `LUFS`; `a11y::lastAnnouncement()` equals it |
| availability | same press, the tap's window ready | the notice carries the LUFS value, not "unavailable" |
| failure / unavailable | disarm the tap, press again | the notice says `unavailable` and does not say `0.0 LUFS` |
| duplicates | `a11y::announcementCount()` before/after | exactly +1 per press (the notice's repeat is dropped) |
| exhaustion / reconfiguration | no resource, timer or queue is acquired; the notice is a widget with the app's 8 s auto-close | nothing to exhaust; a second press adds a second notice and the test picks the new one by identity, not by order |
| audio thread | the change is GUI-thread only (an action handler); the test's signal is `feed()`, not the render callback | no allocation, lock or signal added on a render path |
| platform | `QString`, `QPixmap`, `TextFloat` — Qt 5.15/6.0+ API already used by `CommandRun.cpp:120` | builds on every supported platform |

Determinism: no sleeps, no timers, no event-loop spins. The sentence text is injected by feeding a
known tone through the tap's own `feed()` seam (the same rig as
`speakMeterReportsTheFocusedChannelAndMasterLufs`), the strip is chosen with
`setCurrentMixerChannel()` (which `focusedChannelView()` falls back to, `MixerView.cpp:703-712`), and
the notice is read from the widget tree the press left behind.

The RED run failed at the first assertion, for exactly the reported reason:

    FAIL!  : MixerMeteringTest::theMeterSentenceIsShownBesideTheMixer() '!shown.isEmpty()' returned FALSE. (Speak Meter left nothing beside the mixer)

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-speak-the-focused-mixer-strip-s--005dcb217181.r1/logs`.

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target MixerMeteringTest -j4` (test added, product **not** yet fixed) | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R MixerMetering --output-on-failure` (RED) | **8** | `test-1-red.log` |
| 3 | `cmake --build build --target MixerMeteringTest -j4` (with the fix) | 0 | `build-2.log` |
| 4 | `cd build/tests && ctest -R MixerMetering --output-on-failure` (GREEN) | 0 | `test-2-green.log` |
| 5 | `cd build/tests && ./MixerMeteringTest theMeterSentenceIsShownBesideTheMixer` | 0 | `test-3-slot-green.log` (`Totals: 3 passed, 0 failed`) |
| 6 | `git diff -- src/gui/MixerView.cpp > …/logs/fix.patch` | 0 | `proof-reversal.log` (`PATCH_EXIT=0`) |
| 7 | `git apply -R …/logs/fix.patch` | 0 | `proof-reversal.log` (`REVERT_EXIT=0`) |
| 8 | `cmake --build build --target MixerMeteringTest -j4` (reverted) | 0 | `build-3-reverted.log` |
| 9 | `cd build/tests && ctest -R MixerMetering --output-on-failure` (reverted, must fail) | **8** | `test-4-reverted.log` |
| 10 | `git apply …/logs/fix.patch` | 0 | `proof-reversal.log` (`RESTORE_EXIT=0`) |
| 11 | `cmake --build build --target MixerMeteringTest -j4` (restored) | 0 | `build-4-restored.log` |
| 12 | `cd build/tests && ctest -R MixerMetering --output-on-failure` (restored, must pass) | 0 | `test-5-restored.log` |
| 13 | `cmake --build build --target MixerStripFeaturesTest MixerModesTest StripMeterModeTest PanelShortcutsTest MixerZonesTest MixerStripTest MixerSendsOnFadersTest zene -j4` | 0 | `build-5-family.log` |
| 14 | `cd build/tests && ctest -R '^(MixerMeteringTest\|MixerStripFeaturesTest\|MixerModesTest\|StripMeterModeTest\|PanelShortcutsTest\|MixerZonesTest\|MixerStripTest\|MixerSendsOnFadersTest)$' --output-on-failure` | 0 (8/8) | `test-6-family.log` |
| 15 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |
| 16 | `<clef-venv>/python3 …/logs/gui-drive.py build/zene tests …/logs` (GUI harness) | 0 | `gui-harness-3.log` |

The reverted run fails at the same assertion (`test-4-reverted.log`):

    The following tests FAILED:
        521 - MixerMeteringTest (Failed)

## 4b: the test catches the bug

`proof-reversal.log` holds the whole sequence unpiped: `PATCH_EXIT=0`, `REVERT_EXIT=0`, `BUILD_EXIT=0`,
`TEST_EXIT=8` (reverted → the new test fails), `RESTORE_EXIT=0`, `BUILD_EXIT=0`, `TEST_EXIT=0`
(restored → passes). The patch covers only the product file (`src/gui/MixerView.cpp`), never the test.

## GUI harness (src/gui change)

The driver is `…/logs/gui-drive.py`; it starts the real `build/zene` on a private Xvnc display (no window
manager), opens the Mixer the way the person does (`window.set_view {view: mix}`), moves the keyboard
focus into the mixer panel (`window.focus_panel {panel: mixer}`), clicks the master strip's own area
(XTEST, a real click: it activates the window and focuses the strip), presses **Ctrl+Shift+M as a real
key chord through XTEST**, and captures the result twice: the product's `window.screenshot` and a
whole-screen grab (the notice is its own tool window, so the main-window render cannot contain it).

| Step | Command | Exit |
| --- | --- | --- |
| run the harness on the rebuilt `build/zene` | `<clef-venv>/python3 …/logs/gui-drive.py build/zene tests …/logs` | 0 |
| (first attempt, before the Xvnc flags were right) | same | 1 — Xvnc aborted in this box's NVIDIA EGL/GBM probe; fixed with `-extension GLX -extension DRI3` |
| (second attempt, no click before the key) | same | 0, but the key never reached the app (window not active without a window manager) |
| record run | same | **0** |

Result on screen after Ctrl+Shift+M (`gui-after-key-screen.png`):

    Channel Master peak -120.0 dBFS. Master short-term loudness unavailable: the master loudness tap is not armed.

which is the sweep's "reports unavailable" branch, in words, beside the mixer. Artifacts (all in the run's
log folder):

| Image | What it shows | sha256 |
| --- | --- | --- |
| `gui-after-key-screen.png` | the whole screen after the key: the notice above the mixer, the master strip focused | `d24ac8a1c34c6d99211967b5ffa387bd8aa4772b3ae524ddccd899814eecec4b` |
| `gui-before-key-screen.png` | the same screen before the key | `17868fc6d82b88aa1641a44a94429eecc3b47d2f424577bf1cf92e1c57f60ada` |
| `gui-after-key.png` | the product's `window.screenshot` after the key (main window only — no notice, by construction) | `f892476e3ae4eb4622780937a69a1522d6fd827e0826b4867d4e9aa1e950ba93` |
| `gui-before-key.png` | the product's `window.screenshot` before the key | `e41181f1ba07f627677c527339236c4bd5da2502ff2c3c832f9671873dd3d18a` |

## Gates

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (log `gates-1.log`):

    PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
          no-tautology / doc-figures / complexity (no new item in your files) /
          file-length (no new item in your files)
    RESULT: PASS        EXIT=0

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `TEST_EXIT=8` (`test-4-reverted.log`, the assertion quoted above); restored: `TEST_EXIT=0`
  (`test-5-restored.log`). Commands and every exit code are in `proof-reversal.log`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** No `qWait`, no `QTRY`, no timer:
  the sentence is produced by feeding a known 1 kHz tone through the tap's own `feed()` seam, the strip
  is chosen by `setCurrentMixerChannel()` (the documented fallback in `focusedChannelView()`), and the
  notice is read synchronously from the widget tree the press left. The repeat window that makes the
  second announcement drop is the product's own one-second policy, exercised in the same call, not a
  sleep.
- **The fix is at the cause and complete.** Every entry point of the action was checked: the Ctrl+Shift+M
  shortcut (`MixerView.cpp:304-305`, `WidgetWithChildrenShortcut`) and the strip's context menu
  (`MixerChannelView.cpp:503` adds the same `QAction`) both run the one handler that changed; the
  existing `theShortcutSpeaksTheFocusedStrip` still proves the key reaches it. Siblings of the output:
  the command's own announcement (`ControlCommandsMeterSpeech.cpp:93`) is untouched, `runCommand`'s
  notice path (`CommandRun.cpp:108-121`) is untouched, and `TextFloat::displayMessage` is used exactly
  as every other command uses it. The agent path (`meter.speak` over the control socket) is unchanged on
  purpose: it is not a GUI entry point and its result is the reply.
- **No collateral damage.** No save/load, project, model, command, undo or audio path changed, so old
  projects load and render exactly as before; no limit or check was added that could refuse a caller.
  The mixer family (`MixerStripTest`, `StripMeterModeTest`, `MixerSendsOnFadersTest`, `MixerModesTest`,
  `MixerMeteringTest`, `MixerStripFeaturesTest`, `MixerZonesTest`, `PanelShortcutsTest`) is 8/8 green on
  the rebuilt binary (`test-6-family.log`, `EXIT=0`), and `PanelShortcutsTest` is the one that would
  notice a new window stealing focus from a panel — the notice is `Qt::WindowDoesNotAcceptFocus`
  (`TextFloat.cpp:79-80`).
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so that item does not apply; the code that
  made it real is cited above (`MixerView.cpp:313-314` before, `AccessibleMode.cpp:250`,
  `CommandRun.cpp:112`).

## Other findings

- This box's `Xvnc` aborts (SIGABRT, `-6`) in the NVIDIA EGL/GBM probe unless GLX and DRI3 are disabled
  (`-extension GLX -extension DRI3` plus `LIBGL_ALWAYS_SOFTWARE=1`); the harness driver now does that.
  Without a window manager, XTEST key events only reach the app after a click has made its window
  active.
- The product's `window.screenshot` cannot capture a `TextFloat`: the notice is its own tool window
  (`TextFloat.cpp:79-80`), outside the main window's render. Only a screen grab shows it. Not fixed here
  (out of scope); worth knowing for anyone writing GUI proof for notice-like feedback.
- The harness run also showed an unrelated app message at the bottom of the window —
  "the engine is not addressable yet [engine_starting]: the engine is still starting up; poll control.ping
  until engine_ready is true before issuing engine commands" — printed while `control.ping` had already
  answered. Not investigated, not changed.
