FIXED

# Cluster 5540 - A plug-in resize request never resizes the host window

Round 3. Round 1 made the host window follow a plug-in's `request_resize`. Round 2 queued off-main-thread requests (one atomic store), converted x11/win32 physical pixels to Qt logical pixels, and refused a size the window cannot hold together with its header. The reviewer sent it back because the request path still mishandled the CLAP contract:
- The plug-in was resized before the window was asked.
- A refused request was reverted to `get_size()`, which a plug-in that adopts a size on acknowledgement already reports as the new size.
- A refused main-thread request still made two `set_size` calls.
- An older queued off-thread request was applied after, and over, a newer main-thread one.

Round 3 fixes all four, on top of the round-2 commit. The round-2 `PluginNativeEditor` unit conversion and header-fit code is unchanged, as the checkpoint asked.

## Verdict: REAL (now FIXED)
- Contract: `plugins/CarlaBase/carla/source/includes/clap/ext/gui.h:188-197`. `request_resize` is `[thread-safe]`. Off the main thread, `true` only means the request was acknowledged. "If the request then can't be satisfied then the host will call set_size() to revert the operation."
- Defects in round 2, shown by the red run below:
  - A refused off-thread request left an adopting plug-in at the refused size (520x390, expected 400x300).
  - A refused main-thread request made two `set_size` calls.
  - A stale queued 600x450 request overrode a newer main-thread 520x390 one.
  - When the plug-in refused the size, the window was never put back.
  - A refusal after a host resize reverted to the wrong size.

## Fix (round 3)
All in `plugins/ClapEffect/ClapHostInternals.h` unless another file is named.
- `shownWidth/shownHeight` (`ClapHostInternals.h:287-288`) hold the size the host window shows, in CLAP units (0 means none known). They are set:
  - by `HostedPlugin::openEditor` through `rememberEditorSize` (`get_size` after create, and again after show; the window is opened at `editorSize()`, which is the same `get_size`): `plugins/ClapEffect/ClapHostGui.cpp:135,143`;
  - by `HostedPlugin::resizeEditor` when the plug-in takes the host's own size: `ClapHostGui.cpp:191`;
  - when a request is granted.
- `forgetShownSize` (`:388`) clears them and `pendingResize` on `closeEditor` (`ClapHostGui.cpp:172`), on `guiClosed(wasDestroyed)` (`:433`, the plug-in destroyed its editor) and on `unload` (`plugins/ClapEffect/ClapHost.cpp:337`).
- `applyResize(w, h, async)` (`:338`) asks the window first, through `windowTakes` → the `editorResize` handler.
  - No handler: behaviour is unchanged (`set_size` only).
  - The window refuses: return false. If `async`, call `set_size(shown)`; otherwise no plug-in call is made.
  - The window takes the size but `set_size(w,h)` fails: `refuseResize` (`:359`) puts the window back to `shown` and, if `async`, calls `set_size(shown)`. Return false.
  - Otherwise `shown = (w,h)` and return true.
  - The revert target is never `get_size()`.
- `guiRequestResize` (`:416`):
  - Off the main thread: still only `queueResize`, one atomic store; the latest request wins. Nothing allocates, locks, waits, logs or touches the GUI on that thread (the audio thread included).
  - On the main thread: `pendingResize.exchange(kNoResize)` first, so an older queued request can never be applied over this one. That dropped request was already acknowledged to the plug-in, so when one was dropped the new request is applied with `async=true`: a refusal also reverts the plug-in to `shown`. This is a deliberate refinement of the checkpoint's "no plug-in call on main-thread refusal", which holds whenever nothing was queued.
- `servicePendingResize` (`:407`, called from `HostedPlugin::serviceMainThread`) applies the queued request with `async=true`. Both `ClapEffectControls.cpp:63` and `ClapInstrument.cpp:412` poll `serviceMainThread` on the main thread.
- Concurrency reasoning (local TSan does not run on this box): `pendingResize` is still the only datum that crosses threads (a release store off the main thread; an acquire exchange on it). `shown*`, `guiCreated`, `editorResize` and every plug-in GUI call are main-thread only.

