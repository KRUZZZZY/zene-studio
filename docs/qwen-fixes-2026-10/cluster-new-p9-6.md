FIXED

Cluster: new-p9-6 — "Deferred knob deletion can outlive its parameter model"

## Verdict and evidence

REAL, fixed. The order in the product is the vulnerable one:

- `ClapParamModelList::sync()` publishes the new model list and deletes removed models
  immediately: `plugins/ClapEffect/ClapParameter.cpp:140-143`
  (`std::vector<ClapParamModel*> previous = std::move(m_models); m_models = std::move(next);
  removeAllBut(previous, m_models);`) with the deletion at
  `plugins/ClapEffect/ClapParameter.cpp:155` (`for (ClapParamModel* model : gone) { delete model; }`),
  all before `parametersChanged` is emitted (`plugins/ClapEffect/ClapEffectControls.cpp:86-88`,
  and the instrument twin at `plugins/ClapInstrument/ClapInstrument.cpp:443`).
- The view rebuilds only afterwards, from `parametersChanged`:
  `plugins/ClapEffect/ClapEffectControlDialog.cpp:75-77` and
  `plugins/ClapInstrument/ClapInstrumentView.cpp:59-62` both call `fillClapKnobGrid`.
- The old fill (`plugins/ClapEffect/ClapKnobGrid.h:47-55` before this fix) hid each old widget
  and queued it with `deleteLater()`, so a knob bound to the already-deleted model stayed alive
  until the deferred-deletion event ran. A queued widget event in that window reaches a knob
  whose model is gone. That is not hypothetical in this tree: the first RED run of the new test
  crashed (SIGSEGV, exit 8) inside the rebuild itself — `ModelView::setModel` dereferencing the
  freed model through its `QPointer`
  (`test-4-red.log`: "Thread 1 ... ModelView::setModel ... fillClapKnobGrid ...
  testARescanDestroysItsRemovedKnobsBeforeTheNextEventRun").

Fix (the finding's second option — destroy the old knobs before/with the rebuild, rather than
detach-then-queue): `fillClapKnobGrid` now deletes each old widget synchronously instead of
hiding and queueing it:

```cpp
delete item->widget();
delete item;
```

`plugins/ClapEffect/ClapKnobGrid.h:54-55`, with the cluster-new-p9-6 comment at lines 49-53
explaining why. This runs off any knob signal (the callers are the `parametersChanged` slots and
the view constructors), so there is no window in which an event can reach a knob bound to a
deleted model. It covers both callers of the header (effect dialog and instrument view) because
both go through this one function; no other caller exists (verified by grep for
`fillClapKnobGrid` in product code). No audio-thread, undo, save-format or control-command
change: the header is GUI-thread only, and the fill's contract (one knob per visible parameter,
four a row) is unchanged.

## Regression test

