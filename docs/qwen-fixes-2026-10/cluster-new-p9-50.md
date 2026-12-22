FIXED

## new-p9-50 - FIXED (`oop.restart` may dereference a stale device after reload)

Verdict: REAL. The two in-tree `reloadPlugin()` implementations keep their
wrapper alive (below), but the handlers drive the reload through the generic
invokable convention (`include/OutOfProcessHosting.h:213-232`: any
Instrument/Effect exposing `reloadPlugin()`/`setHostingMode(bool)` is
drivable with no compile-time knowledge of the plugin), and they read the
result back through a snapshot taken before that generic call. A plugin
whose reload replaces its owning instrument/effect deletes the wrapper in
the snapshot; the post-call reads are then use-after-free. Demonstrated
this session: the new regression test segfaulted without the fix with the
crash frame `lmms::control::deviceHostingProcessId(...)` called from
`handleRestart` (logs `test-1.log` / `test-6-red.log`), i.e. exactly the
finding's `deviceHostingProcessId(device)` after `reloadHostedDevice(device)`.

### Code evidence (read this session; line numbers are current)

- `src/core/ControlCommandsOutOfProcessShared.h:70-71` - `HostedDevice` holds
  raw `Effect* effect` / `Instrument* instrument` pointers (plus copied
  `QString` ids/key, which stay valid whatever happens to the wrapper).
- `src/core/ControlCommandsOutOfProcessSupport.cpp:128-165` -
  `resolveHostedDevice` fills that snapshot from `target`+`plugin`, and
  `:206-213` `reloadHostedDevice` / `:191-204` `chooseDeviceHostingMode`
  invoke the plugin's methods through `QMetaObject` - generic plugin code
  running between the snapshot and any later read.
- Pre-fix `handleRestart` read `deviceHostingProcessId(device)` and
  `hostedDeviceState(device)` after the reload through the same snapshot
  (old lines 262/269), and its sibling `handleSetMode` read `modeOf(device)`
  and `hostedDeviceJson(device)` after `chooseDeviceHostingMode` (old lines
  186/193) - `setHostingMode` re-hosts through the same reload path
  (`plugins/ZynAddSubFx/ZynAddSubFx.cpp:551`), so both writers had the hole.
- The in-tree implementations are why this never fired in production:
  `plugins/ZynAddSubFx/ZynAddSubFx.cpp:558-569` reloads by re-creating only
  the inner remote/local instance, and `plugins/Vestige/Vestige.cpp:267-271`
  closes/loads only its inner plugin. Both keep `this` alive, as does the
  convention's own wording (`include/OutOfProcessHosting.h:220`: "re-create
  what is hosted (a fresh client)"). The fix does not rely on that courtesy
  from a plugin family this handler cannot see at compile time.

### The fix (`src/core/ControlCommandsOutOfProcessEdit.cpp`)

- `:130-148` - new `reresolveHostedDevice()`: re-resolves the device by the
  snapshot's `targetId`/`deviceId` (strings, safe to read from the stale
  snapshot) into a fresh `HostedDevice`, or returns the resolve's typed
  failure when the call left no device at that address.
- `:150-182` `finishSetMode` (called at `:240` by `handleSetMode`) and
  `:290-302` (`handleRestart`) - both writers re-resolve immediately after
  the mutating plugin call, before any post-call read of pid/state/mode/
  hosting. The failure return of the mutating call itself needed no
  re-resolve: its messages use only the copied strings. (`finishSetMode`
  is the extracted post-call report step: the first version of this fix
  put the re-resolve branch inline in `handleSetMode` and took it to
  CCN 11, over the gate's 10; extracting the report step keeps both
  functions at or under target with no behaviour change.)
- No header changed, no command added/removed, no wire shape changed. For a
  wrapper-preserving reload the re-resolution returns the same device, so
  existing behaviour is unchanged (the `OutOfProcess` family below passes).
  Audio thread: untouched - both handlers and the re-resolution run on the
  control thread, exactly like the initial resolve; nothing here allocates
  on, locks, or logs from the realtime path. Undo: both commands already
  report `reversible:false` events; unchanged.

### Regression test (`tests/src/core/OutOfProcessRestartStaleDeviceTest.cpp`, new)

A fake instrument keyed `zynaddsubfx` in its descriptor (so the family
table gives it the RemoteZynAddSubFx client and the gates pass) with a
test-chosen pid - no process, no timing, no sleeps. Its
`reloadPlugin()`/`setHostingMode(bool)` install a replacement instrument
(pid+111) on the track via `InstrumentTrack::setInstrumentForTest()`,
which destroys the resolved wrapper (`this` included), or remove the
instrument entirely. Three slots:

- `restartReportsTheReplacementDevice` - `oop.restart` reports
  `process_id_before=111`, `process_id_after=222`, `restarted=true` (the
  replacement, not the deleted wrapper).
- `setModeReportsTheReplacementDevice` - `oop.set_mode` reports
  `changed=true`, `mode_after=separate-process` and
  `hosting.client_process_id=222` from the replacement device.
- `restartToAVanishedDeviceFailsTyped` - a reload that removes the
  instrument makes `oop.restart` fail with the resolve's `NotFound`
  instead of reading the deleted wrapper.

