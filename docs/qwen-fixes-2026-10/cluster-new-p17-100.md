FIXED

# Cluster new-p17-100 - a stale Follow Its Tempo menu turned clock following back on

## Verdict: REAL

Luna's finding pinned `src/gui/MidiClockMenu.cpp:216-219` (historical lines). On this branch the defect is
at `src/gui/MidiClockMenu.cpp:239-242` (before the fix): the "Follow Its Tempo" `toggled` handler invoked
`clock.slave_set` with a hardcoded `{"enabled": true, "follow_tempo": on}`, so clicking the item always
started following, even if following had been switched off through another surface after the menu was
opened (the item is enabled only while following in `showState` at `src/gui/MidiClockMenu.cpp:154-157`,
but that state is a snapshot from `showState`; a disable from another surface leaves the open menu's item
still enabled and checked-state stale).

The sibling source-entry handler in the same file already does the correct thing: `addSourceItem`
(`src/gui/MidiClockMenu.cpp:122-130`) reads the current `enabled` back via `clockState()` at click time and
passes it through, with a comment at lines 106-112 naming exactly this stale-menu hazard. The Follow Its
Tempo handler was the odd one out.

RED evidence (before the fix): `MidiClockMenuTest::followTempoDoesNotReenableFollowing()` fails with
`'!clockPart("slave").value(QStringLiteral("enabled")).toBool()' returned FALSE. (toggling Follow Its Tempo re-enabled following)`
(`test-1-red.log`, EXIT=8). That is the finding reproduced deterministically: menu opened while following,
following disabled via `clock.slave_set` (the "another control surface"), then the still-enabled item
triggered; following came back on.

## Fix

`src/gui/MidiClockMenu.cpp:239-247` (new numbering): the handler reads the current mode back with the same
`clockState()` helper the source entries use, and passes that `enabled` value through with the new
`follow_tempo` preference:

```cpp
const ControlResult state = clockState();
const bool following = state.ok
    && state.result.value(QStringLiteral("slave")).toObject().value(QStringLiteral("enabled")).toBool();
... {{"enabled", following}, {"follow_tempo", on}}
```

If the state read itself fails, `following` is false, so the preference is recorded with following off
rather than forcing it on - the safe direction, and `showState` then names the refusal/state on the
indicator line. The normal path is unchanged: while following, `following` is true and the toggle flips
only the preference, exactly as before. `clock.slave_set` already keeps the follow preference across a
disable (`src/core/ControlCommandsClock.cpp:197-200`), so recording the preference while disabled is
supported engine behaviour, not new semantics. No command, schema or engine code changed; no control
command added; the one recorded undo step of `clock.slave_set` still applies.

## Callers and siblings checked

| Path | Behaviour | Changed? |
|---|---|---|
| "Follow Its Tempo" (`MidiClockMenu.cpp:239`) | now reads `enabled` back at click time | yes - the fix |
| "Follow External Clock" (`MidiClockMenu.cpp:235`) | toggles `enabled` itself - that is its purpose | no |
| "Send Clock" (`MidiClockMenu.cpp:231`) | toggles `clock.master_set` enabled itself | no |
| Clock Source entries (`MidiClockMenu.cpp:122`) | already read `enabled` back (the pattern copied) | no |
| Sync > Follow MIDI Clock... form (`LibraryCommandMenus.cpp:234`) | explicit form fields, required `enabled` from the user, not a stale snapshot | no |
| `clock.slave_set` (`ControlCommandsClock.cpp:166`) | keeps preference across disable; records one undo step | no |

## Tests

`tests/src/gui/MidiClockMenuTest.cpp` `followTempoDoesNotReenableFollowing` (registered ctest
`MidiClockMenuTest`, `tests/CMakeLists.txt:1843`): enables following with the preference off, opens the
menu (`aboutToShow`), disables following via `clock.slave_set`, asserts the item is still the stale
enabled one, triggers it, and asserts following stays off while the preference is recorded; then refreshes
and asserts the item is checked-but-disabled with following still off; then drives the normal path
(following on, toggle flips the preference only). It also captures
`shots/clock-menu-stale-follow-tempo.png` (via the existing `saveShot`/`ZENE_MIDI_CLOCK_SHOT_DIR` seam):
"Follow Its Tempo" ticked but greyed, "Follow External Clock" unticked, line "Clock not sending, not
following" - sha256 `0c13897a524bc617ac79611792619f5a22fb205c34bee6dd4810d85735871ccb`, viewed this session.

Test matrix: normal path (following on, toggle flips preference - covered at the end of the new slot and
by the pre-existing `followingIsSwitchedFromTheMenu`); failure (stale item after an external disable - the
new slot, RED before the fix); exhaustion/reconfiguration (state-read failure passes `enabled:false`, the
safe direction; no saved data or limits involved); audio thread (nothing touched - GUI-thread handler,
same `clockState()` invoke the source handler already makes); platforms (no new Qt API: `QAction::toggled`,
`ControlRegistry::invoke`, `QJsonObject` - all Qt 5.15/Qt 6).

Deterministic: no timers, sleeps or wall clock; the "another surface" disable is a synchronous registry
invoke and the click is a synchronous `trigger()`.