## Regression test
`tests/src/plugins/ClapHostTest.cpp` `testAResizeRequestIsAnsweredAndRevertedToTheSizeTheWindowShows` is table driven: `resizeScenarios()`, `runResizeScenario`, `resizeMismatch`, and `EnvGuard`, which unsets every fixture variable even when a scenario fails. Each scenario compares the window handler's calls, the fixture's `set_size`/`request` log and the plug-in's final size:
- a: an off-thread request with adopt-on-ack that the window refuses ends with `set_size 400x300`, at 400x300.
- b: a main-thread request the window refuses makes no `set_size` call.
- c: a main-thread request the window accepts.
- d: `T:600x450,M:520x390`: the stale queued request is dropped, and the window is never asked for 600x450.
- e: `M:520x390,T:600x450`: the latest request wins.
- f/g: the plug-in refuses 90x70 (main thread / off thread): the window is put back to 400x300, and the off-thread case also calls `set_size(400x300)`.
- h: after the host's own `resizeEditor(640,480)`, a refusal reverts to 640x480.

New fixture switches in `tests/data/clap-test-plugin/clap-test-gain.c`:
- `CLAP_TEST_GAIN_ADOPT_ON_ACK`: the plug-in adopts the requested size when `request_resize` returns true.
- `CLAP_TEST_GAIN_RESIZE_LOG=<file>`: one line per `set_size` and per request answer.
- `CLAP_TEST_GAIN_REQUEST_RESIZE_SEQUENCE`: `T:`/`M:` steps in one `on_main_thread`.

The test is deterministic: the fixture joins its request thread inside the callback, and the queued request is applied by the synchronous `serviceMainThread()`. It has no timers, sleeps or skips.