Registered in `tests/CMakeLists.txt` (LMMS_TESTS list, next to
`OutOfProcessHostTest.cpp`), `tests/fork-sources.txt`, and
`tests/all-sources.txt` (sorted position; gates below pass).

### Test matrix

- Normal path: wrapper-preserving reload - covered by the existing
  `OutOfProcessHostTest` and `OutOfProcessHostClientLoopTest`, both pass
  (`ctest -R OutOfProcess`: 3/3, `test-7-green.log` EXIT=0).
- Failure paths: no-client family refusal, missing-convention refusal and
  crash-loop refusal are untouched code before the mutating call - covered
  by `OutOfProcessHostTest` (`aFamilyWithNoClientIsRefusedTyped`,
  `restartWithoutAClientIsRefused`, `theCrashCountReachesTheBoundAndRefuses`),
  all pass in the same run.
- Exhaustion/reconfiguration: the host client's crash bound and the
  set_mode-after-replacement case are covered above; the restart accounting
  (`noteRestart`) still runs before the re-resolution, against the family
  captured before the call.
- Audio thread: no product code on any per-period path changed; the added
  work is a control-thread device re-resolution in the two command
  handlers, the same operation the handlers already performed at entry.
- Platforms: the test loads no plugin module (descriptor key only) and
  uses the `LMMS_TESTING` seam, so it runs wherever this build runs the
  other `oop.*` tests. Built and run on this Linux/Qt6 host; no
  platform-specific code added.

### Commands run (EXIT codes as printed; logs in the run's log folder)

- `cmake --build build --target OutOfProcessRestartStaleDeviceTest -j4`
  (build-1.log) EXIT=2 - the new target did not exist in the generated
  Makefiles yet; `cmake --build build --target OutOfProcessHostTest -j4`
  (build-2.log) EXIT=0 regenerated them, then the same command
  (build-3.log) EXIT=0. (A manual `cmake -S . -B build` attempt was
  refused by the lane guard, configure-1.log EXIT=97 - not needed.)
- RED (no fix): `ctest -R
  OutOfProcessRestartStaleDeviceTest --output-on-failure` from `build/tests`
  (test-1.log): SEGFAULT in `restartReportsTheReplacementDevice`, frame
  `deviceHostingProcessId` from `handleRestart`.
- GREEN: `cmake --build build --target OutOfProcessRestartStaleDeviceTest
  -j4` (build-4.log) EXIT=0; `ctest -R OutOfProcessRestartStaleDeviceTest
  --output-on-failure` (test-2.log) EXIT=0.
- Family: `cmake --build build --target zene OutOfProcessHostTest
  OutOfProcessHostClientLoopTest -j4` (build-5.log) EXIT=0; `ctest -R
  OutOfProcess --output-on-failure` (test-3.log) EXIT=0, 3/3 passed.
- 4b proof, final cycle on the committed code (an earlier identical cycle
  ran on the pre-refactor patch, test-4-red.log/test-5-green.log and
  test-6-red.log/test-7-green.log, all RED EXIT=8 / GREEN EXIT=0):
  `git diff HEAD~2 -- src/core/ControlCommandsOutOfProcessEdit.cpp >
  .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` EXIT=0; rebuild (build-12.log) EXIT=0;
  `ctest -R OutOfProcessRestartStaleDeviceTest --output-on-failure`
  (test-9-red.log) EXIT=8 - SEGFAULT, frames
  `hasInvokable(Plugin*, ...)` <- `deviceHostingProcessId(HostedDevice const&)`
  <- `handleRestart`;
  `git apply .../logs/fix.patch` EXIT=0; rebuild incl. `zene`
  (build-13.log) EXIT=0; `ctest -R OutOfProcess --output-on-failure`
  (test-10-green.log) EXIT=0, 3/3 passed; `git status` clean vs HEAD.
- Complexity/file-length after the `finishSetMode` extraction:
  `bash tests/complexity-gate.sh --check` (complexity-1.log) EXIT=0,
  "PASS (check mode: no regressions)", no `handleSetMode` line;
  `bash tests/file-length-gate.sh --check` (file-length-1.log) EXIT=0,
  PASS (file is 498 lines).
- Gates: `python3
  /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  <worktree>` (feature-check-1.log) EXIT=0 - fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity and file-length all PASS
  ("no new item in your files" for the two ratchets). The first
  `submit_check.py` run (submit-check-1.log, EXIT=1) flagged only the
  inline-branch CCN 11 above; after the extraction the same gates pass
  directly, and submit_check was re-run for the final tree.

### Re-verification (continuation session, this run)

The product fix and test above were already committed (`bc9e84c7e6`,
`067281d670`); this session re-ran the whole proof on the committed code
and saw:

- GREEN before toggling: `cmake --build build --target
  OutOfProcessRestartStaleDeviceTest -j4` (build-14.log) EXIT=0;
  `ctest -R OutOfProcessRestartStaleDeviceTest --output-on-failure`
  from `build/tests` (test-11-green.log) EXIT=0, 1/1 passed.
