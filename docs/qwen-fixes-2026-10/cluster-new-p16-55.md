FIXED

# new-p16-55: a renumbered effect can inherit another device's host warning

## Verdict

REAL, now FIXED. The originally reported within-document renumbering no longer occurs (stable monotonic
fx ids, `src/core/Effect.cpp:60`), but the same stale-cache defect recurs across a project reload/reset:
`loadProject` resets the id counter (`ProjectIds::reset()`, `src/core/ProjectIds.cpp:218-224`, called at
`src/core/Song.cpp:2218`) and re-applies the file's stable channel/effect ids
(`MixerChannel::setId(stored)`, `src/core/Mixer.cpp` loadSettings; `Effect::setId`,
`include/Effect.h:140-142`), so a fresh device answers at the same `<target>|fx-<n>` key while the
app-lifetime panel (`new DevicePanel(m_shell)`, `src/gui/MainWindow.cpp:750`) still holds the previous
document's cached warning in `m_hosting` (`include/DevicePanel.h:244`).

## Evidence (this session)

- `src/gui/shell/DevicePanel.cpp:265` — new cards get hosting from the cached map: `card->refreshState(m_hosting)` inside `place()`.
- `src/gui/shell/DevicePanel.cpp:427` — `rebuild()` never touched `m_hosting`, so every card it (re)created inherited the last poll's cache.
- `src/gui/shell/DevicePanel.cpp:492` (now :498) — the cache was refreshed only every 4th 500 ms poll, and `poll()` at :489 (now :495) rebuilds-and-returns on signature change without refreshing first.
- `src/gui/shell/DeviceCardState.cpp:177` — lookup is by string key only: `hostingProblems.value(devicestate::hostingKey(m_spec.target, m_spec.plugin))`; key at `src/gui/shell/DeviceCardState.cpp:80`.
- `src/core/Effect.cpp:60` — `m_id( ProjectIds::allocate() )`; `include/ProjectIds.h:40-44` — handed-out numbers are not reused while the document lives (so within-document renumbering is already prevented).
- `src/core/ProjectIds.cpp:218-224` — `reset()` zeroes the counter; `src/core/Song.cpp:2002` (new project) and `src/core/Song.cpp:2218` (load project) call it.
- `src/gui/MainWindow.cpp:750` — the panel is created once for the app lifetime, so its cache survives the reset.
- `src/core/Mixer.cpp` (`MixerChannel` ctor :446 `m_id( ProjectIds::allocate() )`; `Mixer::clear()` :2687 keeps the master, `clearChannel(0)` :2702) — channels do not recycle the way tracks do on `createNewProject()`; the reload path (file ids re-applied) is the deterministic recurrence, which the regression test drives.

## Fix

`src/gui/shell/DevicePanel.cpp:427-434` — `rebuild()` now refreshes `m_hosting` from the live report
before any card is placed, and resets `m_polls` so the periodic poll does not query twice:

```cpp
m_hosting = devicestate::hostingProblems();
m_polls = 0;
```

`hostingProblems()` is read-only (`oop.get_state` report, `src/gui/shell/DeviceCardState.cpp:82-95`),
and `rebuild()` already precedents a registry report via `signature()` → `modulator.get_state`
(`src/gui/shell/DevicePanel.cpp:479` → now :485). The `hostingKey` wire format is unchanged.
No new control command; no audio-thread code touched (GUI thread only).

## Regression test

`DevicePanelTest::aRebuiltCardDoesNotInheritAStaleHostingWarning`
(`tests/src/gui/DevicePanelTest.cpp`, after `aDeviceWithoutAHostIsNotCalledQuarantined`).
Deterministic, no timers/sleeps/races: the `oop.get_state` handler is swapped (the handler-copy seam
this file already uses for `note.transpose`) to report `client-exited` for the first device; the
panel's first poll caches it; the project is saved and reopened through the real file path
(`project.save` / `project.open`, which resets ids and re-applies the file's stable ids — the
reloaded device answers at the same `<target>|fx-<n>`); the swap then reports healthy
(`in-process`); a synchronous `panel.rebuild()` (no 500 ms poll advanced) must show `hosting == ""`
and no "Crashed" text. Pre-fix it showed `"crashed"`.

Commands and EXIT codes (all build/test output in the run log folder, unpiped):

