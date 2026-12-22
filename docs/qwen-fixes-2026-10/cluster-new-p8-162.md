FIXED

Cluster new-p8-162: "Routing matrix stays stale after changes made elsewhere" (src/gui/MixerRoutingMatrix.cpp).

## Verdict evidence (REAL, read at base 8e48d6bd3)

- The window filled only at construction (`fill()` in the constructor, base MixerRoutingMatrix.cpp:166) and
  after its own cell action (`QTimer::singleShot(200, ... fill())`, base MixerRoutingMatrix.cpp:198).
  `showRoutingMatrix()` on an already-open window only raised it (base MixerRoutingMatrix.cpp:212-219), so
  even re-asking showed the old read.
- No notification covers the changes: `Mixer`'s only signal is `channelDeleted` (include/Mixer.h:852-857).
  A send's amount is a route FloatModel set directly (src/core/Mixer.cpp:1726,
  src/core/ControlMixerSupport.cpp:372), its tap is a plain field (`MixerRoute::setPreFader`,
  include/Mixer.h:421-424), its enable is a BoolModel (src/core/ControlCommandsMixerTools.cpp:114,134),
  and a channel name is written straight into `m_name` (src/core/ControlCommandsMixerRename.cpp:59) - none
  of these reaches a routing-matrix listener, and channel create/delete/move have no routing signal either.
- The established pattern for exactly this is a periodic re-read on the interface thread: `MixerView`'s
  500 ms `syncWithMixer` timer (src/gui/MixerView.cpp:328-330), the Large Meters window's 500 ms read
  (src/gui/MixerWindows.cpp:78-80) and the surround panner's named refresh timer
  (src/gui/SurroundPanner.cpp:382-386). The finding's own suggested fix ("or periodically while the
  window is open") is the complete one here, because polling the existing `routing.matrix` read reaches
  every path above, including undo/redo and direct model writes that no Mixer-level signal sees.

## Fix (src/gui/MixerRoutingMatrix.cpp, post-fix lines)

- Constructor (:172-176): a `QTimer` named `routingMatrixRefresh`, 500 ms, connected to `fill()`, started
  while the window lives (child of the dialog; `WA_DeleteOnClose` removes it with the window). The interval
  matches MixerView's sync tick.
- `fill()` (:187-207): unchanged behaviour on a failed read (status line, model kept). A successful read
  that equals the cached channels+types returns without touching the model, so the tick does not reset the
  model (selection, scroll and sender filter survive) when nothing changed elsewhere; a changed read
  caches and resets as before. Types are recomputed with the read because the `routing.matrix` payload
  does not carry them (a channel becoming a Return/Track changes its header without changing its name).
- `refresh()` (:181) + `showRoutingMatrix()` (:237): raising an already-open matrix re-reads at once
  instead of waiting for the tick.
- The own-cell path is unchanged (`send()`'s 200 ms single-shot at :216 still refills; the dedupe makes
  the following tick a no-op).

## Regression test

New companion file `tests/src/gui/MixerRoutingMatrixRefreshTest.cpp`, slot
`theRoutingMatrixRefreshesAfterChangesMadeElsewhere`: with the matrix open, it makes a send by
`mixer.send_to` (0.75), asserts the cell is still empty, fires the window's named refresh timer by hand
(`QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection)` - the same seam
SurroundPannerTest uses for its panner tick, tests/src/gui/SurroundPannerTest.cpp:178-186), and reads
`0.75`; then `mixer.send_to` again (0.25, pre-fader) -> `0.25 pre`; `mixer.send_enable` off ->
`0.25 pre (off)`; `mixer.add_channel` grows the rows; `mixer.rename_channel` reaches the spoken cell.
Cleanup removes what it made. (The slot first lived in MixerWindowsTest.cpp; see the gates note below.)

