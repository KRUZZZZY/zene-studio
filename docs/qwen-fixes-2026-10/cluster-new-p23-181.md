FIXED

## Evidence and decision

The finding is **REAL**. Before the change, `NeuralAmpControlDialog::loadModel` returned early when the
path field was empty (`plugins/NeuralAmp/NeuralAmpControlDialog.cpp:103-106` at base `e7d694fc0`), so the Load
button never called `NeuralAmpControls::setModelPath`. The field therefore showed no model while the
effect kept running the previously published one, and the status label kept naming it.

That contradicts the contract the rest of the stack already implements:

- `plugins/NeuralAmp/NeuralAmpEffect.h:81-83` - "An empty path clears the published model instead of
  leaving the previous one active."
- `plugins/NeuralAmp/NeuralAmpEffect.cpp:195-201` - an empty request goes to `clearModel()`;
  `:180-192` publishes `nullptr` (the audio goes dry) and sets the status to `no model loaded`.
- `plugins/NeuralAmp/NeuralAmpControls.cpp:46-52` - `loadSettings` forwards an empty model attribute
  for exactly this reason, and the existing case `loadingASettingWithoutAModelClearsTheLoadedModel`
  (`tests/src/plugins/NeuralAmpModelLoadTest.cpp:308`) already pins it.

The fix is at the cause: `loadModel()` now forwards the trimmed path in both cases and shows the state
the request asks for, `no model loaded` for an empty one
(`plugins/NeuralAmp/NeuralAmpControlDialog.cpp:100-108`). `browseForModel()` is the only other caller
and only calls `loadModel()` for a non-empty picked path, so a cancelled browse still changes nothing.

The regression is two cases in the existing NeuralAmp test file,
`tests/src/plugins/NeuralAmpModelLoadTest.cpp:442-499`:
`emptyPathLoadClearsTheModelTheDialogShows` loads a real fixture model through the dialog's Load
button, clears the field, clicks Load again, and requires the control's recorded path to be empty, the
effect's status to become `no model loaded`, the rendered audio to be dry, and the dialog's status
label to show the cleared state. `whitespaceOnlyPathLoadClearsTheModel` pins the trim: a field holding
only spaces is an empty request too. The file's test main moved from `QTEST_GUILESS_MAIN` to
`QTEST_MAIN` because the subject is a `QWidget` (the same pattern as `ClapInstrumentViewTest`); the
test target already registers `QT_QPA_PLATFORM=offscreen`.

## Evidence table

