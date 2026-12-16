FIXED

# cluster new-p16-115 — Clock Source menu offers ports the clock command refuses

## Verdict: REAL for the offered-name filter; the "discards the command result" half was already fixed

Base: `e7d694fc07` (branch `bugs/qwen-new-p16-115`).

The finding has two halves. Line numbers in the report were historical; the code today:

1. **The submenu offered a name `clock.slave_set` refuses — REAL, fixed here.**
   - `src/gui/MidiClockMenu.cpp:89-100` (`readableClockPorts`, before the fix) copied every non-empty
     entry of `midi.device_list`'s `readable` array into the submenu. `midi.device_list` reports what the
     MIDI client has, unfiltered: `src/core/ControlCommandsSettings.cpp:424`
     (`for (const QString& port : client->readablePorts()) { readable.append(port); }`).
   - The follower cannot hold such a name: `include/MidiClock.h:281` (`SourceNameCapacity = 96`),
     `src/core/MidiClock.cpp:320-328` (`sourcePortProblem`: a longer name is refused, never truncated),
     and `clock.slave_set` turns that into a typed refusal at `src/core/ControlCommandsClock.cpp:192-196`
     (`ControlErrorKind::InvalidArgs`). `rebuildSourceItems` (`src/gui/MidiClockMenu.cpp:173-188`) then
     built one checkable entry per name, so a >96-character readable port was selectable and did nothing:
     the old source stayed active. `MidiClock.cpp:326` states the contract the menu broke in so many
     words — "midi.device_list lists the names that fit".
   - The one rule for "can this name be a source" is `MidiClock::sourcePortProblem`; the command and the
     menu now share it instead of the menu keeping a second opinion (or none).
2. **"Its action also discards the command result" — ALREADY-FIXED on this branch.** Commit `6f5fd7e642`
   ("Clock Source names the chosen port on the MIDI clock status line and refreshes it at once") made the
   entry's handler apply the reply: `src/gui/MidiClockMenu.cpp:127-129`
   (`showState(items, refusalOf(result))`), so a refusal is named on the indicator line. Nothing in that
   path was changed by this job.

## Fix (one product file, 11 lines)

`src/gui/MidiClockMenu.cpp:82-101` — `readableClockPorts()` now keeps a readable port only when
`MidiClock::sourcePortProblem(port)` is empty, next to the existing "not empty" test:

```cpp
if (!port.isEmpty() && MidiClock::sourcePortProblem(port).isEmpty()) { ports.append(port); }
```

`#include "MidiClock.h"` added (`src/gui/MidiClockMenu.cpp:47`) for that one rule. No header change, so no
other target rebuilds; the function is GUI-thread only (menu construction and `aboutToShow`), allocates
nothing new on any audio path, records no command and touches no undo state.

## Regression test (`tests/src/gui/MidiClockMenuTest.cpp`)

`theSourceSubmenuOffersOnlyNamesTheCommandAccepts` (`tests/src/gui/MidiClockMenuTest.cpp:440`) drives the
**real submenu** (`addMidiClockMenu` → `Clock Source` → `emit source->aboutToShow()`, the rebuild a
person's open performs) against a client that reports two readable ports — one exactly at
`SourceNameCapacity` (holdable) and one character past it (refused) — and asserts:

- the refused name is **not** offered, the holdable one **is** (`source->actions().size() == 2`:
  "Any Input" + the holdable port);
- triggering the offered entry drives `clock.slave_set` and takes effect (the source is read back through
  `clock.get_state`, and the entry ends up ticked);
- the withheld name is the one the command refuses, typed (`InvalidArgs`), leaving the source that was in
  force — the state the entry could not have changed.

Everything is synchronous: no timers, sleeps, wall clock or process events. The device list is **injected**
through the test-local `DeviceListReply` (`tests/src/gui/MidiClockMenuTest.cpp:96-158`), which substitutes
`midi.device_list`'s handler for the slot and restores it in its destructor (an early return from a failed
assertion included). That substitution is needed because this box has no MIDI backend and the command
reports an empty list, so the menu cannot otherwise be driven with a device list — the substitute answers
the *product's own command*, it does not bypass the widget or call a handler directly.

Screenshots of the driven entry point come from the same slot through the file's existing evidence channel
(`saveShot`, active only when `ZENE_MIDI_CLOCK_SHOT_DIR` is set): the submenu as offered, the same submenu
after the trigger with the tick on the chosen entry, and the clock menu's status line naming the source.

## Test matrix