Commands and exits (all output in the run's logs folder, unpiped):

- RED (slot in MixerWindowsTest): `cmake --build build --target MixerWindowsTest -j4` EXIT=0 (build-1.log);
  `ctest -R MixerWindowsTest --output-on-failure` from build/tests EXIT=8 (test-1.log): the new slot FAILs
  "the routing matrix has no refresh tick for changes made elsewhere", 12 passed / 1 failed.
- GREEN: build EXIT=0 (build-2.log, target `zene MixerWindowsTest`); ctest EXIT=0 (test-2.log).
- 4b for that placement: `git diff -- src/gui/MixerRoutingMatrix.cpp > logs/fix.patch && git apply -R
  logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-3.log); ctest EXIT=8 (test-3.log, 12 passed / 1 failed);
  `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-4.log); ctest EXIT=0 (test-4.log).
- Neighbours: build MixerModesTest+MixerToolsTest EXIT=0 (build-5.log); ctest -R
  'MixerWindowsTest|MixerModesTest|MixerToolsTest' EXIT=0 (test-5.log, 3/3).
- Gates run 1: EXIT=1 (gates-1.log) - only `file-length` FAIL, "NEW: new file over 500 lines:
  tests/src/gui/MixerWindowsTest.cpp (551)": my slot pushed that file over the ratchet. Following the
  train's own repair at HEAD (8e48d6bd3, splitting a regression into a registered companion file), the
  slot moved to MixerRoutingMatrixRefreshTest.cpp and MixerWindowsTest.cpp was restored to HEAD
  (`git show HEAD:... > ...`, no diff). Registered in tests/CMakeLists.txt (source list + offscreen test
  properties), tests/fork-sources.txt and tests/all-sources.txt (LC_ALL=C position) in the same change.
- Companion plumbing, for the record: first build EXIT=2 "No rule to make target
  'MixerRoutingMatrixRefreshTest'" (build-7.log, pre-regeneration); a configure attempt EXIT=97
  (configure-1.log: the lane guard refuses configuring, "the lane build tree is already configured");
  building the existing MixerWindowsTest target EXIT=0 (build-8.log) regenerated the tree, as expected.
  Next build EXIT=2 (build-9.log: incomplete AudioEngine in the new file); after adding the include,
  build EXIT=0 (build-10.log); `ctest -R MixerRoutingMatrixRefreshTest` EXIT=0 (test-7.log).