| Check | Exact command | Result |
|---|---|---|
| Test-only RED | `cmake --build build --target NeuralAmpModelLoadTest -j4` then `ctest -R NeuralAmpModelLoadTest --output-on-failure` (from `build/tests`); logs `build-1.log`, `test-1-red.log` | build EXIT=0; test EXIT=8; 9 passed, 2 failed - both new cases fail at `controls->modelPath().isEmpty()` |
| Product fix GREEN | `cmake --build build --target NeuralAmpModelLoadTest -j4`; logs `build-2.log`, `test-2-green.log` | build EXIT=0 (also rebuilt `libneuralamp.so`); test EXIT=0 |
| Required reverse-patch RED | `git diff -- plugins/NeuralAmp/NeuralAmpControlDialog.cpp > .../fix.patch` (EXIT=0), `git apply -R .../fix.patch` (EXIT=0), rebuild (`build-6-reverted.log`, EXIT=0), `ctest` (`test-7-red-reverted.log`) | EXIT=8; 9 passed, 2 failed |
| Required reapply GREEN | `git apply .../fix.patch` (EXIT=0), rebuild (`build-7-restored.log`, EXIT=0), `ctest` (`test-8-green-restored.log`) | EXIT=0; 1/1 passed |
| Affected family | `ctest -R NeuralAmp --output-on-failure`; `test-6-family.log` | EXIT=0; 8/8 passed |
| GUI entry point driven | `./NeuralAmpModelLoadTest emptyPathLoadClearsTheModelTheDialogShows whitespaceOnlyPathLoadClearsTheModel` with `ZENE_NAM_SHOT_DIR=.../shots`; `test-9-dialog-driver.log` | EXIT=0; 4 passed; shots `new-p23-181-loaded.png`, `new-p23-181-cleared.png` |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`; `gate-1.log` | EXIT=0; every row PASS, complexity and file-length report no new item |

`test-3-family.log` and `test-5-family.log` are the two setup runs: the other NeuralAmp binaries
(`nam_harness`, `NeuralAmpWavInputTest`, `NeuralAmpProfileArgumentsTest`,
`NeuralAmpAllocProbeArgumentsTest`, `NeuralAmpHarnessBlockCount`) are `EXCLUDE_FROM_ALL` and were not
built in this tree, so those runs reported them `Not Run` (EXIT=8). They were built with
`build-3-family-targets.log` and `build-5-family-targets.log` (both EXIT=0) before the 8/8 run.

## Test matrix

- Normal path: a valid fixture path typed into the real field and applied with the real Load button
  loads the model, the audio is processed, and the label polls to `loaded B [...]`.
- Failure path: the dialog forwards whatever it is given; a missing file reaches the effect's existing
  `load failed: ...` status path unchanged (`NeuralAmpEffect.cpp:216-220`), and the previous model is
  kept. No new check or limit was added to that path.
- Exhaustion: the changed code has no allocation or resource bound; the control and effect keep their
  existing one-worker request slot.
- Reconfiguration: clearing does not depend on the sample-rate compatibility gate; `clearModel()`
  publishes `nullptr` before any rate check (`NeuralAmpEffect.cpp:180-192`).
- Audio thread: nothing in `processImpl()` changed. The empty request clears through the effect's
  existing worker/`publishModel` path, which waits for the audio thread to leave `processImpl()` before
  freeing the old model (`NeuralAmpEffect.cpp:292-310`). The test asserts the audio is dry after the
  clear.
- Platforms: C++20 Qt 5.15/6 API only (`findChildren`, `QPushButton::click`, `QWidget::grab`,
  `qEnvironmentVariable`); no Qt-6-only call, no Windows-specific code; the ctest already sets the
  offscreen platform.

## Commands and exit codes

Build commands ran from the worktree root; each command wrote its own `EXIT=` line:

- `cmake --build build --target NeuralAmpModelLoadTest -j4` -> `build-1.log` EXIT=0
- `cmake --build build --target NeuralAmpModelLoadTest -j4` -> `build-2.log` EXIT=0
- `cmake --build build --target NeuralAmpWavInputTest NeuralAmpProfileArgumentsTest NeuralAmpAllocProbeArgumentsTest nam_harness -j4` -> `build-3-family-targets.log` EXIT=0
- `cmake --build build --target NeuralAmpModelLoadTest -j4` -> `build-4-rebuild-test.log` EXIT=0
- `cmake --build build --target NeuralAmpHarnessBlockCount -j4` -> `build-5-family-targets.log` EXIT=0
- `cmake --build build --target NeuralAmpModelLoadTest -j4` (reverted product) -> `build-6-reverted.log` EXIT=0
- `cmake --build build --target NeuralAmpModelLoadTest -j4` (restored product) -> `build-7-restored.log` EXIT=0

Test commands ran from `build/tests`:

- `ctest -R NeuralAmpModelLoadTest --output-on-failure` -> `test-1-red.log` EXIT=8 (original code, intended RED)
- `ctest -R NeuralAmpModelLoadTest --output-on-failure` -> `test-2-green.log` EXIT=0
- `ctest -R NeuralAmp --output-on-failure` -> `test-3-family.log` EXIT=8 (family binaries not built yet)
- `ctest -R NeuralAmp --output-on-failure` -> `test-5-family.log` EXIT=8 (`NeuralAmpHarnessBlockCount` not built yet)
- `ctest -R NeuralAmp --output-on-failure` -> `test-6-family.log` EXIT=0 (8/8)
- `ctest -R NeuralAmpModelLoadTest --output-on-failure` -> `test-7-red-reverted.log` EXIT=8 (required reverse-patch RED)
- `ctest -R NeuralAmpModelLoadTest --output-on-failure` -> `test-8-green-restored.log` EXIT=0 (required reapply GREEN)

The reverse-patch sequence recorded in `revert.log` and `reapply.log`:

- `git diff -- plugins/NeuralAmp/NeuralAmpControlDialog.cpp > $LOGDIR/fix.patch` - EXIT=0
- `git apply -R $LOGDIR/fix.patch` - EXIT=0
- `git apply $LOGDIR/fix.patch` - EXIT=0

The gates ran from the worktree root:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-181` -> `gate-1.log` EXIT=0, `RESULT: PASS`.

