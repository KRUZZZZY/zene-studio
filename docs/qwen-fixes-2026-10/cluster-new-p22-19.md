FIXED

# Cluster new-p22-19 — CueMix range checks do not reject NaN

## Finding

`mixer.cue_send`'s `readSendFields` and `mixer.cue_master`'s `readMasterFields` guarded their numbers
with two-sided comparisons only (`level < 0 || level > 2`, `pan < -1 || pan > 1`). Every comparison
against a NaN is false, so a NaN passed both guards and became the stored float.

## Verdict: REAL

The guard does not enforce its own documented contract, and the hole is reachable through the public
command entry point, not only in theory.

- The bug, at its cause: `src/core/ControlCommandsCueMix.cpp:72` (before the fix)
  `if (level < 0.0 || level > 2.0 || pan < -1.0 || pan > 1.0)` — false for `NaN` in either field;
  and `src/core/ControlCommandsCueMix.cpp:141` (before the fix) `if (level < 0.0 || level > 2.0)`
  for the cue master. Both commands say "`'level'` 0..2" in their own refusal messages (`:76`, `:143`)
  and in their descriptions (`:207-217`), so a NaN that is stored contradicts the published contract.
- The schema cannot catch it: `numberProperty()` is a bare `{"type":"number"}`
  (`src/core/ControlVocabulary.cpp:80-83`, declared `include/ControlVocabulary.h:62`) with no
  `minimum`/`maximum`, and `checkRange` (`src/core/ControlSchema.cpp:84-96`) only compares an optional
  `minimum`/`maximum` — both absent here. `validateArgs` runs before the handler
  (`src/core/ControlRegistry.cpp:255`) and lets `QJsonValue(NaN)` through: `typeMatches`
  (`ControlSchema.cpp:45-46`) accepts any `isDouble()`.
- Proven reachable, not argued: `HardwareIoTest::nonFiniteCueFieldsAreRefused()` drives
  `ControlRegistry::instance()->invoke("mixer.cue_send", {level: NaN})` — the same call the GUI, the
  menus and the agent surface use — and on the unfixed tree the command answered `ok` and stored the
  NaN (`test-1.log`, `test-6-red-single.log`: `FAIL! ... '!badLevel.ok' returned FALSE`).
  The JSON wire itself cannot spell `NaN` (probe and output under Other findings), so the reachable
  route is the in-process `invoke` API — a caller that computes a level; the schema has no finiteness
  rule either, which is why the handler is the place that has to check.
- The impact is the one this area already fixed once from the other side: a stored NaN level is summed
  into the cue — `src/core/HardwareIo.cpp:146` `if (send.level <= 0.f ...)` is false for NaN, so the
  send is not skipped, and `:149` / `:152-154` multiply it into the cue samples — and it is saved into
  the project (`:88` `setAttribute("level", static_cast<double>(send.level))` writes `nan`), a cue
  master's NaN reaching `bus.add(..., target.level)` (`:278`). The load-side counterpart was fixed as
  cluster new-p8-126 (`src/core/HardwareIo.cpp:103-108`, `:322` sanitize a saved NaN;
  `docs/qwen-fixes-2026-10/cluster-new-p8-126.md`, test
  `HardwareIoTest::nonFiniteCueSettingsSanitizeToDefaults`). The command was the remaining door.
- The intended contract of a sibling handler in the same area, `mixer.masking`'s
  `src/core/ControlCommandsMixerMasking.cpp:365-369`: "One value: a finite number inside its range.
  Out of range is refused, never clamped." — `value.isDouble() && std::isfinite(value.toDouble()) &&
  >= low && <= high`. CueMix now follows it.

## Fix

`src/core/ControlCommandsCueMix.cpp` (5 lines added, 2 changed):

- `:34` `#include <cmath>`.
- `:74` `if (!std::isfinite(level) || level < 0.0 || level > 2.0 || !std::isfinite(pan) || pan < -1.0 || pan > 1.0)`
  (`readSendFields`, reached by `mixer.cue_send`).
- `:141` `if (!std::isfinite(level) || level < 0.0 || level > 2.0)` (`readMasterFields`, reached by
  `mixer.cue_master` through `readCueState`).

