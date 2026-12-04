FIXED

# Cluster 5540 - A plug-in resize request never resizes the host window

## Verdict and evidence (REAL)
- Before: `plugins/ClapEffect/ClapHostInternals.h` `guiRequestResize` stored the size and returned the plug-in's own `gui->set_size(...)`; nothing told the host window. The window is owned by `src/gui/PluginNativeEditor.cpp` (`sizeToView` ran once, at open), and `Hooks` (`include/PluginNativeEditor.h`) had only attach/detach/size, so the window stayed at its open-time size and clipped the editor. The earlier SKIPPED-SCOPE attempt only noted that the window is "one layer up"; that layer is in this tree and was reachable, so it is fixed here.
- Reproduced by the regression test (RED run below): after the fixture plug-in requests 800x600 the editor window was 524 px wide.

## Fix
- `include/PluginNativeEditor.h`, `src/gui/PluginNativeEditor.cpp:275`: new `PluginNativeEditor::resizeView(width, height)` sizes the window to the requested view plus the host header (same helper `sizeWindowTo` that `sizeToView` now uses). It refuses (false, window untouched) with no window or a size <= 0 or > QWIDGETSIZE_MAX. The window pointers are now set before `attach`, so a request made from inside the plug-in's own `show()` is also followed.
- `plugins/ClapEffect/ClapHost.h`, `ClapHostGui.cpp`, `ClapHostInternals.h:327`: `HostedPlugin::setEditorResizeHandler`; `guiRequestResize` calls the plug-in's `set_size`, then the handler; a handler that refuses puts the plug-in back at its old size and returns false, so the plug-in is told "granted" only when the host window shows it. With no handler (no embedding window, e.g. headless tests) behaviour is as before.
- `plugins/ClapEffect/ClapEffect.cpp`, `plugins/ClapInstrument/ClapInstrument.cpp`: both CLAP formats install the handler (`m_editor.resizeView`) in `openNativeEditor`.

## Tests
- `tests/src/gui/PluginNativeEditorTest.cpp::aPluginsResizeRequestResizesTheEditorWindow` (regression; uses only code present on the base): opens the in-tree CLAP fixture's editor through `Effect::openNativeEditor`, the fixture asks for 800x600 from its main-thread callback (driven by invoking the controls' `poll` slot directly), asserts the window is 800 wide and 600 + host-header high, and captures it with `window.screenshot`.
- `tests/src/plugins/ClapHostTest.cpp::testAResizeTheEmbeddingWindowRefusesIsRefused`: handler gets 520x390; accepting -> plug-in at 520x390; refusing -> plug-in back at 400x300.
- Deterministic: no timers or sleeps; the plug-in's request is serviced by a synchronous `poll` / `serviceMainThread` call; the handler is the injected seam.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5540.r1/logs)
- RED, test added, product unchanged: `cmake --build build --target PluginNativeEditorTest -j4` (build-2.log) EXIT=0; `cd build/tests && ctest -R PluginNativeEditorTest --output-on-failure` (test-1-red.log) EXIT=8: `aPluginsResizeRequestResizesTheEditorWindow` FAIL, Actual window->width() 524, Expected 800.
- GREEN: `cmake --build build --target zene PluginNativeEditorTest ClapHostTest -j4` (build-3.log) EXIT=0; `ctest -R 'PluginNativeEditorTest|ClapHostTest' --output-on-failure` (test-2-green.log) EXIT=0, 2/2 passed.
- 4b, product diff reversed: `git diff -- <7 product files> > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; `cmake --build build --target zene PluginNativeEditorTest -j4` (build-4-reverted.log) EXIT=0; `ctest -R PluginNativeEditorTest` (test-3-red-reverted.log) EXIT=8, same FAIL (524 vs 800). Then `git apply logs/fix.patch` EXIT=0; rebuild (build-5-reapplied.log) EXIT=0; `ctest -R 'PluginNativeEditorTest|ClapHostTest'` (test-4-green-reapplied.log) EXIT=0.
- Screenshots: `PLUGIN_EDITOR_SHOT_DIR=logs/shots ctest -R PluginNativeEditorTest --output-on-failure` (test-5-green-shots.log) EXIT=0. `editor-before-resize.png` 524x332, `editor-after-resize.png` 800x632 (host header row + the grown view area). Taken with the product's `window.screenshot window=active` in the GUI test (offscreen platform); the fixture draws nothing into its view, so the images show the window frame and header, not editor content.
- Gates: `python3 .../feature_check.py <worktree>` (gate-1.log) EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS).

## Self-check
- RED/GREEN: with the product change reverted the test fails (EXIT=8, 524 != 800), with it applied it passes (EXIT=0); see Commands. The reverted build succeeded, so the failure is the behaviour assertion, not a missing helper.
- Deterministic: yes. No wall-clock or sleeps. The seams: the fixture's `request_callback` is serviced by directly invoking `ClapEffectControls::poll` (`QMetaObject::invokeMethod(..., Qt::DirectConnection)`), and `HostedPlugin::setEditorResizeHandler` in the host-level test.
- Complete / siblings: the effect and the instrument CLAP wrappers both install the handler (the only two callers of `HostedPlugin::openEditor` hooks). `sizeToView` and `resizeView` share `sizeWindowTo`, so the open-time and requested sizes are computed the same way. VST3's `resizeView` has the same gap but is a different host path; see Other findings.
- No collateral damage: no saved data or project format is touched. The new size bound (<= QWIDGETSIZE_MAX, > 0) applies only to resize requests, not to open-time sizing. With no handler set, the CLAP host behaves exactly as before. Setting the window pointers before `attach` does not change `open()`'s results: a failed attach deletes the window, which nulls the QPointers; `isOpen()` is only true during attach, which no caller observes. Main thread only; nothing on the audio thread. No control command added.
- Verdict is FIXED, so no ALREADY-FIXED / FALSE-POSITIVE reference applies.

## Other findings
- `plugins/Vst3Effect/Vst3EditorSession.cpp:80` (`HostPlugFrame::resizeView`) only calls `view->onSize(newSize)`; the host window does not follow a VST3 editor's resize request either. It can reuse `PluginNativeEditor::resizeView` with the same kind of handler; not changed here (not in this finding).
- Pre-existing skips in `PluginNativeEditorTest` (`theShowEditorButtonSaysWhyWhenThereIsNone`: "this host loads no effect module") are not from this change.

Delegation: none. Haiku was unavailable (plan limit) and the DeepSeek tool was not used; I ran the builds, tests and edits myself.