## Self-check

- **Regression red/green:** `test-1-red.log` (before any product change) exits 8 and names both new
  cases at `controls->modelPath().isEmpty()`. The required reverse-patch run `test-7-red-reverted.log`
  exits 8 again, and `test-8-green-restored.log` exits 0 with the patch applied. The GREEN run also
  shows the seven pre-existing cases of the same file passing under the new `QTEST_MAIN`.
- **Determinism:** the decisive assertion is synchronous on the click
  (`NeuralAmpControls::modelPath()`, `NeuralAmpControls.cpp:55-58`); no sleep and no duration is
  asserted. The eventual checks poll two published states with the file's existing bounded `waitFor`
  helper: the effect's mutex-guarded status string (`NeuralAmpEffect::modelStatus`,
  `NeuralAmpEffect.cpp:320-324`) and the dialog's own 500 ms status poll, which only runs while the
  event loop is pumped by `QTest::qWait`. The fixtures are generated `.nam` files; the only test seam
  is the existing `NeuralAmpControls`/`NeuralAmpEffect` state, not a clock.
- **Cause and callers:** `loadModel` is connected to the Load button
  (`NeuralAmpControlDialog.cpp:73-74`) and called by `browseForModel` only for a non-empty selection
  (`:92-96`). Its only action is `NeuralAmpControls::setModelPath` (`NeuralAmpControls.cpp:61-65`),
  whose only caller in the tree is this dialog; `loadSettings` calls the effect directly and already
  forwarded empty. `NeuralAmpEffect::setModelPath`'s other caller is the constructor's `LMMS_NAM_MODEL` default
  (`NeuralAmpEffect.cpp:79-89`); the empty branch there is unchanged. `saveSettings` still writes the
  control's path verbatim, so after a clear it writes `model=""` - the value `loadSettings` already
  reads back as "no model".
- **Collateral damage:** no save/load format, parser, limit, or audio path changed. A project with a
  model attribute loads exactly as before (existing cases `theFinalRequestedModelWins`,
  `loadingASettingWithoutAModelClearsTheLoadedModel`, `aModelTrainedAtAnotherRateIsNeverProcessed` and
  the allocation case all still pass in `test-6-family.log`). The only behaviour that changed is the
  empty Load click: it now performs the clear the effect already documents instead of doing nothing.
- **Undo, commands and realtime:** no command, control-command snapshot, or undo code was touched; the
  change is a GUI slot. No code on the audio thread was added or changed, and the test measures the
  audio result rather than the widget's word for it.
- **GUI entry point:** the changed entry point is the dialog's Load button. The driver test clicks the
  real `QPushButton` found in the real `NeuralAmpControlDialog`, after typing into the real
  `QLineEdit`, and records the resulting widget state in `new-p23-181-loaded.png` (path shown,
  `loaded B [WaveNet 0.5.0] ...`) and `new-p23-181-cleared.png` (empty field, `no model loaded`).
- **Verdict evidence:** REAL is supported by the base commit's early return
  (`git show e7d694fc0:plugins/NeuralAmp/NeuralAmpControlDialog.cpp`, lines 103-106) and the contract at
  `plugins/NeuralAmp/NeuralAmpEffect.h:81-83`; the reverse-patch test fails when that early return is
  restored.

## Other findings

- The dialog's status label only refreshes on its 500 ms poll (`NeuralAmpControlDialog.cpp:77-79,
  111-114`), so after a successful load it can show `loading...` for up to half a second. This is
  pre-existing and was not changed; the regression waits for the poll instead of asserting on it.
- One new user-visible string is translated (`tr("no model loaded")`); the rest of the status text the
  label displays comes from the effect untranslated. Left as-is to avoid changing unrelated strings.
