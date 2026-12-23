FIXED

# Cluster new-p9-421-port: "Port: Record-button state may not follow recording changes from commands"

## Verdict and evidence

REAL, on the editor/shortcut path (the command path named in the finding was already sound):

- `transport.record` refuses while playing (`src/core/ControlCommandsTransport.cpp:177-181`, "the
  song is already playing; stop it before recording"), and from a stopped transport it reaches
  `Song::playAndRecord()` -> `startSongPlayback(true)`, which emits `playbackStateChanged` - the
  signal the shell header already syncs on.
- The uncovered path is `Song::record()`: before this fix `src/core/Song.cpp:1221-1226` set
  `m_recording = true` and `m_recordLatched = true` and emitted nothing. Its production caller is
  the song editor's Record action, `SongEditorWindow::record()` (`src/gui/editors/SongEditor.cpp:1159-1164`),
  which can run while playback is active. The header synced only on its own clicks and on
  `playbackStateChanged` (`src/gui/shell/ShellChrome.cpp:234-236` before the fix), with
  `syncTransport()` reading `isPlaying() && isRecording()` (`ShellChrome.cpp:445`, unchanged). So
  pressing the editor's Record mid-playback switched recording on while the header's Record button
  kept its old unchecked state.
- Emitting `playbackStateChanged` from `Song::record()` was rejected: its listeners include
  `SampleClip`'s transport reset on a DirectConnection (see the comment in `startSongPlayback`,
  `src/core/Song.cpp:1193-1199`) and `LfoController`'s phase reset. A dedicated signal has none of
  that collateral.

## Fix

- `include/Song.h:1114-1117`: new `recordingStateChanged()` signal beside `playbackStateChanged`.
- `src/core/Song.cpp:1214,1228,1448,2064`: emit it at every post-construction `m_recording`
  mutation site, so the signal contract holds for all siblings: `startSongPlayback` (line 1214,
  beside the existing `playbackStateChanged` emit), `record()` (line 1228, the reported path),
  `stop()` (line 1448, beside its existing emits), and `clearProject()` (line 2064, the remaining
  mutation site; the constructor initialises before any listener exists).
- `src/gui/shell/ShellChrome.cpp:236-237`: `ShellHeader` also connects
  `Song::recordingStateChanged` to `syncTransport`. The sync formula and the button's own queued
  click syncs are unchanged; `syncTransport` is idempotent, so the double notification on
  play/stop paths is harmless.
- `tests/upstream-modifications.txt`: registration entries for `include/Song.h` and
  `src/core/Song.cpp` with this cluster's reason (same commit).

No control command was added (the snapshot canary is untouched). No audio-thread code changed:
the emits sit in control-thread slots that already emit `playbackStateChanged`, and the only new
listener is a GUI slot. The recording flag is not persisted, so old projects load and save
exactly as before.

## Regression test

`ShellHomesTest::theRecordButtonFollowsRecordingWhilePlaying`
(`tests/src/gui/ShellHomesTest.cpp:725`): builds the real `Shell`/`ShellHeader`, starts plain
playback (`playSong()`: Play checked, Record unchecked), then calls `Song::record()` while
playing - asserting via `QSignalSpy` that `playbackStateChanged` count stays 0 (playback itself
did not change), `isRecording()` is true, and the header Record button is checked. Finally
`stop()` leaves both unchecked. No sleeps, waits or wall-clock: the header connection is direct,
so the assertion is synchronous. With `QWEN_CAPTURE_DIR` set the test also renders the shell in
the recording-while-playing state; without it, it captures nothing.

State sequence driven: stopped -> playing-not-recording -> playing-recording (via
`Song::record()`) -> stopped.

## Test matrix

- Normal path: plain play, then `Song::record()` mid-playback switches the flag and the header
  Record button checks; `stop()` clears both. Covered by the regression test.
- Failure/refusal path: `transport.record` while already playing remains refused
  (`ControlCommandsTransport.cpp:177-181`), unchanged; a latched Record while stopped still shows
  unchecked until Play starts the pass (`syncTransport` formula unchanged by design).
- Exhaustion/reconfiguration: no bounded resource or configuration is involved; the state is one
  boolean flag and its notification.
- Audio thread: no audio-thread function or per-period path changed; the emits are in
  control-thread transport slots and the new listener is a GUI slot.
- Platform build: uses existing Qt signal/slot and `QSignalSpy`/`QToolButton` APIs available on
  Qt 5.15 and Qt 6, no Qt-6-only API and no platform-specific code.

## Commands and EXIT codes (logs in the run's log folder)

RED (test added before the fix):
- `cmake --build build --target ShellHomesTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs/build-1.log 2>&1` - EXIT=0
- `ctest -R ShellHomesTest --output-on-failure` from `build/tests` >
  `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs/test-1.log 2>&1` - EXIT=8;
  sole failure: `'record->isChecked()' returned FALSE` in the new test (25 passed, 1 failed).

GREEN (fix applied):
- `cmake --build build --target ShellHomesTest zene -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs/build-2.log 2>&1` - EXIT=0
- `QWEN_CAPTURE_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs ctest -R ShellHomesTest --output-on-failure` from `build/tests` >
  `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs/test-2.log 2>&1` - EXIT=0

