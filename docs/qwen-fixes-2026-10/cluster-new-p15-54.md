FIXED

# Cluster new-p15-54: track destruction retires device cards after their devices are gone

## Verdict and finding

REAL, fixed. `DevicePanel::watch()` connected to `QObject::destroyed` on the selected track and on
its instrument. `QObject::destroyed` fires from `~QObject`, after every derived destructor body and
member has been torn down, so at that point the instrument (and, for the track, its derived members)
are already gone. The cards it then retired - `dropCards()` / `dropInstrumentCards()` ->
`retire()` -> `DeviceCard::closeEditor()` (`src/gui/shell/DevicePanel.cpp:206-214`, closeEditor is
the first thing retire does, line 210) - were closed against dead devices, and `DeviceCard::Spec`
holds raw `Effect*` / `InstrumentTrack*` pointers (`include/DevicePanel.h:79-81`).

## Evidence in the tree (before the fix)

- `src/gui/shell/DevicePanel.cpp:290` (pre-fix) - `connect(track, &QObject::destroyed, ... dropCards())`.
- `src/gui/shell/DevicePanel.cpp:297` (pre-fix) - `connect(instrument->instrument(), &QObject::destroyed, ... dropInstrumentCards())`.
- `src/tracks/InstrumentTrack.cpp:216-237` - `~InstrumentTrack()` ends in `destroyInstrument()` (`:236`).
- `src/tracks/InstrumentTrack.cpp:252-258` - `destroyInstrument()` is the one place an instrument is
  deleted: it emits `Instrument::aboutToBeDestroyed()` (`:255`, declared at `include/Instrument.h:294-296`)
  and only then `delete m_instrument` (`:256`). So a pre-destruction signal exists and was not used.
- `src/core/Track.cpp:445-474` - `~Track()` emits `destroyedTrack()` (`:465`, declared at
  `include/Track.h:657`) before deleting the clips (`:467-470`): earlier than `QObject::destroyed`,
  and the signal `TrackView` and `ShellSelection` already use for a dying track.
- Sibling already correct: `src/core/EffectChain.cpp:543-572` - `clear()` emits `aboutToClear()`
  (`:554`) before deleting any effect (`:567-572`), `~EffectChain()` calls `clear()`
  (`src/core/EffectChain.cpp:150-153`), and `watchChain()` already retired fx cards on it
  (`src/gui/shell/DevicePanel.cpp:275`). Effect removal likewise signals `dataChanged()` before the
  caller deletes the device (`src/core/EffectChain.cpp:309-346`), handled at `DevicePanel.cpp:274`.
  So the fx half was already pre-destruction; the instrument half and the track fallback were not.

## The fix

`src/gui/shell/DevicePanel.cpp:290-307` (`DevicePanel::watch()`), signal connections only:

- Track: `QObject::destroyed` -> `Track::destroyedTrack`. At that point a track's own devices are
  already retired by their own pre-signals; what remains in the row is the selected track's mixer
  channel cards, whose effects live on the channel and are alive.
- Instrument: `QObject::destroyed` -> `Instrument::aboutToBeDestroyed`. `destroyInstrument()`
  emits it before deleting the instrument, while the instrument and the models its card draws are
  alive; `~Instrument()` emits it again on the way out (`src/core/Instrument.cpp:77-83`), and
  dropping twice is a no-op the second time (the retired card is already out of the row layout).

Kept, deliberately: `retire()` still hides/removes the card at once and `deleteLater()`s it
(`DevicePanel.cpp:208-213`) - a retirement can come from a click on the card's own button, so the
widget cannot be destroyed synchronously inside its own signal. Hidden cards are not in the row,
and `poll()`/`describe()` only touch cards in the row (`DevicePanel.cpp:502-506`;
the rows-only guard at the poll site is unchanged). No header change, no new command, no save-format
or undo change, nothing on the audio thread (all three signals are control/GUI-thread).

Siblings checked: fx on the track's chain (`aboutToClear`, `dataChanged` - unchanged, already
pre-deletion), fx on a mixer channel / parallel rack chains (`watchChain` per chain, unchanged),
instrument replacement (`InstrumentTrack::instrumentChanged` at `DevicePanel.cpp:299` still drops
and rebuilds; the new pre-signal drop is idempotent with it), leftover-card retirement in
`rebuild()` (unchanged), and `ShellSelection`'s own `destroyedTrack()` handling (now the same
signal and moment as the panel's fallback).

## Regression test