- 4b RED: `git diff 5f6b655e70 --
  src/core/ControlCommandsOutOfProcessEdit.cpp >
  .../logs/fix.patch` EXIT=0; `git apply -R .../logs/fix.patch`
  EXIT=0; rebuild (build-15.log) EXIT=0; `ctest -R
  OutOfProcessRestartStaleDeviceTest --output-on-failure`
  (test-12-red.log) EXIT=8 - SEGFAULT in
  `restartReportsTheReplacementDevice`, Thread 1 frames
  `hasInvokable(Plugin*, ...)` <- `deviceHostingProcessId(...)` <-
  `handleRestart` (test-12-red.log:205-207).
- 4b GREEN: `git apply .../logs/fix.patch` EXIT=0 (tree clean vs HEAD
  again); rebuild incl. `zene` (build-16.log) EXIT=0; `ctest -R
  OutOfProcess --output-on-failure` (test-13-green.log) EXIT=0, 3/3
  passed (`OutOfProcessHostTest`,
  `OutOfProcessRestartStaleDeviceTest`,
  `OutOfProcessHostClientLoopTest`).
- Gates re-run: `feature_check.py` (feature-check-3.log) EXIT=0, all
  eight rows PASS; `submit_check.py` at session start
  (submit-check-3.log) EXIT=0, RESULT: PASS.

## Self-check

Answers to the `submit_check.py` ASK items (first run, submit-check-1.log:
one FAIL - `handleSetMode` CCN 11 - now fixed by the `finishSetMode`
extraction and re-run; see Commands above):

- "The regression test FAILS with your product change reverted and PASSES
  with it (exit codes)": Final 4b cycle - patch reverted: test-9-red.log
  EXIT=8 (SEGFAULT, frames `hasInvokable` <- `deviceHostingProcessId` <-
  `handleRestart`); patch re-applied: test-10-green.log EXIT=0, 3/3
  OutOfProcess tests pass. Same test binary throughout; only
  `src/core/ControlCommandsOutOfProcessEdit.cpp` was toggled via
  `git apply -R`/`git apply` of the logged `fix.patch`.
- "The test is deterministic: no wall-clock timing, sleeps or races (name
  the seam or injected values)": No sleeps, timers, threads or real
  processes. The fake instrument's pid is an injected constructor value
  (111 -> replacement 222), its descriptor is keyed `zynaddsubfx` only so
  the family table supplies a client name, and the replacement seam is
  `InstrumentTrack::setInstrumentForTest()` (the existing `LMMS_TESTING`
  seam), which synchronously destroys the old instrument on the same
  thread. Verified by grep: the test file contains no `QSKIP`/`sleep`/
  `qWait` (count 0 each, this session).
- "The fix is at the cause and complete: every caller and sibling checked":
  Cause is the pre-call snapshot read after generic plugin code; both
  post-call readers are fixed - `handleRestart` (pid/state) and the
  sibling `handleSetMode` (mode/hosting, via `finishSetMode`), each with
  its own regression slot. Other callers checked: `reloadHostedDevice`/
  `chooseDeviceHostingMode` have no other callers (multi_grep this
  session); the GUI hosting menu
  (`src/gui/EffectHostingMenu.cpp:123-132`) passes only target/device
  strings into the commands and keeps no pointer across the call;
  `oop.get_state` enumerates live chains at read time, so its snapshots
  are fresh. The mutating calls' own failure messages use only copied
  strings and needed no change.
- "No collateral damage: old projects and saved data still load as before,
  and any limit or check you added does not hit other callers": No project
  format, schema or wire-shape change (no command added - the
  ControlCommandsSnapshot canary is untouched; `fix.patch` contains only
  handler bodies + a file-local helper). No new limit: the re-resolution
  either finds the same-address device (the wrapper-preserving in-tree
  plugins, unchanged behaviour, proven by the passing
  OutOfProcessHostClientLoopTest) or returns the resolve's existing typed
  `NotFound` for an address the reload left empty - the case that
  previously read freed memory. All pre-call refusals (no-client,
  AlwaysSeparate, crash-loop, missing convention) run before the change
  point and are covered by the unchanged passing `OutOfProcessHostTest`.
- "If ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or contract":
  Not applicable - verdict is FIXED (first line). The in-tree contract
  evidence is recorded above for completeness: ZynAddSubFx
  (`ZynAddSubFx.cpp:558-569`) and Vestige (`Vestige.cpp:267-271`) keep
  their wrapper, which is why the defect was latent; the handler's generic
  invokable drive (`OutOfProcessHosting.h:213-232`,
  `ControlCommandsOutOfProcessSupport.cpp:191-213`) is what the fix stops
  trusting.
- Realtime/undo (brief item 5): no audio-thread code touched; the added
  work is a control-thread re-resolution in two command handlers, the
  same operation already done at handler entry. Both commands remain one
  already-irreversible event each in their `__transaction` blocks.
- Registration/gates: `tests/CMakeLists.txt`, `tests/fork-sources.txt`
  and `tests/all-sources.txt` entries are in the first commit;
  feature-check-1.log EXIT=0, complexity-1.log EXIT=0,
  file-length-1.log EXIT=0.