The round-1 and round-2 regressions are kept unchanged: `PluginNativeEditorTest` (window follows, header fit, DPR conversion) and the two existing ClapHostTest resize tests.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5540.r3/logs)
- Fixture + test build (Sonnet): `cmake --build build --target clap-test-gain ClapHostTest -j4` (sonnet-build-1.log) EXIT=0; `cd build/tests && ctest -R ClapHostTest --output-on-failure` (sonnet-test-1.log) EXIT=0.
- 4b patch: `git diff -- plugins/ClapEffect/ClapHost.cpp plugins/ClapEffect/ClapHostGui.cpp plugins/ClapEffect/ClapHostInternals.h > logs/fix.patch` EXIT=0 (184 lines; product files only).
- RED: `git apply -R logs/fix.patch` EXIT=0; `cmake --build build --target clap-test-gain ClapHostTest -j4` (build-red.log) EXIT=0; `cd build/tests && ./ClapHostTest testAResizeRequestIsAnsweredAndRevertedToTheSizeTheWindowShows` (test-red.log) EXIT=1. Totals: 2 passed, 1 failed. The failure is on the reported behaviour, ClapHostTest.cpp:1920: "a: off-thread request, window refuses: plug-in log {request 520x390 1;set_size 520x390 ok;set_size 520x390 ok}, expected {request 520x390 1;set_size 400x300 ok} | plug-in ends at 520x390, expected 400x300". Cases b, d, f, g and h fail too, for example "d: ... window asked [520x390 600x450], expected [520x390] ... plug-in ends at 600x450, expected 520x390" and "h: ... plug-in ends at 520x390, expected 640x480". The red run used only the hooks already on the branch (`setEditorResizeHandler`, `resizeEditor`, `serviceMainThread`), so it compiled and failed on the behaviour.
- GREEN: `git apply logs/fix.patch` EXIT=0; `cmake --build build --target zene clap-test-gain ClapHostTest PluginNativeEditorTest -j4` (build-green.log) EXIT=0; the same test run (test-green.log) EXIT=0. Totals: 3 passed, 0 failed, 0 skipped.
- Family: `cmake --build build --target ClapBusMapTest ClapNoteQueueTest ClapTestInstrumentUnitTest ClapEffectIntegrationTest ClapInstrumentViewTest ClapLoaderErrorTest ClapHostTest PluginNativeEditorTest zene -j4` (build-family-2.log) EXIT=0. (The first attempt, build-family.log, exited 2 on wrong target names.) `cd build/tests && ctest -R "Clap|PluginNativeEditorTest" --output-on-failure` (test-family-2.log) EXIT=0: "100% tests passed out of 10".
- GUI harness and screenshot: `cd build/tests && PLUGIN_EDITOR_SHOT_DIR=logs/shots ctest -R PluginNativeEditorTest --output-on-failure` (test-shot.log) EXIT=0. `logs/shots/editor-after-resize.png` (sha256 9d08247084fc7b319964fedf7b90775dfdc1617049ea1182e2d66a696d19f181) is the host editor window after the plug-in's 800x600 request: 800x632, with the host header row (Bypass, Store A/B, A/B, presets) over the grown view. `editor-before-resize.png` (sha256 a360100955759187277b2f2b10c6d364f6c6a5c9eded54b5f866ca478077bef9) is 524x332. This round did not change `src/gui/`; the screenshot re-proves the round-2 GUI entry point on this build.
- Gates: `FEATURE_CHECK_LOG_DIR=logs/gate-1 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (gate-1.log) EXIT=0, RESULT: PASS. All eight rows pass: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your files") and file-length.

## Self-check
- RED/GREEN: the new test fails with this round's product diff reversed (EXIT=1, on the resize assertions; it is not a build error) and passes with it applied (EXIT=0); see Commands.
- Deterministic: the fixture's request thread is joined inside `on_main_thread`, and the queued request is applied by the same synchronous `serviceMainThread()` call. There are no timers or sleeps. `EnvGuard` keeps the fixture switches from leaking into later tests.
- No skips: the new test and helpers have no `QSKIP`, `QEXPECT_FAIL` or equivalent.
- Complexity and length: the complexity and file-length gates report no new item in my files (gate-1.log).
- Complete, callers and siblings:
  - `guiRequestResize` is the only entry for plug-in requests.
  - The host's own `resizeEditor` now keeps `shown` in step.
  - `closeEditor`, `guiClosed(wasDestroyed)` and `unload` all clear `shown` and `pendingResize`.
  - Both CLAP wrappers (`ClapEffect::openNativeEditor`, `ClapInstrument::openNativeEditor`) install the handler, unchanged since round 1, and both poll `serviceMainThread`.
  - Every test target that includes `ClapHostInternals.h` was rebuilt and passed (family run).
- No collateral damage:
  - No saved data or project format is touched.
  - With no resize handler the behaviour is the same as before (`set_size` only).
  - No control command was added.
  - The fixture's existing `CLAP_TEST_GAIN_REQUEST_RESIZE` and `_THREAD` behaviour is unchanged; the two earlier resize tests still pass.
- Limits: this round adds no new limit. The only size check is round 2's `queueResize` (0 or more than INT_MAX is refused), and it is unchanged; whatever the window can hold is still decided by the window's own maximum (`windowCanHold`).
- ALREADY-FIXED / FALSE-POSITIVE: not applicable; the verdict is FIXED (REAL, see the evidence above).
- Realtime: the off-main-thread path is still one `std::atomic<uint64_t>` store; it does not allocate, lock, wait or log. All new work runs on the main thread.
- Round-2 review points:
  1. Thread contract: GUI and plug-in GUI calls run only on the main thread, and an asynchronous refusal reverts with `set_size(shown)`.
  2. Units: round-2 `resizeViewAt`/`logicalLength`, unchanged and covered by `PluginNativeEditorTest`.
  3. Window fit: round-2 `windowCanHold`, unchanged. The window goes first and a refusal leaves both window and plug-in at the shown size.
- Not verified: an MSVC build of the fixture (its `CreateThread` path has not been compiled in this session), and TSan (it does not run here; see the concurrency reasoning above).

Delegation:
- Sonnet wrote the fixture switches and the table-driven ClapHostTest regression from my design, and built and ran it.
- Haiku ran the red/green reversal and the Clap family build and ctest (two starts).
- I wrote the product change, reviewed both diffs, collected all scenario mismatches into one assertion, ran the gate and the screenshot capture, and wrote the report.
- DeepSeek was unavailable.

## Other findings
- `plugins/Vst3Effect/Vst3EditorSession.cpp:80` (`HostPlugFrame::resizeView`) only calls `view->onSize`, so a VST3 editor's resize request does not resize the host window either.
- `src/gui/PluginNativeEditor.cpp` `sizeToView` (open-time size, shared with VST3) hands plug-in physical pixels to Qt unconverted. This round did not change it, because the checkpoint asked to keep PluginNativeEditor as it was.
- Suggested follow-up, not done here: the VST3 and LV2 editor hosts should get the same "the window first, revert to the shown size" contract. A focused test per format would be enough; no broad rule is needed.
