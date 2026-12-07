FIXED

Cluster 5089, "Share Start and Stop does not start or stop peers".

Round 1 closed the *model* half as documented behaviour and stopped there; the review
sent it back with the half that is a real defect: the **Project tools > Sync > Share
Start and Stop submenu could not be used at all**. It is built from
`link.set_start_stop_sync`'s schema by argument name, and it asked for `enabled`, which
that schema does not have, so `addCommandChoices` found no values and disabled the
submenu (`src/gui/CommandRun.cpp:166-170`). Fixed at the cause, with a deterministic
regression test that drives the menu entry, the 4b reverse/restore proof, and GUI
captures of the entry in use.

## The defect, in the code

| where | what it does |
|---|---|
| `src/gui/LibraryCommandMenus.cpp:212` | **the fix**: `addCommandChoices(sync, tr("Share Start and Stop"), "link.set_start_stop_sync", "start_stop_sync", ...)`; it passed `"enabled"` before |
| `src/core/ControlCommandsLink.cpp:399-401` | the command's schema: one required boolean, **`start_stop_sync`** — there is no `enabled` argument |
| `src/gui/CommandRun.cpp:166-170` | the whole mechanism: `spec = commandProperties(id).value(key)`, `values = flag ? {true,false} : spec.enum`, `sub->setEnabled(!values.isEmpty())` — a key the schema lacks gives an empty `spec`, so **no entries and a disabled submenu** |
| `src/gui/CommandRun.cpp:171-190` | each entry inserts `key = value` into the call and runs the registered command, so the argument name is also what the command receives |

Before the fix the submenu had zero actions and `isEnabled() == false`; after it, it has
`On` and `Off`, and triggering either runs `link.set_start_stop_sync` with
`start_stop_sync: true|false`.

Siblings checked (same `syncMenu`, same helper): `link.set_enabled`
(`src/core/ControlCommandsLink.cpp:263-265`) and `link.audio_set_enabled`
(`... ['bind_address','enabled','latency_ms','listen_port','peer','peer_port','receive','send']`
in `tools/mcp-zene-control/zene_control/commands_snapshot.json`) both really take
`enabled`, so their entries are correct and stay as they are. Only this one entry
mismatched. No other file changed.

## The other half of the finding (unchanged, and why)

The finding's file is `src/core/LinkSync.cpp`, the `zene-link-style` fallback: it reads
neither `packet.playing` nor `packet.startStopSync` (`LinkSync.cpp:325-368`) **by the
stated contract** — "`start_stop_sync` is a declaration, not an action in this fallback …
(The Ableton Link backend acts on it - §2.1)" (`docs/LINK-SYNC.md:178-180`). The backend
this build runs does act: `AbletonLinkBridge::followStartStop`
(`src/core/AbletonLinkBridge.cpp:202-209`, from `service()` at `:173-181`) turns a
**change** of the session's play state into `Song::playSong()` / `Song::stop()`, which is
the contract at `docs/LINK-SYNC.md:138-144`. That part needed no change and got none.

**Not independently observed here:** peer-to-peer start/stop. `ControlLinkInterop` exits
77 and `AbletonLinkInteropTest`'s seven session slots skip on this host, because
`link_sync_evidence.host_multicast_loopback()` returns `delivered=False` (three
consecutive calls). The suite's own copy of the scenario is
`AbletonLinkInteropTest::startAndStopTravelWhenShared`
(`tests/src/core/AbletonLinkInteropTest.cpp:321-342`) and `tests/control-link-interop.py:163-173`;
I cite them as existing coverage, not as a run. The defect fixed in this round is the
GUI wiring, and that one **is** proven by a test that ran.

## Test matrix

| path | coverage |
|---|---|
| normal — the entry offers its choices | `shareStartStopOffersItsChoices`: the built submenu exists, is **enabled**, and has exactly the boolean's two values |
| the setting changes — the entry runs the command | `shareStartStopChoicesSetTheSetting`: `On` flips `link.get_state.start_stop_sync` to true, `Off` back to false, and each run is **one** recorded undo step (`Engine::projectJournal()->undoDepth()` +1) |
| failure — the reported state | with the product line reversed, the same two slots fail at `isEnabled()`/`On != nullptr`; the "no choices" state is what the test names |
| reconfiguration | the same slots run the command twice (on then off); no state is left behind (submenu, `start_stop_sync` false at the end) |
| audio thread | nothing touched: `addCommandChoices` builds a menu on the UI thread; the command's handler only sets a flag on `LinkSyncEngine` (`ControlCommandsLink.cpp:428-445`) |
| platforms | no platform-specific code: `QMenu`, `QAction::trigger`, `QWidget::grab` (Qt 5.15-compatible; the test uses no Qt-6-only API) |

## Regression test

`tests/src/gui/LibraryMenusTest.cpp` (the file that already covers this menu — its
`theSyncMenuOpensTheFollowClockForm` drives a sibling Sync entry):