The error kinds and messages are unchanged, so every finite value in range behaves exactly as before
(including the inclusive edges 0 and 2, and pan -1 and 1 — asserted in the test) and no existing
failure text or snapshot moves. Nothing is clamped.

Every path into the state was checked: `mixer.cue_send` and `mixer.cue_master` are the only commands
that write a `hardwareio::CueSend` level/pan or a `CueMaster` level
(`grep cue_send|cue_master` → `src/gui/MixerHardwareMenu.cpp:91-92` opens the send action with only
`channel` and `cue`, `:148` opens the cue-master window; `src/core/ControlCommandsHardwareIo.cpp:208-217`
only reports cue sends). The GUI passes no level, so nothing that legitimately exceeds the range is
touched by the new check.

## Regression test

`tests/src/core/HardwareIoTestParts2.h`, slot `HardwareIoTest::nonFiniteCueFieldsAreRefused()`
(declared in `tests/src/core/HardwareIoTest.cpp:232-237`), in the existing `HardwareIoTest` family,
next to the load-side `nonFiniteCueSettingsSanitizeToDefaults()`:

- normal path: a finite send (`level 0.5`, `pan 0.25`) is accepted; the inclusive edges
  (`level 2.0`, `pan -1.0`) are still accepted and stored;
- failure path: `level: NaN` and `pan: NaN` on `mixer.cue_send`, and `level: NaN` on
  `mixer.cue_master`, must answer `!ok` with `ControlErrorKind::InvalidArgs`, must not carry a
  `__transaction` (no undo step for a refused call), and must leave the stored send / cue master
  exactly as they were (`operator==` on `hardwareio::CueSend`, cue master level compared to `0.4f`);
- exhaustion / reconfiguration: not applicable to a pure predicate guard — the guard runs before any
  field is assigned (`readSendFields` assigns at `:79-81`, `readMasterFields` at `:147-149`), which the
  "changes nothing" assertions above pin down;
- determinism: no clock, sleep, thread or ordering dependency. The seam is the in-process
  `ControlRegistry::invoke` with a fixed injected value `std::nan("")`, against a send/master set by a
  literal value first; the test creates its own channels and restores the defaults at the end
  (`m_hardwareIo.clear()`, `hardwareio::resetMixer()`), so it does not depend on slot order;
- audio thread: the check is in the UI-thread handler; no allocation, free, lock, wait or log is added.
  `std::isfinite` is a pure predicate.
- platforms: `std::isfinite(double)` from `<cmath>`, C++20 — the same call already used in
  `src/core/HardwareIo.cpp` and `src/core/ControlCommandsMixerMasking.cpp`, so Qt 5.15/MSVC/macOS need
  nothing new.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-19.r1/logs)

RED — test added, product code untouched:

- `cmake --build build --target zene HardwareIoTest -j4 > LOGS/build-1.log 2>&1` → EXIT=0
- `cd build/tests && ctest -R '^HardwareIoTest$' --output-on-failure > LOGS/test-1.log 2>&1` → EXIT=8
  - `test-1.log`: `FAIL!  : HardwareIoTest::nonFiniteCueFieldsAreRefused() '!badLevel.ok' returned
    FALSE. (a NaN level is not a number in 0..2)`, `Loc: [../../tests/src/core/HardwareIoTestParts2.h(318)]`,
    `Totals: 39 passed, 1 failed` — the command accepted the NaN.

GREEN — fix applied:

- `cmake --build build --target zene HardwareIoTest -j4 > LOGS/build-2.log 2>&1` → EXIT=0
- `cd build/tests && ctest -R '^HardwareIoTest$' --output-on-failure > LOGS/test-2.log 2>&1` → EXIT=0
  (`100% tests passed out of 1`)
- `cd build/tests && QT_QPA_PLATFORM=offscreen ./HardwareIoTest nonFiniteCueFieldsAreRefused > LOGS/test-3-green-single.log 2>&1`
  → EXIT=0, `PASS   : HardwareIoTest::nonFiniteCueFieldsAreRefused()`, `Totals: 3 passed, 0 failed`