`tests/src/gui/DevicePanelTest.cpp` - `deletingATrackRetiresItsCardsBeforeItsDevicesGo` (helpers
`shownInstrumentCard` / `shownEffectCard` beside `shownChildren` in the same file): a real
InstrumentTrack with a TripleOscillator instrument and a loaded effect, selected in a shown
`DevicePanel`. Two probes connect to `Instrument::aboutToBeDestroyed` and
`EffectChain::aboutToClear` *after* the panel's own `watch()` connections, then the track is
deleted. A panel retiring on the pre-signal has already hidden its card when a probe runs; a panel
waiting for `QObject::destroyed` still shows it. The test then processes deferred deletes and
asserts both cards are gone and the panel draws nothing.

Deterministic: no sleeps, timers or threads - the seam is direct-connection order at the two
pre-destruction signals, and card visibility is read synchronously inside the probe.

Test matrix covered: normal path (instrument + fx cards retired pre-deletion, panel empty after -
this test and the GUI drive below); failure path (the RED run below: card still shown at
`aboutToBeDestroyed`); reconfiguration (instrument replacement still drops/rebuilds - the
`DevicePanelTest|InstrumentSetupUiTest|RackMenuTest` family, exit 0 below, includes the existing
instrument/card redraw cases); audio thread (no audio-path code touched); platform (Qt 5.15 and
Qt 6 both have `QObject` signals `Track::destroyedTrack` / `Instrument::aboutToBeDestroyed` - no
Qt-6-only API added).

## Commands and exit codes (from this session's logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-54.r1/logs`

| Check | Command (build dir for ctest/binary runs: `build/tests`) | Exit | Result |
|---|---|---:|---|
| RED build | `cmake --build build --target DevicePanelTest -j4 > .../logs/build-1.log 2>&1` | 0 | built |
| RED run | `./DevicePanelTest deletingATrackRetiresItsCardsBeforeItsDevicesGo > .../logs/test-1.log 2>&1` | 1 | FAIL `instrumentGoneWhenAboutToBeDestroyed` returned FALSE (DevicePanelTest.cpp) |
| GREEN build | `cmake --build build --target DevicePanelTest zene -j4 > .../logs/build-2.log 2>&1` | 0 | built |
| GREEN run | `./DevicePanelTest deletingATrackRetiresItsCardsBeforeItsDevicesGo > .../logs/test-2.log 2>&1` | 0 | PASS |
| Family | `ctest -R DevicePanelTest --output-on-failure > .../logs/test-3.log 2>&1` | 0 | 1/1 passed |
| 4b revert | `git diff -- src/gui/shell/DevicePanel.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | product fix reverted, test kept |
| 4b RED build | `cmake --build build --target DevicePanelTest -j4 > .../logs/build-3.log 2>&1` | 0 | built |
| 4b RED run | `./DevicePanelTest deletingATrackRetiresItsCardsBeforeItsDevicesGo > .../logs/test-4.log 2>&1` | 1 | FAIL (same assertion) |
| 4b restore | `git apply .../logs/fix.patch` | 0 | fix re-applied |
| 4b GREEN build | `cmake --build build --target DevicePanelTest zene -j4 > .../logs/build-4.log 2>&1` | 0 | built |
| 4b GREEN run | `./DevicePanelTest deletingATrackRetiresItsCardsBeforeItsDevicesGo > .../logs/test-5.log 2>&1` | 0 | PASS |
| Wider family (first) | `ctest -R "DevicePanelTest\|InstrumentSetupUiTest\|RackMenuTest" --output-on-failure > .../logs/test-6.log 2>&1` | 8 | DevicePanelTest passed; the other two were Not Run (binaries not yet built) |
| Wider build | `cmake --build build --target InstrumentSetupUiTest RackMenuTest -j4 > .../logs/build-5.log 2>&1` | 0 | built |
| Wider family (rerun) | `ctest -R "DevicePanelTest\|InstrumentSetupUiTest\|RackMenuTest" --output-on-failure > .../logs/test-7.log 2>&1` | 0 | 3/3 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1` | 0 | all 8 PASS, complexity/file-length "no new item in your files" |
| GUI drive (first) | `QT_QPA_PLATFORM=offscreen python3 .../logs/gui-drive-p15-54.py <worktree>/build/zene .../logs > .../logs/gui-drive-1.log 2>&1` | 1 | driver flaw found: `track.add` loads no instrument, so only the fx card drew (`cards=['fx-10']`); fixed the driver to load an instrument first |
| GUI drive | same command `> .../logs/gui-drive-2.log 2>&1` | 0 | every check held: inst+fx cards drawn for the selected track, both screenshots rendered, after `track.remove` the panel draws no cards |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-54 > .../logs/submit-check-1.log 2>&1` | see Self-check | recorded in `submit-check-1.log` |

GUI screenshots (real `zene` over the control socket, driver above; the track header's Remove and
`track.remove` are the same delete - `src/gui/tracks/TrackOperationsWidget.cpp:385-388`):

- Before: `logs/device-panel-before-delete.png`, sha256 `2962da7d67f12524082c2fb7c88b3f382f0ab43b501fbedf2ef4165806ea0f09`
  - Devices panel shows the TripleOscillator instrument card for the selected track.
- After deleting the selected track: `logs/device-panel-after-delete.png`, sha256 `2fd8945026e8b898ec33b27326bb3b3192c1f796d9bb6991d8c02a45c1e3112d`
  - The track is gone from the arranger, the Inspector says "Select a track, a clip or a mixer
  channel…", and the Devices panel shows only "Select a track or a mixer channel to see its devices."

## Round 2 addendum: open-editor proof through the real GUI deletion entry

Round 1 was sent back as test-proves-nothing on the GUI evidence: the socket driver deleted the
track with `track.remove` without any editor open, so its screenshots showed only the eventual
empty panel. The product fix is unchanged in round 2; what changed is the proof. (Logs below are
round 2: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-54.r2/logs`.)