- `shareStartStopOffersItsChoices()` (`:504`), `shareStartStopChoicesSetTheSetting()`
  (`:519`) — the regression. It triggers the **QAction of the built menu**, not the
  command: `lmms::test::menuAction(&menu, {"Sync", "Share Start and Stop", "On"})` →
  `on->trigger()`.
- `shareStartStopMenuIsRendered()` (`:545`) — the GUI capture harness: opens the shell's
  own Project tools menu (the header button's menu, populated by its `aboutToShow`), then
  Sync, then Share Start and Stop, and renders them (see the artifact below).
- Helpers, each ≤ 8 CCN: `captureDir` (`:187`), `renderWidget` (`:193`),
  `ShellChoices`/`openShellChoices` (`:210-243`), `closeMenus` (`:252`).
- No skip, no sleep, no wall clock: `processEvents()` only, and every assertion is on a
  value the command wrote (`link.get_state`) or on the menu's own state.

## Commands and exit codes (`/home/kruzzzzy/.config/kads/zene/state/runs/5089.r2/logs`)

```sh
cmake --build build --target LibraryMenusTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?          # EXIT=0
cd build/tests && QT_QPA_PLATFORM=offscreen ./LibraryMenusTest shareStartStopOffersItsChoices \
    shareStartStopChoicesSetTheSetting > logs/test-1-red.log 2>&1; echo EXIT=$?                  # EXIT=2  RED
#   FAIL!  : ... 'choices->isEnabled()' returned FALSE. (Share Start and Stop is disabled: the
#            argument it is built from is not in the command's schema)
#   FAIL!  : ... 'on != nullptr' returned FALSE. (the Share Start and Stop submenu offers no On entry)
cmake --build build --target LibraryMenusTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?          # EXIT=0  (fix applied)
cd build/tests && QT_QPA_PLATFORM=offscreen ./LibraryMenusTest shareStartStopOffersItsChoices \
    shareStartStopChoicesSetTheSetting > logs/test-2-green.log 2>&1; echo EXIT=$?                # EXIT=0  GREEN

# 4b - the product change reversed, then restored
git diff -- src/gui/LibraryCommandMenus.cpp > logs/fix.patch; echo EXIT=$?                       # DIFF_EXIT=0
git apply -R logs/fix.patch; echo EXIT=$?                                                       # REVERSE_EXIT=0
cmake --build build --target LibraryMenusTest -j4 > logs/build-4-reversed.log 2>&1; echo EXIT=$? # EXIT=0  (built)
cd build/tests && QT_QPA_PLATFORM=offscreen ./LibraryMenusTest shareStartStopOffersItsChoices \
    shareStartStopChoicesSetTheSetting > logs/test-5-red-reversed.log 2>&1; echo EXIT=$?         # EXIT=2  RED
git apply logs/fix.patch; echo EXIT=$?                                                          # RESTORE_EXIT=0
cmake --build build --target LibraryMenusTest -j4 > logs/build-5-restored.log 2>&1; echo EXIT=$? # EXIT=0
cd build/tests && QT_QPA_PLATFORM=offscreen ./LibraryMenusTest shareStartStopOffersItsChoices \
    shareStartStopChoicesSetTheSetting > logs/test-6-green-restored.log 2>&1; echo EXIT=$?       # EXIT=0  GREEN

# the GUI harness (its own run, PNGs to the log folder)
cd build/tests && QT_QPA_PLATFORM=offscreen \
  QWEN_CAPTURE_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/5089.r2/logs/captures \
  ./LibraryMenusTest shareStartStopMenuIsRendered > logs/test-3-capture.log 2>&1; echo EXIT=$?   # EXIT=0

# the whole family, both before and after the reverse/restore cycle
cd build/tests && ctest -R '^LibraryMenusTest$' --output-on-failure > logs/test-4-family.log 2>&1; echo EXIT=$?     # EXIT=0
cd build/tests && ctest -R '^LibraryMenusTest$' --output-on-failure > logs/test-7-family-final.log 2>&1; echo EXIT=$? # EXIT=0

python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?  # EXIT=0, 8/8 PASS
```

## GUI artifact

The harness run above (`logs/test-3-capture.log`, EXIT=0) wrote, in the log folder's
`captures/` — the state each shows is the state the fix creates:

| file | what it shows |
|---|---|
| `sync-submenu.png` | the shell's **Sync** submenu with "Share Start and Stop" a live entry among its siblings (it was greyed out before) |
| `share-start-stop-choices.png` | the **Share Start and Stop** submenu open with **On** and **Off** (it was empty and disabled before) |
| `project-tools-sync.png` | the real main window the menus belong to (menu bar, transport, arranger, note editor) |

I opened all three: the submenu image reads `On` / `Off`; the Sync image lists "Sync with
Other Apps", "Share Start and Stop", "Session Tempo…", "Quantum…", "Session Status", "Link
Audio Stream", "Link Audio Peer…", "Link Audio Status", "Send MIDI Clock…", "Follow MIDI
Clock…", "Clock Status". The two popups are rendered with the product's
`window.screenshot` command when the platform reports them as the active window and with
their own `QWidget::grab()` otherwise — a `QMenu` popup is a top-level window of its own and
the offscreen platform never makes it active — which `renderWidget()` records; the main
window always goes through `window.screenshot`.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it."**
   Yes, the same two slots, same command: RED `logs/test-1-red.log` **EXIT=2** (before the
   fix) and `logs/test-5-red-reversed.log` **EXIT=2** (product line reversed by
   `git apply -R logs/fix.patch`, rebuilt, `build-4-reversed.log` EXIT=0); GREEN
   `logs/test-2-green.log` **EXIT=0** and `logs/test-6-green-restored.log` **EXIT=0**
   (restored by `git apply logs/fix.patch`, `build-5-restored.log` EXIT=0). The red run
   fails on the reported behaviour (`isEnabled()` false, no `On` entry), never on a build
   error.
2. **"The test is deterministic."** No sleep, no wall clock, no network: it builds the menu
   in-process, triggers the `QAction`, and reads back `link.get_state` and
   `Engine::projectJournal()->undoDepth()`. Only `QCoreApplication::processEvents()`
   pumps the event loop, and the two assertions that matter are value comparisons.
3. **"The fix is at the cause and complete: every caller and sibling checked."** The cause
   is the argument name; it is now the command's own (`start_stop_sync`). Siblings: the two
   other `addCommandChoices` entries of the same Sync menu keep `enabled`, which is what
   their commands declare; `link.set_start_stop_sync` is reached from exactly this one
   entry, and its schema (`ControlCommandsLink.cpp:399-401`) and handler (`:428-445`) are
   unchanged. No header changed, so no other target needed a rebuild beyond the two the
   logs show.
4. **"No collateral damage."** One product line plus a comment (`git diff --stat`: 1 file,
   5 lines); no command, schema, saved file, config key, undo semantics or gate changed;
   the whole `LibraryMenusTest` file passes before and after the cycle
   (`logs/test-4-family.log`, `logs/test-7-family-final.log`, both EXIT=0), including its
   existing Sync-menu test.
5. **"ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract."**
   The verdict is now FIXED, not a not-real closure: the GUI defect was real and is fixed
   (`src/gui/LibraryCommandMenus.cpp:212`). For the model half, which remains intended
   behaviour, the contract is `docs/LINK-SYNC.md:178-180` against the code at
   `src/core/LinkSync.cpp:325-368`, with the acting backend at
   `src/core/AbletonLinkBridge.cpp:202-209` and its contract at `docs/LINK-SYNC.md:138-144`.
6. **Undo, commands and realtime.** The menu entry runs the registered command, so one
   click is one undo step and the test asserts the depth moves by exactly one; no control
   command was added or changed (the `ControlCommandsSnapshot` canary is untouched); the
   change is UI-thread menu construction, nothing on the audio thread allocates, locks,
   waits or logs.

## Other findings (seen, not fixed here)

- **Other `addCommandChoices`/`choices(...)` entries could carry the same stale key.** The
  class of defect — a menu key that is not in the command's schema — is only visible at
  runtime as a dead submenu. A narrowly scoped follow-up would be a gate (or a
  `ControlCommandsSnapshot`-driven check) that cross-references every
  `addCommandChoices(menu, label, id, key, ...)`/`choices(menu, label, id, key, ...)` call
  with `id`'s `args.properties`; I did not add it, and I checked only this menu's three
  entries by hand (two are correct, the fixed one was not).
- **A build without the Ableton Link library advertises a toggle that does nothing.** The
  fallback keeps `start_stop_sync` a declaration (`docs/LINK-SYNC.md:178-180`); the same
  menu entry now works there too, but only announces the flag. Making the fallback act is
  a feature (it needs a session-ordered play state on the announcement wire), not a fix.
- **This host cannot carry the live Link proofs.** `host_multicast_loopback()` returns
  `(False, -1, '')` on three consecutive calls, so `ControlLinkInterop` exits 77 and
  `AbletonLinkInteropTest`'s session slots skip; interfaces are otherwise fine
  (`enp130s0 … MULTICAST,UP`). Environmental, outside this unit.
- **`AbletonLinkInteropTest`'s multicast guard reads as a proof when it is a skip.** Its
  `initTestCase` probe records the transport's reason ("not started (link.set_enabled
  starts it)") as "the host did not deliver", and `QSKIP` inside the `joinSession()` helper
  only returns from that helper, so each slot prints `FAIL!` lines while Qt counts it
  skipped and ctest prints "Passed".
- **`tests/control-link-sync.py:14-16` is stale**: its docstring still says the Ableton
  Link library "is not vendored in this build".