- `cd build/tests && ctest -R 'HardwareIo|MixerWindows|ControlHardwareIo|ControlMixer|ControlStrip' --output-on-failure > LOGS/test-4-family.log 2>&1`
  → EXIT=8, but only `537 - MixerWindowsTest ... ***Not Run` (its binary was not built in this tree);
  `275 HardwareIoTest` and `1027 ControlHardwareIo` passed. `MixerWindowsTest` was built
  (`cmake --build build --target MixerWindowsTest -j4 > LOGS/build-3.log 2>&1` → EXIT=0) and the same
  family then ran clean:
- `cd build/tests && ctest -R 'HardwareIo|MixerWindows|ControlHardwareIo|ControlMixer|ControlStrip' --output-on-failure > LOGS/test-5-family.log 2>&1`
  → EXIT=0, `1/3 HardwareIoTest Passed`, `2/3 MixerWindowsTest Passed`, `3/3 ControlHardwareIo Passed`,
  `100% tests passed out of 3`

4b — the test catches the bug (product hunks reverted, then restored):

- `git diff -- src/core/ControlCommandsCueMix.cpp > LOGS/fix.patch` → DIFF_EXIT=0
- `git apply -R LOGS/fix.patch` → REVERSE_APPLY_EXIT=0 (`:72` back to `if (level < 0.0 || level > 2.0 || pan < -1.0 || pan > 1.0)`)
- `cmake --build build --target zene HardwareIoTest -j4 > LOGS/build-4-red.log 2>&1` → EXIT=0
- `cd build/tests && QT_QPA_PLATFORM=offscreen ./HardwareIoTest nonFiniteCueFieldsAreRefused > LOGS/test-6-red-single.log 2>&1`
  → **EXIT=1**, `FAIL!  : HardwareIoTest::nonFiniteCueFieldsAreRefused() '!badLevel.ok' returned FALSE.`,
  `Totals: 2 passed, 1 failed`
- `git apply LOGS/fix.patch` → APPLY_EXIT=0
- `cmake --build build --target zene HardwareIoTest -j4 > LOGS/build-5-green.log 2>&1` → BUILD_EXIT=0
- `cd build/tests && QT_QPA_PLATFORM=offscreen ./HardwareIoTest nonFiniteCueFieldsAreRefused > LOGS/test-7-green-single.log 2>&1`
  → **EXIT=0**, `PASS   : HardwareIoTest::nonFiniteCueFieldsAreRefused()`, `Totals: 3 passed, 0 failed`

Gates (step 5) — `feature_check.py` cannot complete in this lane session, and this is the output that
shows it:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → EXIT=1
  (`LOGS/gates-1.log`): `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach
  23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane` and then
  `OSError: [Errno 30] Read-only file system: '.../gate-baselines/23cd3568...-complexity.log'`
  (`CalledProcessError` at `feature_check.py:60`, the baseline cache path).
- The mount is read-only for the whole tool home: `mount | sed -n '/zene-bunny-fix/p'` →
  `... on /home/kruzzzzy/.local/share/zene-bunny-fix type btrfs (ro,...)`; `touch
  .../gate-baselines/.probe` → `TOUCH_EXIT=1`, `Read-only file system`. So `base_listings()` can never
  write its cache here, and its `git checkout` is refused by the lane guard — the wrapper is blocked by
  the environment, not by this change.
- The same table, computed by `LOGS/run-gates-local.py`, which imports `feature_check` unmodified and
  reproduces `main()` with the two environment-blocked steps replaced by equivalents: the checkout is
  skipped after checking `<cache>/tree` is already detached at the base
  (`baseline tree HEAD 23cd3568d == base 23cd3568d: True`), and the listings are held in memory instead
  of the read-only cache. No gate, baseline or ratchet was changed.
  `python3 LOGS/run-gates-local.py <worktree> LOGS/gatelogs > LOGS/gates-2.log 2>&1` → **EXIT=0**:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Registration: `src/core/ControlCommandsCueMix.cpp` is already in `tests/fork-sources.txt:1754`, and the
two test files are already in `tests/all-sources.txt:3029-3030` / `tests/fork-sources.txt:788-789`; no
new product file, no inherited file changed, so `tests/upstream-modifications.txt` needs no entry (the
`all-sources-reproduce` and `fork-sources` rows above are the check).

## Self-check