New deterministic test `tests/src/gui/PinConnectorTest.cpp:328`
`deletingATrackWithItsDeviceEditorOpenClosesTheEditorWhileItsEffectIsAlive` (helpers at
`:164-208`; the file already boots the real `GuiApplication` via `GuiTestApplication`, defines the
`PinsEffect` test device with an audio-ports model, and already opens this editor by clicking a
card's pins button). The reported workflow, driven through real widgets:

- A selected instrument track routed to a new mixer channel carrying a `PinsEffect`; a shown
  `DevicePanel` draws the channel's effect card beside the track's cards.
- The effect card's own pins button is clicked (`DeviceCard::openPins`, `src/gui/shell/DeviceCard.cpp:422-435`):
  the pin-connector editor window opens, bound to the effect's audio-ports model, and is asserted visible.
- The track is deleted through the track header's own entry point: the operations widget's menu is
  built (`updateMenu`) and its "Remove this track" action triggered (`src/gui/tracks/TrackOperationsWidget.cpp:481-483`
  connects that action to `removeTrack()`; the removal then runs queued through
  `TrackContainerView::deleteTrackView`, `src/gui/tracks/TrackOperationsWidget.cpp:232-242,413`).
- A probe connected after the panel's `watch()` reads synchronous state at `Track::destroyedTrack`:
  the pin editor is already closed, the effect card already gone, and the effect still alive on
  its channel's chain (a `QPointer` to it, found in the chain). After the delete event turns: the
  connector is gone, the channel effect still lives (it outlives the track), and the panel draws
  no cards. Closure of this editor is the panel's own work: only `retire()` -> `closeEditor()`
  closes a card's pin-connector window (`src/gui/shell/DeviceCard.cpp:437-445`).

Negative control (round 2, product fix reverted from `be86a89e2..HEAD` into `fix.patch`):
`git diff be86a89e2 HEAD -- src/gui/shell/DevicePanel.cpp > .../r2/logs/fix.patch && git apply -R .../fix.patch`
exit 0; rebuild exit 0 (`build-11.log`); `PinConnectorTest` focused run exit 1 (`test-14.log`):
`'editorClosedAtDestroyedTrack' returned FALSE. (the pin-connector editor was still open at
destroyedTrack)` at `PinConnectorTest.cpp:391` — after the alive-at-probe assert passed, so the
editor open at the pre-destruction signal is the failure, not a dead device; and `DevicePanelTest`
focused run exit 1 (`test-15.log`, instrument card still shown at aboutToBeDestroyed). Restored
with `git apply` exit 0; rebuild exit 0 (`build-12.log`); the screenshot run below exit 0
(`test-16.log`); family `ctest -R "DevicePanelTest|PinConnectorTest|PluginShortcutsTest"` from
`build/tests` exit 0, 3/3 passed (`test-17.log`). Two earlier round-2 drafts were discarded: one
probing the instrument window at `aboutToBeDestroyed` passed even without the fix, because
`deleteTrackView` deletes the track view (and its window) before the track
(`src/gui/editors/TrackContainerView.cpp:480-485`, `r2/test-1.log`); the next, in
`PluginShortcutsTest.cpp`, pushed that file over the 500-code-line gate (`feature-check-2.log`
exit 1, 538 code lines) and was moved to `PinConnectorTest.cpp`, whose subject this editor is.

Screenshots (captured by the test itself: the open editor via the file's existing
`captureOpenedWindow` under `PINCONNECTOR_SHOT`, the after state via `grabIfRequested` under
`P15_54_AFTER_SHOT`; run command exit 0, `test-16.log`):

- Open editor: `device-editor-open.png`, sha256 `915c6bb78f29df57d241fd8eb512393eda45721cb3971e37889658f5c1e2df35`
  - The pin-connector editor the card's pins button opened: Input 1/2 and Output 1/2 pin matrices.
- After deleting the track through the operations menu: `device-editor-after-delete.png`, sha256
  `c4ab0ec6f069824609b311dd2568e862f2a905e78fe819389f48d9aadcd078aa`
  - Main window with the arranger empty (the deleted track's row gone), the Inspector empty, and
    no pin-connector window. Both images were opened and checked this session. The round-1 socket
    screenshots are superseded as editor proof by these (a socket-driven instance is headless for
    `plugin.editor_open`, so the editor-open workflow is exercised in the real-widget test instead).

Gates (round 2): `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
exit 0, all 8 PASS (`feature-check-3.log` in the r2 folder). Qt 5 / Windows / macOS builds were not
run on this Linux host (unchanged from round 1); the new test uses only signals and widgets already
used by the neighbouring GUI tests.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  RED initial run exit 1 (`test-1.log`); with the fix exit 0 (`test-2.log`); step 4b repeated both
  directions from `fix.patch`: reverted exit 1 (`test-4.log`), restored exit 0 (`test-5.log`).
  Round 2 repeats the negative control for both tests: with the fix reverted, `DevicePanelTest`
  exit 1 (`r2/test-15.log`) and the new open-editor test exit 1 on
  `editorClosedAtDestroyedTrack` (`r2/test-14.log`); restored, the open-editor run exit 0
  (`r2/test-16.log`), family 3/3 exit 0 (`r2/test-17.log`).
- **The test is deterministic.** No wall-clock timing, sleeps or races: same-thread direct signal
  connections; the probes are connected after the panel's `watch()`, so connection order at
  `Instrument::aboutToBeDestroyed` / `EffectChain::aboutToClear` / `Track::destroyedTrack` is the
  seam, and visibility/liveness is read synchronously in the probe. Event turns are explicit
  posted-event flushes (`runEvents()`), no waits. (The round-2 test's one remaining
  `aboutToBeDestroyed` read is the retained `DevicePanelTest` case; the new editor case probes
  only `destroyedTrack`, emitted once.)
- **The fix is at the cause and complete.** The cause was the two `QObject::destroyed` connections
  in `DevicePanel::watch()`; both now use pre-destruction signals (`DevicePanel.cpp:295,306`). Every
  sibling was checked and stays consistent: fx via `EffectChain::aboutToClear`/`dataChanged`
  (`DevicePanel.cpp:274-275`, already pre-deletion - the test's fx probe covers this path),
  instrument replacement via `instrumentChanged` (`:299`, still connected; the new drop is
  idempotent), channel/rack-chain cards via `watchChain` (unchanged), and the `rebuild()`
  leftover retire path (unchanged).
- **No collateral damage.** No project/save format, schema, command or undo step changed; no limit
  or check was added, so no other caller can be rejected by one. Old projects load exactly as
  before (no serialised state touched); the wider GUI family passes (3/3, `test-7.log`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - the verdict is FIXED, and the
  pre-fix lines above (`DevicePanel.cpp:290,297` connecting to `QObject::destroyed`) are the code
  the finding describes.
- **Realtime / undo / commands.** Nothing runs on the audio thread: the changed connections are
  GUI-thread signal slots, and no audio-path function was touched. No control command was added or
  changed (snapshot unmoved), and track deletion remains the one existing undoable delete - this
  change only moves *when the panel retires its cards* inside that delete.
- **Portability.** `Track::destroyedTrack` and `Instrument::aboutToBeDestroyed` are ordinary Qt
  signals present in Qt 5.15 and Qt 6; no Qt-6-only API, no `std::filesystem`, no platform paths.
- **GUI path.** Round 1: a real shown `DevicePanel` and a real track delete, plus socket-drive
  screenshots. Round 2 (the editor proof the reviewer asked for): the new test clicks the effect
  card's real pins button to open its editor, deletes the track through the operations menu's real
  "Remove this track" action, and asserts at `destroyedTrack` that the editor is closed while the
  effect is still alive on its chain; screenshots of the open pin editor and of the post-delete
  main window are in the Round 2 section (sha256s there, images opened and checked, exit 0).

## Files

- `src/gui/shell/DevicePanel.cpp` - pre-destruction connections in `watch()`.
- `tests/src/gui/DevicePanelTest.cpp` - `deletingATrackRetiresItsCardsBeforeItsDevicesGo` plus the
  `shownInstrumentCard`/`shownEffectCard` helpers.
- `tests/src/gui/PinConnectorTest.cpp` - (round 2) `deletingATrackWithItsDeviceEditorOpenClosesTheEditorWhileItsEffectIsAlive`
  plus its `runEvents`/`viewOf`/`effectCardOf`/`removeTrackActionOf`/`grabIfRequested` helpers.
- `docs/qwen-fixes-2026-10/cluster-new-p15-54.md` - this report.