4b proof (product patch reversed and re-applied):
- `git diff -- include/Song.h src/core/Song.cpp src/gui/shell/ShellChrome.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs/fix.patch` - EXIT=0
- `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs/fix.patch` - EXIT=0
- rebuild `cmake --build build --target ShellHomesTest -j4 > .../logs/build-3.log 2>&1` - EXIT=0
- `ctest -R ShellHomesTest --output-on-failure` from `build/tests` > `.../logs/test-3.log 2>&1` - EXIT=8 (FAIL without fix)
- `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs/fix.patch` - EXIT=0
- rebuild `cmake --build build --target ShellHomesTest zene RecordingRealtimeTest TapTempoTest -j4 > .../logs/build-4.log 2>&1` - EXIT=0
- `QWEN_CAPTURE_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs ctest -R ShellHomesTest --output-on-failure -V` from `build/tests` > `.../logs/test-4.log 2>&1` - EXIT=0
  (QINFO: `captured .../record-button-recording.png window.screenshot ok: false` - the command
  needs a `MainWindow`, which this manual-shell test lacks, so the shell's own `grab()` saved the
  PNG, the recorded fallback. The control socket has no widget-click verb, so the in-process drive
  is the available harness for this trigger; the interaction driven is the real `Song::record()`
  slot the editor's Record action calls.)

Sibling tests (record latch / tap-tempo paths through the mutated functions):
- Already rebuilt in `logs/build-4.log` (EXIT=0).
- `ctest -R 'RecordingRealtimeTest|TapTempoTest' --output-on-failure` from `build/tests` >
  `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs/test-5.log 2>&1` - EXIT=0
  (2/2 passed).

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-421-port > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs/gates-1.log 2>&1` - EXIT=0, `RESULT: PASS` (all 8 rows PASS, including complexity and file-length "no new item in your files").

Screenshot: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-421-port.r2/logs/record-button-recording.png`
(sha256 `58c41ade587e965529c24039ed45f9197b597761ada7b2dabbf3ef511b159f90`, regenerated by
the final GREEN run `test-4.log`). I opened it: the header Play button shows its checked accent
outline and the Record button shows its checked fill tile, while Stop (unchecked) has no fill -
the state the finding describes, reached by the mid-playback `Song::record()` drive. Record Left
reads `228h 58m`, confirming the recording pass is active.

## Self-check

- **Regression test fails with product change reverted and passes with it:** yes. Reverse patch
  run `test-3.log` EXIT=8 (`'record->isChecked()' returned FALSE`); restored run `test-4.log`
  EXIT=0 (26 passed, 0 failed). Initial RED run `test-1.log` also EXIT=8.
- **Deterministic:** yes. No sleeps, waits or wall-clock: fixed signal/state assertions, direct
  (synchronous) signal delivery, `QSignalSpy` count, and a `QSignalSpy`/`QToolButton` state check.
  The screenshot branch only runs when `QWEN_CAPTURE_DIR` is set.
- **Fix at the cause and complete; callers and siblings checked:** every post-construction
  `m_recording` writer in `src/core/Song.cpp` was checked (constructor line 159, `startSongPlayback`
  lines 1186/1203, `record` line 1223, `stop` line 1378, `clearProject` line 2058) and notified:
  emits at lines 1214, 1228, 1448 and 2064. The only production caller of `Song::record()` is
  `SongEditorWindow::record()` (`src/gui/editors/SongEditor.cpp:1159-1164`); `transport.record`
  and the header button's own click path keep working through the pre-existing
  `playbackStateChanged` and queued click syncs. `ShellHeader::syncTransport` remains the single
  sync implementation for Play and Record.
- **No collateral damage:** `playbackStateChanged` listeners (sample clips, LFO phase, MIDI-take
  recorder, Link follower, announcements) receive exactly what they received before. The
  recording flag is not persisted in project files, so saved data is unchanged. `syncTransport`'s
  formula is unchanged, including latched-while-stopped showing unchecked by design.
- **ALREADY-FIXED/FALSE-POSITIVE evidence:** not applicable (verdict FIXED).
- **Undo/commands:** no new control command, no journal or undo behaviour change; the
  `transport.record` refusal contract and commands snapshot are untouched.
- **Realtime:** no audio-thread path touched. New emits are in control-thread transport slots
  that already emit `playbackStateChanged`; the only new listener is a GUI slot. Nothing
  allocates, locks, waits or logs per period.
- **Registration:** `include/Song.h` and `src/core/Song.cpp` entries added to
  `tests/upstream-modifications.txt` (file still ends with a newline); `ShellChrome.cpp` was
  already a fork-new source. No new product file, so no `fork-sources.txt` change.
- **GUI harness:** `QWEN_CAPTURE_DIR=... ctest -R ShellHomesTest --output-on-failure -V` from
  `build/tests`, EXIT=0 (`logs/test-4.log`), screenshot captured and verified above. `window.screenshot`
  returned ok:false because this manual shell has no `MainWindow`; the shell's own `grab()` saved
  the PNG as recorded in `logs/test-4.log`.

## Other findings

- Code-read only (not executed, not pursued here): `Song::stop()` sets `m_recording = true`
  (`src/core/Song.cpp:1378`), and `startSongPlayback()` clears it before a possible internal
  `stop()` but only re-sets it when recording/latched - so a plain-play restart while already
  playing may leave `isRecording()` true. That is a pre-existing quirk outside this finding's
  scope; the header now at least follows whatever the flag says.
- `syncTransport()` requires `isPlaying()` for the Record button to show checked, so a latched
  Record press while stopped (editor Record, then Play) shows unchecked until Play starts the
  pass. Preserved deliberately - changing that would be a behaviour change beyond the finding.