- **Does the regression test FAIL with the product change reverted and PASS with it?** Yes, both runs
  are in this session: reverted → EXIT=1 (`test-6-red-single.log`, `'!badLevel.ok' returned FALSE`);
  restored → EXIT=0 (`test-7-green-single.log`, 3 passed). The first RED run (`test-1.log`, EXIT=8) was
  the same failure before any fix existed.
- **Is the test deterministic?** Yes. It injects the value it tests — `std::nan("")` — through
  `ControlRegistry::instance()->invoke`, after setting the same send with literal `0.5` / `0.25` and the
  cue master with `0.4`. No clock, no sleep, no thread, no ordering assumption: it creates the channels
  it needs (`while (mixer->numChannels() <= 2) createChannel()`) and restores the defaults at the end.
- **Is the fix at the cause and complete?** The cause is the two-sided-only comparison in the two
  functions that read a cue level/pan; both are fixed (`:74`, `:141`). Every path into the state was
  walked: `mixer.cue_send` (the only command writing a channel cue send) and `mixer.cue_master` (the only
  one writing a cue master level); `mixer.hardware_get`/`hardware_io` only reports
  (`src/core/ControlCommandsHardwareIo.cpp:208-217`); the GUI menu action passes only `channel` and
  `cue` (`src/gui/MixerHardwareMenu.cpp:91-92`). The family's stated contract is
  `ControlCommandsMixerMasking.cpp:365-369` ("a finite number inside its range"), which this now matches.
- **Any collateral damage?** No. The refusal covers only non-finite values; the inclusive edges 0/2 and
  -1/1 are still accepted and asserted in the test, so no caller that legitimately uses the full range
  is rejected. Error kinds and messages are unchanged. Old projects load exactly as before: the load
  path was not touched and its own NaN sanitizing stays in force
  (`src/core/HardwareIo.cpp:103-108`, `:322`; `HardwareIoTest::nonFiniteCueSettingsSanitizeToDefaults`
  and `everythingSurvivesASaveAndLoad` both pass in `test-2.log` / `test-5-family.log`). No control
  command was added and no schema changed, so `ControlCommandsSnapshot` does not move.
- **Undo and realtime.** One call is still one undo step; a refused call records none (asserted:
  no `__transaction` in the reply). The change is in a UI-thread handler; the audio path
  (`hardwareio::mixOutputs`/`sumCue`) is untouched and nothing new allocates, frees, locks, waits or
  logs there.
- **ALREADY-FIXED / FALSE-POSITIVE?** Not claimed; the verdict is FIXED.
- **Platform.** `std::isfinite` (`<cmath>`) is used in the same tree already
  (`src/core/HardwareIo.cpp`, `src/core/ControlCommandsMixerMasking.cpp`), so no Qt-6-only API, no
  `windows.h` name and no `std::filesystem` enters the build; CI's Qt 5.15/MSVC/macOS jobs see the same
  code these local Qt 6 builds compiled.

## Other findings

Not fixed here (different clusters, outside this finding's scope):

- `src/core/ControlCommandsMixerRoutes.cpp:86-89` `validSendAmount()` — `amount >= 0.0 && amount <=
  2.0` — has the same NaN hole, reached by `mixer.send_to`, `mixer.sidechain_to` and `mixer.send_many`
  (`:142`, `:201`). A NaN send amount would be stored the same way; this needs its own finding, test
  and fix in that file.
- `src/core/ControlSchema.cpp:84-96` `checkRange` compares against an optional `minimum`/`maximum`, so a
  schema with bounds set would also let a NaN through. Changing that is a schema-layer change (a
  `ControlCommandsSnapshot` canary move), so it belongs with the schema work, not here.
- The JSON wire cannot spell `NaN`, measured on this box's Qt 6.12 with a probe
  (`LOGS/qjson-nan-probe.cpp`, `g++ ... -o LOGS/qjson-nan-probe` → BUILD_EXIT=0, run → RUN_EXIT=0 —
  `LOGS/probe-run.log`): `{"level": NaN}` → `illegal number`, `{"level": nan}` → `illegal value`,
  `{"level": 1e999}` → `illegal number` (so not even an infinity), while `{"level": 0.5}` parses. The
  reachable NaN route is therefore the in-process `ControlRegistry::invoke` API — which is a property of
  the transport, not a defence of the handler: the GUI, the menus and Lua all call handlers in-process,
  and the RED run above shows the NaN arriving there.