| Path | Covered by | Result |
| --- | --- | --- |
| normal: a readable port within the bound is offered and takes effect | new slot (96-char name offered, triggered, read back through `clock.get_state`) | PASS |
| failure: a name over the bound is refused by the command and never offered | new slot (97-char name absent; `clock.slave_set` → `InvalidArgs`, source unchanged) | PASS |
| exhaustion/boundary: exactly 96 kept, 97 dropped | new slot asserts both sides (`sourcePortProblem` pinned empty for 96, non-empty for 97) | PASS |
| reconfiguration: every rebuild re-applies the filter (device plugged/unplugged) | the filter sits in `readableClockPorts()`, which `rebuildSourceItems` (on `aboutToShow`) calls on every open; `theSourceSubmenuDrivesTheSameCommand` and `choosingASourceRefreshesTheLine` still drive that path | PASS |
| audio thread | no audio-path file touched; the changed function runs from menu construction/`aboutToShow` on the GUI thread; no allocation, lock, wait, I/O or signal added to any render path | n/a (GUI only) |
| supported platforms | pure `QString`/`QStringList` + an existing core header; no Qt-6-only API, no POSIX-only path, no new file, no new test target | builds (Qt 6 here) |

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-115.r1/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| first RED attempt (superseded: the test called a helper that did not exist yet) | `cmake --build build --target MidiClockMenuTest -j4 > build-1-red.log` | 2 (`build-1-red.log`: `'midiClockSourcePorts' was not declared`). The test was then rewritten to drive the widget instead, so the RED build is behavioural — see next row. |
| RED, unfixed product code | `cmake --build build --target MidiClockMenuTest -j4 > build-2-red.log` | 0 |
| RED run | `cd build/tests && ctest -R '^MidiClockMenuTest$' --output-on-failure > test-1-red.log` | 8 — `FAIL! theSourceSubmenuOffersOnlyNamesTheCommandAccepts 'item(source, unholdable) == nullptr' returned FALSE. (the submenu offers a name clock.slave_set refuses: Any Input, xxx…(96), xxx…(97))`; Totals: 10 passed, 1 failed |
| GREEN build (fix in place) | `cmake --build build --target zene MidiClockMenuTest MidiClockSourceTest MidiClockTest -j4 > build-3-green.log` | 0 |
| GREEN run + family | `cd build/tests && ctest -R '^(MidiClockMenuTest\|MidiClockSourceTest\|MidiClockTest)$' --output-on-failure > test-2-green.log` | 0 (3/3 passed) |
| 4b revert | `git diff -- src/gui/MidiClockMenu.cpp > fix.patch` then `git apply -R fix.patch` | 0, 0 |
| 4b build (product change reverted) | `cmake --build build --target MidiClockMenuTest -j4 > build-4-reverted.log` | 0 (`Building CXX object src/CMakeFiles/lmmsobjs.dir/gui/MidiClockMenu.cpp.o` — the reverted file really was compiled) |
| 4b run | `cd build/tests && ctest -R '^MidiClockMenuTest$' --output-on-failure > test-3-reverted.log` | 8 — same assertion, same list of offered names |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b build/run restored | `cmake --build build --target zene MidiClockMenuTest -j4 > build-5-reapplied.log`; `ctest -R '^MidiClockMenuTest$' > test-4-reapplied.log` | 0, 0 (1/1 passed) |
| GUI harness (drives the entry point, writes the shots) | `cmake --build build --target MidiClockMenuTest -j4 > build-6-shots.log`; `cd build/tests && ZENE_MIDI_CLOCK_SHOT_DIR=LOGS/shots ctest -R '^MidiClockMenuTest$' --output-on-failure > test-5-gui-harness.log` | 0, 0 |
| final verification (after the doc-comment edit) | `cmake --build build --target zene MidiClockMenuTest LibraryMenusTest -j4 > build-7-final.log`; `ctest -R '^(MidiClockMenuTest\|MidiClockSourceTest\|MidiClockTest\|LibraryMenusTest)$' > test-6-final.log`; `python3 tests/midi-clock-docs-gate.py > docs-gate.log` | 0, 0 (4/4 passed), 0 (`RESULT: PASS`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > feature-check.log` | 0 — all 8 rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item in your files") |

## Screenshots (the changed entry point, driven)

Written by the harness run above into `LOGS/shots/` (rendered by the product's own menu widget, `QMenu::grab()`
through the file's `saveShot`):

- `clock-source-offered.png` sha256 `d053588c135589ee5f4993ad394f9663b9b71f5fe7a58ec935d1d5b1a34c2c1c`
  — the submenu offers exactly "Any Input" and the 96-character port; the 97-character one is not there.
- `clock-source-chosen.png` sha256 `a68512635038acecbb1eab45b36813016d5be7da09053490f557931ad0570e4d`
  — after triggering the real entry: the tick moved to the chosen port.
- `clock-line-chosen.png` sha256 `62de3d4084c4073d64b2554cfbcc05224a147d7353de9e4359beb3349e71b140`
  — the clock menu's status line naming that source.

`window.screenshot` (the socket command, `src/gui/ControlCommandsShell.cpp:393-429`) grabs a *window*
(`window: "active"` is the focused top-level). These artefacts are a `QMenu` popup with no main window in
this test process, so the command cannot render them; the menu's own `grab()` is what the file's evidence
path uses, the same fallback `tests/src/gui/ChannelPickDialogTest.cpp:90-110` takes when the offscreen
platform has no active window. What the shots show is the changed entry point's list and the state the
driven interaction leaves.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
  `src/gui/MidiClockMenu.cpp` only (`git apply -R fix.patch`, EXIT 0), rebuilt (`build-4-reverted.log`, EXIT 0,
  the reverted translation unit recompiled), ran `ctest -R '^MidiClockMenuTest$'` → **EXIT 8** with the
  submenu listing the refused name (`test-3-reverted.log`). Re-applied (`git apply fix.patch`, EXIT 0),
  rebuilt (`build-5-reapplied.log`, EXIT 0), ran → **EXIT 0**, 1/1 passed (`test-4-reapplied.log`). The RED
  run builds and fails on behaviour, not on a missing symbol; the earlier compile-time attempt
  (`build-1-red.log`, EXIT 2) is superseded and kept only as a record.
- **Deterministic.** No wall clock, sleep, timer, thread or `QTRY_*` in the new slot: the port list is
  injected by answering `midi.device_list` (`DeviceListReply`), the boundary names are built from
  `MidiClock::SourceNameCapacity`, and the widget path is driven synchronously (`aboutToShow`, `trigger`).
  Nothing waits for a device, and the substitution proves it took effect before the menu is built
  (`devices.reported()`).
- **At the cause and complete.** The rule used is the engine's own (`MidiClock::sourcePortProblem`), the
  same one `clock.slave_set` refuses with (`ControlCommandsClock.cpp:192`), so the menu and the command
  cannot drift apart. The only caller of `readableClockPorts()` is `rebuildSourceItems`
  (`src/gui/MidiClockMenu.cpp:184`); every path that fills the submenu (construction and every
  `aboutToShow`) goes through it. Sibling paths checked: `clock.master_set`'s `port` has no menu list at all
  (`addMidiClockMenu` builds Send/Follow/Follow Tempo/Clock Source/status only), and the other route to the
  same command — Project tools ▸ Sync ▸ Follow MIDI Clock… — is a free-text form
  (`src/gui/LibraryCommandMenus.cpp`, `ask=true`) whose value the command validates and whose refusal the
  form reports, so there is no list there to filter (its test, `LibraryMenusTest`, still passes).
- **No collateral damage.** The change filters *candidate* ports only: the configured source shown by
  `clock.get_state` and ticked in the menu is untouched, so the status line's `(source: …)` suffix and the
  tick behave exactly as before for every source that can be configured (the command refuses anything
  longer, so a configured source is always within the bound). Nothing in the save/load path stores the
  clock source (`MidiClock::slaveSourcePort` is engine state; the only readers are `clock.get_state` and
  the command), so old projects load and render as before. `midi.device_list` itself is unchanged, so
  callers that legitimately need long names (`surface.mcu_ports`, controller scripts, the external-device
  and track-MIDI-out ports, which read `writable`/`readable` for their own purposes) are not narrowed by
  this limit.
- **ALREADY-FIXED/FALSE-POSITIVE ask:** verdict is FIXED, so nothing to cite; the already-fixed half is
  cited above (`src/gui/MidiClockMenu.cpp:127-129`, commit `6f5fd7e642`).
- **Undo/realtime/commands.** No command added and no command file touched (the commands snapshot is
  unchanged), so the canary does not move. Choosing a source is still one `clock.slave_set` call — one
  recorded undo step — and the fix adds no state of its own. No audio-thread code is involved: the changed
  function runs on the GUI thread from menu construction and `aboutToShow`.

## Other findings

- `MidiClock::sourcePortProblem`'s message ends "midi.device_list lists the names that fit"
  (`src/core/MidiClock.cpp:326`), but `midi.device_list` does not filter by `SourceNameCapacity`
  (`ControlCommandsSettings.cpp:424`). With this fix the sentence is true of the menus that offer the
  command's vocabulary; a reader of the command description alone could still expect the list itself to be
  filtered. Narrowing the command would hide ports from callers that use it for other purposes, so it was
  left alone; the wording is worth revisiting in a documentation pass.