- 4b for the companion (the recorded red/green): `git diff HEAD -- src/gui/MixerRoutingMatrix.cpp >
  logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; build EXIT=0 (build-11.log); ctest EXIT=8
  (test-8.log: 2 passed / 1 failed, the refresh slot); `git apply logs/fix.patch` EXIT=0; build `zene
  MixerRoutingMatrixRefreshTest MixerWindowsTest` EXIT=0 (build-12.log); ctest EXIT=0 (test-9.log).
- Screenshot capture (below): build EXIT=0 (build-shot-2.log); ctest EXIT=0 (test-shot-2.log); test file
  restored with `cmp` EXIT=0.
- Final family run: build `zene MixerRoutingMatrixRefreshTest MixerWindowsTest MixerModesTest
  MixerToolsTest` EXIT=0 (build-13.log); `ctest -R
  'MixerRoutingMatrixRefreshTest|MixerWindowsTest|MixerModesTest|MixerToolsTest'` EXIT=0 (test-10.log,
  4/4 passed).
- Gates run 2: `python3 .../qwen/feature_check.py <worktree>` EXIT=0 (gates-2.log): all eight PASS
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity "no new item", file-length "no new item").

## GUI evidence

The control socket has no verb that opens this window or clicks the mode-bar button
(src/gui/MixerModeBar.cpp:151 connects that button to `showRoutingMatrix()` in-process; there is no
`window.routing_matrix` command and no widget-click verb - see tests/control-safe-start-prompt.py:29-32),
and `window.screenshot` only grabs the main or active window, so a socket capture of the matrix is not
reachable. As in cluster-2252, the real widget was captured in-process: one temporary
`window->grab().save(...)` line in the regression slot (after the external send/enable/add/rename and
their ticks), built and run (build-shot-2.log EXIT=0, test-shot-2.log EXIT=0), then the line was removed
and the file restored byte-identical (`cmp` EXIT=0) and rebuilt (build-13.log EXIT=0).
`routing-matrix-refresh.png` (640x420 widget grab, 18833 bytes, sha256
c986efb552ac4740ec6a4f17a81a6ba7911e29825fd0bfb80a51e329b86743ca) shows the externally-made state:
`0.25 pre (off)` in the Channel 1 -> Channel 2 cell, the renamed `Elsewhere (Channel)` row, and the
added `Channel 4` row - none of which the matrix's own actions produced.

## Self-check

- Red/green + exits: the companion slot FAILs with the product change reverted (ctest EXIT=8, test-8.log,
  2 passed / 1 failed - the first placement showed the same shape in test-1.log and test-3.log) and
  PASSES with it applied (ctest EXIT=0, test-9.log and the final family run test-10.log). Both directions
  were run this session from the recorded commands above.
- Deterministic: no sleeps, no wall-clock, no event-loop spinning. The seam is the window's own named
  `routingMatrixRefresh` QTimer, fired synchronously with
  `QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection)` (the SurroundPannerTest pattern);
  the external changes are synchronous command invocations on the same thread, and the one
  "still stale before the tick" assertion is read before any event processing, so no real timer can have
  fired. Values asserted (0.75, 0.25) are exact in binary floating point and in the cell's two-decimal
  text. No skip of any kind.
- At the cause and complete: the missing piece was a refresh path; `fill()` is the single read the window
  ever did, and all three entries into it are now covered - construction (:166), own cell action (:216,
  unchanged), the periodic tick (:175) and the raise re-read (:237). Both callers of `showRoutingMatrix`
  (mode bar, MixerWindows menu) go through the one function. `RoutingMatrixModel` is untouched, so the
  sparse-model tests in MixerWindowsTest/MixerModesTest still pass (test-10.log). Siblings checked:
  EqCompare and MaskingReport also read `routing.matrix` once (see Other findings) but are different
  windows outside this finding.
- No collateral: no project/save format, no command and no schema changed; `routing.matrix` itself is
  untouched and still NotMutating. A failed read behaves exactly as before (status line, last model kept);
  an unchanged read now skips the model reset (the only visible difference, and it only preserves
  selection/scroll). The 500 ms tick runs only while the dialog exists, on the GUI thread, doing the same
  read the constructor already did; nothing was added to any audio/render path (no allocation, lock or
  log there - this TU has none), and no control command was added, so the ControlCommandsSnapshot canary
  does not move. Undo is untouched: the commands exercised keep their single-step inverses, verified by
  MixerToolsTest in the final run. Local TSan does not run on this box; races were reasoned about: the
  timer is a child of the dialog, fires on the GUI thread, and `fill()` reads the mixer exactly as the
  constructor path always did.
- ALREADY-FIXED / FALSE-POSITIVE item: not applicable (verdict FIXED/REAL; evidence above).
- Registration and gates: MixerRoutingMatrix.cpp was already in tests/fork-sources.txt; the new companion
  test file is registered in tests/CMakeLists.txt, tests/fork-sources.txt and tests/all-sources.txt in
  this commit, lists end with a newline, and feature_check.py run 2 is EXIT=0 with every gate PASS
  (gates-2.log). The first gates run's file-length FAIL was fixed by the split, not by touching any limit.

## Other findings

- Two sibling one-shot readers go stale the same way and were left alone (outside this finding):
  EqCompare's channel combos (src/gui/MixerWindows.cpp:200) and MaskingReport's channel list
  (src/gui/MixerMaskingReport.cpp:99) are filled once at construction and never re-read.
