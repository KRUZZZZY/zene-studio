FIXED

# 5387: Automation Off or global Read-off can detach controller values

## Verdict and evidence

REAL, fixed at the cause in `Song::processAutomations`.

Before (`src/core/Song.cpp:880`, pre-fix):
`model->setUseControllerValue(isRecording)` ran unconditionally for every
model in the frame's automated values, before the gates at pre-fix
`Song.cpp:887` (`automationMode() != Off` and
`AutomationSwitches::instance().reads()`). For a non-recording model that is
`setUseControllerValue(false)`. `AutomatableModel::setUseControllerValue(false)`
(`src/core/AutomatableModel.cpp:1201-1206`) clears `m_useControllerValue`
whenever the model has a controller connection, and `value()`
(`include/AutomatableModel.h:225-239`) then stops reading the controller.
So in Off mode, or with the song-wide reads off, no automation was applied
but a controller-linked parameter still lost its controller for as long as
its clip supplied a value that tick.

After (`src/core/Song.cpp:895-919`): the same two gates decide, in one
place, whether this tick reads automation into the model.
`isRecording` -> controller use on (unchanged); reading (not recording,
mode not Off, switches read) -> controller use off, then apply (unchanged);
neither -> controller is not displaced by automation this tick: a model
already following its controller is left alone, and a model a previous Read
tick detached is handed back with `setUseControllerValue(true)` under an
`if (!model->useControllerValue())` guard, so the hand-back is a one-tick
change, not a signal per tick (the same hand-back the restore loop at
`Song.cpp:851-861` does when a clip ends, and `Song::stop()` at
`Song.cpp:1323-1334` does on stop; both unchanged).

Siblings checked, no change needed:

- `Song::buildAutomationRamps` already gates both conditions before
  publishing (`Song.cpp:1652` song-wide reads, `Song.cpp:1720-1724` Off)
  and never touches controller-use state, so sample-accurate ramps cannot
  detach either; `SampleAccurateAutomationTest` passes unchanged.
- The recording decision (`Song.cpp:826`, `AutomationSwitches::writesAt`)
  is a separate switch and was not touched; a recording Off control still
  records and stays on its controller (pinned by a leg of the new test).

## Regression tests (RED first)

`tests/src/core/AutomationModesTest.cpp`, three new slots driving the real
`Song::processNextBuffer()` path with a dummy controller attached (the
detach branch is a no-op without a connection, `AutomatableModel.cpp:1201`):

- `testOffModeKeepsControllerValue` - Read sensitivity leg (detaches,
  applies 0.5), Off leg (must stay attached, manual 0.25 stands), and an
  Off-but-recording leg (must stay attached).
- `testGlobalReadOffKeepsControllerValue` - reads-on sensitivity leg,
  then `AutomationSwitches::set(false, true, false)` (must stay attached).
- `testSwitchingToOffHandsControlBackToController` - Read tick detaches,
  switch to Off mid-playback, next ticks must hand the control back.