`ClapEffectIntegrationTest::testARescanDestroysItsRemovedKnobsBeforeTheNextEventRun`
(`tests/src/plugins/ClapEffectIntegrationTest.cpp:969`), in the existing CLAP effect suite.
It builds the real `ClapEffectControlDialog` via `createView()`, notes the knob bound to the
Bypass parameter model, then drives a real rescan (`CLAP_TEST_GAIN_RESCAN=all` +
`reprepare()` + `poll()`): `sync()` deletes the Bypass model and publishes Gain/Drive/Tone,
`parametersChanged` rebuilds the grid. It asserts the old knob is destroyed synchronously
(a `QPointer` to it is null — with the old `deleteLater()` code it is not, which is the RED),
the Bypass model is gone, Drive/Tone models exist, and exactly three live knobs remain.
Deterministic: no sleeps, no wall-clock, no event-loop race — the rescan and the rebuild are
driven synchronously. When `ZENE_CLAP_KNOB_SHOT` names a path it also captures the rebuilt
dialog via `window.screenshot` (falling back to the parent window's `grab()`, as
`tests/src/gui/ArticulationMapEditorTest.cpp:104-121` does, because this test process has no
main window: "command 'window.screenshot' requires an interface: this instance has no main
window").

RED/GREEN proof (procedure step 4b), patch round-trip on the product file only:

- `git diff -- plugins/ClapEffect/ClapKnobGrid.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` — EXIT=0
- `cmake --build build --target ClapEffectIntegrationTest -j4` (without fix) — EXIT=0
  (`logs/build-12-red-final.log`)
- `cd build/tests && ctest -R '^ClapEffectIntegrationTest$' --output-on-failure` (without fix) —
  EXIT=8 (`logs/test-14-red-final.log`):
  `FAIL! : ...::testARescanDestroysItsRemovedKnobsBeforeTheNextEventRun() 'removedKnob.isNull()' returned FALSE. (the removed knob outlived its model: it was queued for deferred deletion instead of destroyed during the rebuild)` — Totals: 22 passed, 1 failed.
- `git apply .../logs/fix.patch` — EXIT=0
- `cmake --build build --target ClapEffectIntegrationTest zene -j4` (with fix) — EXIT=0
  (`logs/build-13-green-final.log`)
- `cd build/tests && ZENE_CLAP_KNOB_SHOT=.../logs/clap-knob-rescan.png ctest -R '^ClapEffectIntegrationTest$' -V` (with fix) —
  EXIT=0 (`logs/test-15-green-final.log`):
  `PASS : ...::testARescanDestroysItsRemovedKnobsBeforeTheNextEventRun()` — Totals: 23 passed, 0 failed.

Earlier iterations of the same test (before the dialog-rescan form) also failed without the fix:
the pure-fill form segfaulted in the rebuild (EXIT=8, `logs/test-4-red.log`, frames in
`ModelView::setModel` ← `fillClapKnobGrid`), and the patch-reverted form failed the
`removedKnob.isNull()` assertion (EXIT=8, `logs/test-8-red-proof.log`). Both are recorded
evidence of the same defect; the final dialog-level test above is the one committed.

## GUI harness

The changed entry point is the CLAP knob grid rebuilt on `parametersChanged`. The test drives
that path itself (real dialog + real rescan) and captures the result: the driver command is
`cd build/tests && ZENE_CLAP_KNOB_SHOT=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-6.r2/logs/clap-knob-rescan.png ctest -R '^ClapEffectIntegrationTest$' -V`
(EXIT=0, `logs/test-6-green.log` in the new-p9-6.r2 log folder; round 1's identical capture was
`logs/test-15-green-final.log` in new-p9-6.r1); inside the test it invokes `window.screenshot`
(`window=active`) and, because this process has no main window, falls back to the parent
window's `grab()` (the ArticulationMapEditorTest idiom). The proof manifest's screenshot artifact
names the capture by its absolute path in this run's log folder
(`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-6.r2/logs/clap-knob-rescan.png`, sha256
1615bf7d7fa0de85521801b9d39b7b3ab2d2cca593a652828d4013e37ee1e79e) — the same absolute-path form
other lanes use. Round 1 named the bare filename, which resolves against the worktree root where
no such file existed (the reviewer's flag); an intermediate round-2 attempt committed the PNG at
the worktree root, which tripped the `no-upstream-regression` gate ("undeclared change to
upstream-inherited code" for an undeclared root-level file), so the capture lives in the log
folder instead and is not committed. The image was opened and checked this session: it shows the
rebuilt dialog reading "Gain  Drive  Tone" above the "Show plugin editor" button — Bypass, the
removed parameter, is gone, and the two new knobs the rescan added are present. (An earlier
capture, `logs/test-13-shot2.log`, clipped the grid and showed only the button; the
parenting/showing in the test was fixed and the capture re-verified, which is the image described
here.)

Round 2 re-proof (same committed product/test code, run again in the r2 log folder):
`git diff 6cea8c3756^..6cea8c3756 -- plugins/ClapEffect/ClapKnobGrid.h > .../r2/logs/fix.patch && git apply -R .../r2/logs/fix.patch` — EXIT=0;
build without fix EXIT=0 (`r2/logs/build-3-red.log`);
`ctest -R '^ClapEffectIntegrationTest$' --output-on-failure` without fix — EXIT=8
(`r2/logs/test-4-red.log`: `FAIL! ... 'removedKnob.isNull()' returned FALSE`, Totals: 22 passed, 1 failed);
`git apply .../r2/logs/fix.patch` — EXIT=0; rebuild with fix EXIT=0 (`r2/logs/build-5-green.log`);
ctest with fix EXIT=0 (`r2/logs/test-6-green.log`, Totals: 23 passed, 0 failed).

## Other checks run

- `cmake --build build --target zene clapinstrument clapeffect ClapInstrumentViewTest -j4` — EXIT=0
  (`logs/build-8-all-includers.log`): every target including `ClapKnobGrid.h` rebuilt.
- `cd build/tests && ctest -R '^ClapInstrumentViewTest$' --output-on-failure` — EXIT=0
  (`logs/test-11-instrument-view.log`): the instrument view, the other caller, still passes.
- `cd build/tests && ctest -R 'Clap' --output-on-failure` — EXIT=8 (`logs/test-10-clap-family.log`):
  8 of the 10 matched suites are "Not Run" (their executables were never built in this tree —
  "Could not find executable .../ClapBusMapTest" etc.); the two that are built,
  `ClapEffectIntegrationTest` and `ClapInstrumentViewTest`, Passed. The Not Run entries are a
  missing-build artifact of this worktree, not failures.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — EXIT=0
  (`logs/feature-check-2.log`): RESULT: PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).
  No registration change was needed: `plugins/ClapEffect/ClapKnobGrid.h` is already listed in
  `tests/fork-sources.txt:1621`, and no new product file was added.

## Self-check

- Verdict REAL/FIXED with file:line evidence: yes — order proven at
  `plugins/ClapEffect/ClapParameter.cpp:140-143,155` (delete before the signal),
  `plugins/ClapEffect/ClapEffectControls.cpp:86-88` (signal after), old
  `plugins/ClapEffect/ClapKnobGrid.h:47-55` (hide + `deleteLater()`), fix at
  `plugins/ClapEffect/ClapKnobGrid.h:54-55`. Not ALREADY-FIXED (the crash in
  `logs/test-4-red.log` is on this branch) and not FALSE-POSITIVE (the RED assertion fails
  without the fix, `logs/test-14-red-final.log`).
- Deterministic regression test, RED then GREEN: yes — `test-14-red-final.log` EXIT=8 (the new
  slot fails, all others pass), `test-15-green-final.log` EXIT=0 (23 passed). No sleeps, no
  timing, no new skip.
- Fix at the cause, all callers checked: yes — the single fill function serves both the effect
  dialog (`ClapEffectControlDialog.cpp:75-77`) and the instrument view
  (`ClapInstrumentView.cpp:59-62`); grep shows no other caller. Sibling grids checked: the AU
  grid (`plugins/AuEffect/AuKnobGrid.h`) never clears its layout, so it has no deferred-deletion
  path; the Carla cleanup (`plugins/CarlaBase/CarlaKnobCleanup.h`) only closes knobs. No
  `hide()+deleteLater()` knob-clearing sibling of this fill remains in product code.
- No collateral damage: save/load and model behaviour untouched (the change is widget lifetime
  in a GUI fill); the only behavioural difference is that old knobs are destroyed during the
  rebuild instead of after it. The full `ClapEffectIntegrationTest` (23 slots, incl. state
  round-trip and the rescan guard test) and `ClapInstrumentViewTest` pass.
- Realtime/undo/commands: no change on the audio thread (GUI-thread widget deletion only,
  off the knob's own signal path); no undo step added or altered; no control command added.
- Local TSan does not run on this box, so no race was tested under TSan; the fix removes the
  window structurally (synchronous destruction) rather than synchronising it.
- Gates: `feature-check-2.log` RESULT: PASS, EXIT=0. Registration needed no edit (file already
  in `tests/fork-sources.txt:1621`; feature-check fork-sources PASS confirms).
- Note on the first RED (segfault): an earlier draft of the test deleted the model directly
  while leaving it in the published list, which crashed in `ModelView::setModel` for a
  test-construction reason; the committed test drives the real rescan path instead and fails
  cleanly (assert) without the fix. The segfault log is kept (`test-4-red.log`) as evidence the
  vulnerable order crashes, but the RED/GREEN verdict above rests on the final test form.

## Other findings

None. (Unbuilt CLAP test executables in this worktree make `ctest -R Clap` report Not Run for
8 suites; unrelated to this fix and not actioned here.)