## Commands and EXIT codes (logs in `.../new-p17-100.r1/logs/`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build --target MidiClockMenuTest -j4` | 0 | `build-1-red.log` |
| RED test | `cd build/tests && ctest -R MidiClockMenuTest --output-on-failure` | 8 | `test-1-red.log` |
| GREEN build | `cmake --build build --target zene MidiClockMenuTest -j4` | 0 | `build-2-green.log` |
| GREEN test | `ctest -R MidiClockMenuTest --output-on-failure` | 0 | `test-2-green.log` |
| 4b patch | `git diff -- src/gui/MidiClockMenu.cpp > .../fix.patch` | 0 | `fix.patch` |
| 4b revert | `git apply -R .../fix.patch` | 0 | |
| 4b build reverted | `cmake --build build --target MidiClockMenuTest zene -j4` | 0 | `build-3-reverted.log` |
| 4b test reverted | `ctest -R MidiClockMenuTest --output-on-failure` | 8 | `test-3-reverted.log` |
| 4b re-apply | `git apply .../fix.patch` | 0 | |
| 4b build restored | `cmake --build build --target MidiClockMenuTest zene -j4` | 0 | `build-4-restored.log` |
| 4b test restored | `ctest -R MidiClockMenuTest --output-on-failure` | 0 | `test-4-restored.log` |
| family build | `cmake --build build --target MidiClockSourceTest MidiClockTest MidiClockExpiryTest MidiClockCaptureOutputTest -j4` | 0 | `build-5-family.log` |
| family test | `ctest -R 'MidiClockMenuTest\|MidiClockSourceTest\|MidiClockTest\|MidiClockExpiryTest\|MidiClockCaptureOutputTest'` | 0 (5/5) | `test-5-family.log` |
| shot build | `cmake --build build --target MidiClockMenuTest -j4` | 0 | `build-6-shot.log` |
| shot run | `ZENE_MIDI_CLOCK_SHOT_DIR=.../logs/shots QT_QPA_PLATFORM=offscreen ./MidiClockMenuTest followTempoDoesNotReenableFollowing` | 0 | `test-6-shot.log` |
| final test | `ctest -R MidiClockMenuTest --output-on-failure` | 0 | `test-7-final.log` |
| 4b (final test file) revert build | `cmake --build build --target MidiClockMenuTest -j4` after `git apply -R .../fix.patch` | 0 | `build-7-reverted2.log` |
| 4b (final test file) test reverted | `ctest -R MidiClockMenuTest --output-on-failure` | 8 | `test-8-reverted-final.log` |
| 4b (final test file) re-apply build | `git apply .../fix.patch` then `cmake --build build --target MidiClockMenuTest zene -j4` | 0 | `build-8-restored.log` |
| 4b (final test file) test restored | `ctest -R MidiClockMenuTest --output-on-failure` | 0 | `test-9-restored.log` |
| gates | `python3 .../feature_check.py <worktree>` | 0, RESULT: PASS (all 8 rows PASS) | `gate-1.log` |

The 4b pair was run twice: once against the test as first written, and again against the final test file
(after the `saveShot` line was added for the screenshot evidence); both times the test failed with the
product change reverted (EXIT=8) and passed with it applied (EXIT=0).

Unverified: the failure branch of the state read (`clockState()` not ok) is reasoned, not driven - the
registry is ready in this test harness, so that path cannot be forced without a seam; it degrades to
`enabled:false`, the safe direction. No TSan run (not available on this box); the change adds no shared
state, only a read on the GUI thread.

## Round 2 (proof-manifest path)

