FALSE-POSITIVE

# Cluster new-p17-224: audio-device failure status "stale after a successful switch"

The finding says that after startup falls back to Dummy, "the user selects a working device through
`setAudioDevice()`" and the status still reports the old failure. No such path exists on this branch.

## Evidence (file:line)

- `src/core/AudioEngine.cpp:1422-1432` `AudioEngine::setAudioDevice(AudioDevice*, bool)`. It stops
  processing, swaps `m_audioDev`, emits two signals and optionally restarts. It never sets
  `m_audioDevName` or `m_audioDevRequestName` either, so it is not a "select a device" operation. It is a
  swap-in-a-temporary-device primitive.
- Product callers of `setAudioDevice` (searched `src/` and `include/` for `setAudioDevice`,
  `storeAudioDevice` and `restoreAudioDevice`):
  - `src/core/ProjectRenderer.cpp:268`: the only caller. It installs the export file device
    (`m_fileDev`) for an offline render.
  - `src/core/RenderManager.cpp:45` calls `storeAudioDevice()` and `:50` calls `restoreAudioDevice()`.
    The previous device (the Dummy fallback) is put back when the export ends
    (`AudioEngine.cpp:1448-1461`).
  - Every other caller is a test (`tests/src/core/Surround*Test.cpp`, `Wide*Test.cpp`).
- There is no runtime user-facing device switch. `audio.device_set`
  (`src/core/ControlCommandsSettings.cpp:345-376`) only writes `audioengine/audiodev` to the config and
  answers `applied:"next_start"`, `restart_required:true`, `live_switch:false`. The device is only
  opened by `initDevices()` -> `tryAudioDevices()` (`AudioEngine.cpp:808`), which is the path that already
  clears `m_audioDevStartFailed` and `m_audioDevStartReason` (`AudioEngine.cpp:2163,2170`) and sets
  them on fallback (`:2297-2307`). A new startup after the user fixes the device therefore reports clean
  status.
- Applying the suggested fix would introduce a bug. During an export, `setAudioDevice(m_fileDev)` is
  explicitly supplied. If it cleared the failure fields, then after `restoreAudioDevice()` puts the Dummy
  fallback back, `audioDevStartFailed()` would be false while the engine is still running on Dummy.
  That would hide the real failure from `control.ping`, `ControlRegistry.cpp:211` and
  `MainWindow.cpp:691-696`. The temporary export device is not the user's selected device, so the
  failure state must survive it.

## Commands run

No product code was changed, so there is no red/green test and no build or test command was run in this
session. The investigation was fff searches and line-range reads only.

## Self-check

- Regression test red/green: not applicable. The verdict is FALSE-POSITIVE and no product code changed.
  The proof manifest carries `code-reference` artifacts.
- Determinism: not applicable, because no test was added.
- Fix at cause, callers and siblings: no fix was made. I checked every caller of `setAudioDevice`,
  `storeAudioDevice` and `restoreAudioDevice` (see above).
- Collateral damage: none. The commit adds this report only.
- Realtime, undo and commands: nothing changed. No command was added.
- `src/core/AudioEngine*` was not touched, so no state-sequence artifact applies.

Delegation: none. No build or test was needed for a FALSE-POSITIVE verdict. The diagnosis was three
searches and four short reads, which was less work than writing a delegation brief.

## Other findings

- None.