| step | command | EXIT |
|---|---|---:|
| RED build (test only) | `cmake --build build --target DevicePanelTest -j4 > .../logs/build-2-red.log 2>&1` | 0 |
| RED run (no fix) | `./DevicePanelTest aRebuiltCardDoesNotInheritAStaleHostingWarning > .../logs/test-2-red.log 2>&1` | 1 |
| GREEN build | `cmake --build build --target DevicePanelTest -j4 > .../logs/build-3-green.log 2>&1` | 0 |
| GREEN run | `./DevicePanelTest aRebuiltCardDoesNotInheritAStaleHostingWarning > .../logs/test-3-green.log 2>&1` | 0 |
| Family (full test binary via ctest) | `ctest -R DevicePanelTest --output-on-failure > .../logs/test-4-family.log 2>&1` | 0 |
| 4b reverse patch | `git diff -- src/gui/shell/DevicePanel.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 |
| 4b rebuild (no fix) | `cmake --build build --target DevicePanelTest -j4 > .../logs/build-4-nofix.log 2>&1` | 0 |
| 4b run (no fix, must FAIL) | `./DevicePanelTest aRebuiltCardDoesNotInheritAStaleHostingWarning > .../logs/test-5-nofix-red.log 2>&1` | 1 |
| 4b restore patch | `git apply .../logs/fix.patch` | 0 |
| 4b rebuild (restored) | `cmake --build build --target DevicePanelTest -j4 > .../logs/build-5-restored.log 2>&1` | 0 |
| 4b run (restored, must PASS) | `./DevicePanelTest aRebuiltCardDoesNotInheritAStaleHostingWarning > .../logs/test-6-restored-green.log 2>&1` | 0 |
| `zene` rebuild | `cmake --build build --target zene -j4 > .../logs/build-6-zene.log 2>&1` | 0 |
| GUI proof (control socket driver) | `python3 .../tmp/gui_proof.py > .../logs/gui-proof.log 2>&1` | 0 |
| Gates | `python3 .../qwen/feature_check.py <worktree> > .../logs/feature-check.log 2>&1` | 0 |
| r2 Zyn build | `cmake --build build --target zynaddsubfx RemoteZynAddSubFx -j4 > .../logs/build-1-zyn.log 2>&1` | 0 |
| r2 GUI proof (real crash) | `python3 .../tmp/gui_proof_r2.py > .../logs/gui-proof-r2.log 2>&1` | 0 |
| r2 GREEN single | `./DevicePanelTest aRebuiltCardDoesNotInheritAStaleHostingWarning > .../logs/test-1-green-single.log 2>&1` | 0 |
| r2 family | `ctest -R DevicePanelTest --output-on-failure > .../logs/test-2-family.log 2>&1` | 0 |
| r2 4b no-fix run | `./DevicePanelTest aRebuiltCardDoesNotInheritAStaleHostingWarning > .../logs/test-3-nofix-red.log 2>&1` | 1 |
| r2 4b restored run | `./DevicePanelTest aRebuiltCardDoesNotInheritAStaleHostingWarning > .../logs/test-4-restored-green.log 2>&1` | 0 |
| r2 gates | `python3 .../qwen/feature_check.py <worktree> > .../logs/feature-check.log 2>&1` | 0 |

RED failure (logs/test-2-red.log and logs/test-5-nofix-red.log):
`FAIL! ... Compared values are not the same — Actual (hosting): "crashed", Expected: ""` at
DevicePanelTest.cpp:1550. GREEN: `Totals: 3 passed, 0 failed` (logs/test-3-green.log);
family: `100% tests passed out of 1` (logs/test-4-family.log).
Round-2 re-verification (r2 logs): no-fix `Totals: 2 passed, 1 failed` with the same
`Actual: "crashed"` assertion (test-3-nofix-red.log, EXIT=1); restored `Totals: 3 passed, 0 failed`
(test-4-restored-green.log, EXIT=0); family `100% tests passed out of 1` (test-2-family.log, EXIT=0).

## GUI proof

Round 1 drove only a healthy Amplifier after reload, without establishing the cached warning —
the reviewer correctly sent that back as test-proves-nothing. Round 2 drives the real transition
on the real `zene` binary over its control socket (`tests/control_socket_harness.py`,
`gui_proof_r2.py`):

1. `track.add {instrument: zynaddsubfx}` → `trk-9`.
2. `oop.set_mode {target: trk-9, plugin: inst, mode: separate-process}` → real
   `RemoteZynAddSubFx` client pid 9830 (`client_process_id` in the reply).
3. SIGKILL that pid → `oop.get_state` reports `client-exited` (`crashes: 1`, exit code 9).
4. `window.select {track: trk-9}` → card `state.hosting == "crashed"`,
   text `"Crashed - restart it from Hosting"`; screenshot
   `logs/gui-proof-new-p16-55-crashed-before.png`
   (sha256 `55ca7034de3277881c540dc6f1a029f3ff6b03419af000af74d5a70b29c0d5d2`, opened and checked:
   ZynAddSubFX card shows the crashed warning).
5. `project.save` + `project.open` (ids reset, file ids re-applied: same `trk-9|inst` key).
6. `window.select` again immediately (before any 500 ms poll refresh) → rebuilt card
   `state.hosting == ""`, text `""`; screenshot
   `logs/gui-proof-new-p16-55-healthy-after.png`
   (sha256 `ce31b5b5c2c10811df42d1ffbc24a0922c0159a68773167dded4824279f7eb49`, opened and checked:
   same card, no warning line).

Driver command (in `note` of the proof manifest): `python3 /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-55.r2/tmp/gui_proof_r2.py > /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-55.r2/logs/gui-proof-r2.log 2>&1` — EXIT=0.
The round-1 healthy-only capture (`logs/gui-proof-new-p16-55.png` in the r1 log folder) is superseded by the pair above.

## Registration

- `src/gui/shell/DevicePanel.cpp` is already listed in `tests/fork-sources.txt`.
- `tests/src/gui/DevicePanelTest.cpp` gained one line in `tests/upstream-modifications.txt` (new-p16-55 reason); the file ends with a newline. Both in the same commit.
- Gates: `feature_check.py` RESULT PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) — logs/feature-check.log, EXIT=0.

## Self-check

- **Regression test FAILS without the fix and PASSES with it:** yes — RED EXIT=1 at `hosting == "crashed"` (logs/test-2-red.log), GREEN EXIT=0 (logs/test-3-green.log); 4b reverse-patch run EXIT=1 (logs/test-5-nofix-red.log), restored EXIT=0 (logs/test-6-restored-green.log). Other tests in the `ctest -R DevicePanelTest` family pass (logs/test-4-family.log, `100% tests passed out of 1`).
- **Deterministic, no wall-clock timing/sleeps/races:** the test injects hosting states by swapping the registered `oop.get_state` handler (the seam already used in this file at the `note.transpose` test) and drives the reload synchronously; no `QTest::qWait`, no timer advancement. The 4-step poll cadence is bypassed by calling the public `panel.rebuild()` directly.
- **Fix at the cause and complete:** `rebuild()` is the choke point every card goes through (`place()` at DevicePanel.cpp:265); refreshing `m_hosting` there covers effect cards and instrument cards (same keyspace, `plugin="inst"` at :324) and every rebuild trigger (selection change, chain `dataChanged`, `aboutToClear`, `poll()` signature change, `openGenericEditor`). Siblings checked: `poll()` (:483-499) still refreshes every 4th beat and now starts from a fresh cache after any rebuild; `EffectHostingMenu` queries `oop.get_state` live (`hostingStateOf`, tests/src/gui/EffectHostingMenuTest.cpp:79-92) and is consistent with the refreshed value; `ControlCommandsDrumRack.cpp:100/126` reused ids are harmless because rebuild re-reads. The `hostingKey` format is unchanged.
- **No collateral damage:** old projects load as before (the test itself saves and reopens a project through `project.save`/`project.open`, EXIT ok); no limit or check was added; behaviour outside the stale-warning window is unchanged (the periodic 4-beat poll cadence is preserved via the `m_polls` reset).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — verdict is FIXED. (The within-document half of the original finding was already closed by stable ids: `src/core/Effect.cpp:60`, `include/ProjectIds.h:40-44`; the cross-reload half above is what this fix closes.)

Realtime/undo/commands: nothing on the audio thread (GUI-thread `rebuild()` only, read-only registry
report); no undo-stack involvement; no control commands added or changed. Local TSan does not run on
this box; the change is GUI-thread-only with no shared state beyond the panel's own cache, so no race
is introduced by construction.

## Other findings

None noticed in scope.