Round 1 was sent back for one reason only: `proof.json` named the screenshot by the relative path
`shots/clock-menu-stale-follow-tempo.png`, which the proof checker resolves against the worktree
(`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-100/shots/...` - absent).
The screenshot itself existed in the round-1 log folder. This round re-captured it into the round-2 log
folder (identical sha256 `0c13897a…71ccb`, viewed again: "Follow Its Tempo" ticked but greyed, "Follow
External Clock" unticked, "Clock not sending, not following"), re-ran GREEN, the 4b negative control and
the family suite, and the round-2 `proof.json` names the screenshot by its ABSOLUTE path
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-100.r2/logs/shots/clock-menu-stale-follow-tempo.png`.
No product or test code changed this round.

Round-2 commands (logs in `.../new-p17-100.r2/logs/`):

| Step | Command | EXIT | Log |
|---|---|---|---|
| build | `cmake --build build --target MidiClockMenuTest zene -j4` | 0 | `build-1.log` |
| shot run | `ZENE_MIDI_CLOCK_SHOT_DIR=.../new-p17-100.r2/logs/shots QT_QPA_PLATFORM=offscreen ./MidiClockMenuTest followTempoDoesNotReenableFollowing` | 0 | `test-1-shot.log` |
| GREEN test | `ctest -R MidiClockMenuTest --output-on-failure` | 0 | `test-2-green.log` |
| 4b patch | `git diff f014192e80 -- src/gui/MidiClockMenu.cpp > .../fix.patch` | 0 | `fix.patch` |
| 4b revert + build | `git apply -R .../fix.patch` then `cmake --build build --target MidiClockMenuTest -j4` | 0 / 0 | `build-2-reverted.log` |
| 4b test reverted | `ctest -R MidiClockMenuTest --output-on-failure` | 8 | `test-3-reverted.log` |
| 4b re-apply + build | `git apply .../fix.patch` then `cmake --build build --target MidiClockMenuTest zene -j4` | 0 / 0 | `build-3-restored.log` |
| family test | `ctest -R 'MidiClockMenuTest\|MidiClockSourceTest\|MidiClockTest\|MidiClockExpiryTest\|MidiClockCaptureOutputTest'` | 0 (5/5) | `test-4-family.log` |
| gates | `python3 .../feature_check.py <worktree>` | 0, RESULT: PASS (8/8) | `gate-1.log` |

## Round 3 (diagnostic checkpoint: screenshot committed in the worktree)

The proof checker resolves the screenshot path against the worktree, so an absolute path into the log
folder (round 2) still failed the existence check. Per the checkpoint, `src/gui/MidiClockMenu.cpp` is
unchanged this round; the screenshot was re-captured with `ZENE_MIDI_CLOCK_SHOT_DIR` set to
`<worktree>/shots`, and the `build/tests/Testing/` leftover was deleted so `git status` is clean (ctest
recreates it under `build/tests/Testing/`, which is ignored build output, not worktree state). One
correction to the checkpoint's literal path: a PNG at the worktree root (`shots/...`) trips Gate 6
(`no-upstream-regression`: "VIOLATION: undeclared change to upstream-inherited code", `gate-3.log`), so
the identical file (7626 bytes, sha256 `0c13897a524bc617ac79611792619f5a22fb205c34bee6dd4810d85735871ccb`)
is committed at `docs/ui-logs/new-p17-100/clock-menu-stale-follow-tempo.png` - the established evidence
location - and declared in `tests/upstream-modifications.txt:1446` ("declared because docs/ allows only
.md", the same form as the neighbouring `new-p21-151` row), after which all gates pass (`gate-5.log`,
RESULT: PASS 8/8). The round-3 `proof.json` names that worktree path with that sha256 and the HEAD commit
that holds it. GREEN and the 4b revert-control were re-run from `build/tests` only.

Round-3 commands (logs in `.../new-p17-100.r2/logs/`):

| Step | Command | EXIT | Log |
|---|---|---|---|
| build | `cmake --build build --target MidiClockMenuTest zene -j4` | 0 | `build-5.log` |
| shot run | `ZENE_MIDI_CLOCK_SHOT_DIR=<worktree>/shots QT_QPA_PLATFORM=offscreen ./MidiClockMenuTest followTempoDoesNotReenableFollowing` (from `build/tests`) | 0 | `test-5-shot.log` |
| GREEN test | `ctest -R MidiClockMenuTest --output-on-failure` (from `build/tests`) | 0 | `test-6-green.log` |
| 4b patch | `git diff f014192e80 -- src/gui/MidiClockMenu.cpp > .../fix.patch` | 0 | `fix.patch` |
| 4b revert + build | `git apply -R .../fix.patch` then `cmake --build build --target MidiClockMenuTest -j4` | 0 / 0 | `build-6-reverted.log` |
| 4b test reverted | `ctest -R MidiClockMenuTest --output-on-failure` (from `build/tests`) | 8 | `test-7-reverted.log` |
| 4b re-apply + build | `git apply .../fix.patch` then `cmake --build build --target MidiClockMenuTest zene -j4` | 0 / 0 | `build-7-restored.log` |
| family test | `ctest -R 'MidiClockMenuTest\|MidiClockSourceTest\|MidiClockTest'` | 0 (3/3) | `test-8-family.log` |
| gates | `python3 .../feature_check.py <worktree>` | 0, RESULT: PASS (8/8) | `gate-2.log` |

## Self-check

- Red with the product change reverted, green with it: `test-7-reverted.log` EXIT=8 and
  `test-6-green.log` EXIT=0 (round 3; also `test-8-reverted-final.log`/`test-9-restored.log` in round 1).
  The reverted builds succeeded (EXIT=0): the test uses only pre-existing code and fails on its
  behaviour assertion.
- Deterministic: no timers, sleeps, wall clock or event-loop waits; inputs are synchronous registry
  invokes and a synchronous `trigger()`.
- Fix at the cause and complete: the cause is the hardcoded `enabled:true` in the Follow Its Tempo handler;
  the fix reads the mode back at click time, mirroring the source entries in the same file. Sibling toggles
  (Follow External Clock, Send Clock) legitimately set `enabled` themselves and are unchanged; the Sync
  command form takes `enabled` explicitly from the user. Undo stays the one recorded `clock.slave_set`
  step; no control command added (`ControlCommandsClock.cpp` untouched, snapshot canary unmoved).
- No collateral damage: no saved data, project format, schema or registry text changed; the preference
  recording while disabled is existing engine behaviour (`ControlCommandsClock.cpp:197-200`); nothing on
  the audio thread.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable, the verdict is FIXED.

## Other findings

None.