Deterministic only: `processNextBuffer()` is driven synchronously (the
dummy device thread is stopped in this file's `initTestCase`), no sleeps,
no wall clock. New functions' CCN (lizard, `lizard-test.log`): the three
tests are 1, 1 and 2; the helpers are 1.

Commands and EXIT codes (logs in `5387.r1/logs/`):

- `build-1-red.log` EXIT=2, `build-2-red.log` EXIT=2: first test drafts did
  not compile (`publishedValue()` is private; `value<float>()` spelled
  wrong for `FloatModel`). Fixed in the test before any RED claim.
- `build-3-red.log` EXIT=0;
  `ctest -R AutomationModesTest` from `build/tests` -> `test-1-red.log`
  EXIT=8: exactly the three new tests FAIL ('off.usesController',
  'readsOff.usesController', 'off.usesController' returned FALSE), all 23
  other slots pass. This is the bug reproduced.
- `build-4-green.log` EXIT=0 (AutomationModesTest +
  ControlAutomationModesTest targets);
  `test-2-green.log` EXIT=8: AutomationModesTest passes; ControlAutomation-
  ModesTest fails only because `tripleoscillator`/`amplifier` were not
  built in this tree ("no automatable device parameter ... LMMS_TEST-
  PLUGIN_DIR"). `build-5-plugins.log` EXIT=0 builds them;
  `test-3-green-family.log` EXIT=0: both tests in the `-R AutomationModesTest`
  family pass. `build-6-zene.log` EXIT=0.
- Reverse-patch proof (procedure 4b): `git diff -- src/core/Song.cpp >
  logs/fix.patch` EXIT=0, `git apply -R .../fix.patch` EXIT=0,
  `build-7-redproof.log` EXIT=0, `test-4-redproof.log` EXIT=8 (the same
  three new tests fail without the product change); `git apply
  .../fix.patch` EXIT=0, `build-8-greenproof.log` EXIT=0,
  `test-5-greenproof.log` EXIT=0.
- Siblings: `build-9-siblings.log` EXIT=0,
  `test-6-siblings.log` EXIT=0 -
  `SampleAccurateAutomationTest`, `AutomationPrepassProofTest`,
  `AutomatableModelTest` all pass with the fix.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
<worktree>` -> `feature-check-1.log` EXIT=0:

```
feature-check kads-5387 (base 8e48d6bd3, 2 changed files; logs in .../build/feature-check)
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

No header changed, no new product file, no registration change needed
(both files were already registered; the fork-sources gate passes).
Realtime: `processAutomations` is audio-thread code; the change adds no
allocation, lock or log - one `reads()` atomic load that the old code also
performed in the apply condition (same short-circuit order), one plain
bool read of the same flag `value()` already reads on this thread, and a
`setUseControllerValue(true)` call only on the tick where the state
actually changes (the existing recording and clip-end paths already call
it on this thread). No control command added; undo untouched. Saved-data
behaviour: nothing persisted changes; a project loads and renders exactly
as before except that Off/read-off parameters keep following their
controllers, which is the reported bug.

## Self-check

- RED/GREEN proven both ways above (`test-1-red.log` EXIT=8 before the
  fix; `test-4-redproof.log` EXIT=8 with the product change reversed;
  `test-5-greenproof.log` and `test-3-green-family.log` EXIT=0 with it).
  The sensitivity legs (Read detaches and applies 0.5) prove the harness
  drives the detach, so a green Off leg cannot pass by the apply pass
  never running.
- Proof manifest (`5387.r1/logs/proof.json`): one `regression-test`
  artifact (test file, test name, red/green commands and exits 8/0) and
  one `state-sequence` artifact, because `src/core/Song.cpp` changed.
  States, in order, from `testOffModeKeepsControllerValue`: Read tick
  (controller detached, automation applied) -> stop and manual value ->
  Off ticks (controller attached, manual value stands) -> recording clip
  (controller attached). No `src/gui` file changed, so no screenshot is due.
- Deterministic: synchronous `processNextBuffer()` driving only; the
  attach/detach of the dummy controller happens on the test thread
  between periods. No sleeps, no timing, no races introduced. Local TSan
  does not run on this box; the only new read is the plain
  `m_useControllerValue` flag, which `value()`/`valueBuffer()` already
  read on the render thread (`AutomatableModel.h:225`,
  `AutomatableModel.cpp:974`), and it is written only by this same pass
  and the existing restore paths.
- Cause and completeness: the gates that skip the apply now also gate
  the detach, for both Off and song-wide read-off, including the
  transition case (Read -> Off mid-clip hands back immediately, pinned
  by `testSwitchingToOffHandsControlBackToController`). Recording and
  reading paths keep their exact previous controller-use behaviour.
- No collateral: no schema, save format, command, id or limit changed.
  Clip-end and stop hand-back are untouched and still run for every
  cached model, including Off models (they remain in
  `m_oldAutomatedValues` exactly as before).
- Completion check (`submit-check-1.log`): EXIT=0, `RESULT: PASS -
  submit`, no FAIL lines. Its ASK items are the five bullets above, plus:
  the ALREADY-FIXED/FALSE-POSITIVE item does not apply - the verdict is
  FIXED, the bug reproduced RED above, and the pre-fix evidence is
  `Song.cpp:880` (detach before the gates) with the effect at
  `AutomatableModel.cpp:1201-1206`.

## Other findings

- None.
