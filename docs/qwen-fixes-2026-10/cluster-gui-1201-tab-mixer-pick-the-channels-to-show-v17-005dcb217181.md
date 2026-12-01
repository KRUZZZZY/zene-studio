FIXED

# Cluster gui-1201-tab-mixer-pick-the-channels-to-show-v17-005dcb217181 — the channel picker has no empty state

## Verdict: REAL

The picker builds its checklist from channel 1 upward and never offers the master
(`src/gui/ChannelPickDialog.cpp:66`, `for (int i = 1; i < mixer->numChannels(); ++i)`), and the factory project
has only the master (`data/projects/templates/default.mpt:55-58`: one `<mixerchannel num="0" name="Master">`).
`Engine::mixer()->numChannels()` is therefore 1 in a fresh project, the loop body never runs, and the dialog
was a `QDialog` whose only content was an empty `QListWidget` (no row, no text) with OK disabled and nothing
saying why. That is the sweep's "large blank dialog with no visible title or empty-state explanation".

The transient selection the finding doubted is intended and untouched: `include/MixerViewOptions.h:115-117`
("interface state - never saved"), so persistence is not part of this defect.

The dialog is the single entry point for all four callers, so the cause is in the dialog, not in the button:

| caller | line |
| --- | --- |
| `src/gui/MixerModeBar.cpp` — Pick... ("Pick the channels to show", the sweep's control, tooltip at :124-125) | `pickChannels(this, tr("Channels to Show"), QString())` at :216 |
| `src/gui/EffectDeviceMenu.cpp` — Copy to Channels..., Copy Chain to Channels... | :93 |
| `src/gui/shell/ShellCommandMenus.cpp` — Adjust Channels Together | :431 |
| `src/gui/shell/ShellCommandMenus.cpp` — Route Channels Here / Send Channels Here | :442 |

## The fix

`src/gui/ChannelPickDialog.cpp` only (+23 lines, no header, no other product file):

- `emptyStateLabel()` (:44-53) builds a wrapped `QLabel` named `channelPickEmptyState`:
  "No channels to choose from. / The master is never offered here; add a channel in the mixer, then pick again."
- `pickChannels()` (:75-80) adds that label in place of the checklist and hides the empty `QListWidget`
  when it has no row, so the dialog is the explanation and OK/Cancel instead of a blank box.

Nothing else moves: the rows, their text, `Qt::UserRole` id, item flags, the OK-needs-a-tick wiring and the
"cancel returns nothing" contract are byte-for-byte the lines they were. No control command, nothing on the
audio thread, no saved data, no undo step (a dialog that only reads `Engine::mixer()`).

## Test matrix

| path | case | where |
| --- | --- | --- |
| empty (fresh project) | click the Mixer bar's Pick..., 0 rows, the explanation visible, the checklist hidden, OK disabled, dialog captured, cancel leaves filter+selection as they were | `ChannelPickDialogTest::anEmptyPickerSaysWhyItHasNothingToShow` |
| exhaustion / reconfiguration | one channel besides the master and the caller leaves it out → same explanation, checklist still hidden | `ChannelPickDialogTest::theOnlyOtherChannelLeftOutIsExplainedToo` |
| normal | 3 channels, one excluded: 1 row, no empty state, checklist visible, OK disabled then enabled after a tick | `ChannelPickDialogTest::aPickerWithChannelsToTickShowsNoEmptyState` |
| failure | a dialog that never appears fails the case instead of passing silently (`onceModal`'s `QTest::qFail`) | helper in the same file |
| audio thread | not touched: the diff has no process/play/period path, no allocation or lock added (dialog code, UI thread) | `git diff` |
| platforms | `QLabel`, `QVBoxLayout`, `hide()`; no Qt-6-only API, no absolute-path test | `git diff` |

The test drives the widget itself (`QTest::mouseClick` on `mixerModePickSelected`), not the command behind it,
and reads the dialog the click opens.

## RED, then GREEN (step 4)

```
cmake --build <worktree>/build --target ChannelPickDialogTest -j 4        build-16-casethree.log EXIT=0
cd build/tests && QWEN_CAPTURE_DIR=<logs> \
  ctest -R 'ChannelPickDialogTest|EffectDeviceMenuTest' --output-on-failure -V
                                                                        test-15-family-casethree.log EXIT=0
```

All three cases of `ChannelPickDialogTest` PASS there (`anEmptyPickerSaysWhyItHasNothingToShow`,
`theOnlyOtherChannelLeftOutIsExplainedToo`, `aPickerWithChannelsToTickShowsNoEmptyState`) beside the pre-existing
`EffectDeviceMenuTest`. RED without the fix is `4b` below.

The first RED run (`test-3-red.log`, EXIT=8) had the same case inside `tests/src/gui/EffectDeviceMenuTest.cpp`;
gate 7 (file-length) refused that file at 522 counted lines, so the regression moved to its own file
(`build-9-newtest.log`, `feature-check-1.log` — the FAIL that caused the move). An earlier attempt also hung the
suite because a `QVERIFY` inside a modal handler returned before the dialog was closed (`test-2-single.log`,
killed by `timeout`); the final file records facts in the handler and closes the dialog before asserting.

## 4b — the test catches the bug (product patch only, tests untouched)

`logs/4b-commands.log`, copies verbatim:

```
git show 5a6b1081bf -- src/gui/ChannelPickDialog.cpp > logs/fix.patch  EXIT=0
git apply -R logs/fix.patch  EXIT=0
cmake --build (reverted)  EXIT=0
ctest -R ChannelPickDialogTest (reverted)  EXIT=8      <- test-16-red-reverted.log
git apply logs/fix.patch  EXIT=0
cmake --build (restored)  EXIT=0
ctest -R ChannelPickDialogTest (restored)  EXIT=0      <- test-17-green-restored.log
```

The reverted run fails for the reported reason, in both empty-state cases, and only those:

```
FAIL!  : ChannelPickDialogTest::anEmptyPickerSaysWhyItHasNothingToShow() 'facts.explained' returned FALSE.
         (the empty picker explains nothing: a blank box is the whole dialog)
FAIL!  : ChannelPickDialogTest::theOnlyOtherChannelLeftOutIsExplainedToo() 'facts.explained' returned FALSE.
         (the picker is blank again when every other channel is left out)
PASS   : ChannelPickDialogTest::aPickerWithChannelsToTickShowsNoEmptyState()      <- the normal path, unchanged
0% tests passed, 1 tests failed out of 1
```

The restored run: `100% tests passed out of 1`, EXIT=0.

## Family and siblings (step 4, green)

```
cd build/tests && QWEN_CAPTURE_DIR=<logs> ctest -R 'ChannelPickDialogTest|EffectDeviceMenuTest' \
  --output-on-failure -V > test-15-family-casethree.log 2>&1                              EXIT=0
```

`ChannelPickDialogTest`: `anEmptyPickerSaysWhyItHasNothingToShow`, `theOnlyOtherChannelLeftOutIsExplainedToo` and
`aPickerWithChannelsToTickShowsNoEmptyState` all PASS. `EffectDeviceMenuTest` (the pre-existing channel-picker case, unmodified): PASS. Its file is not in this
diff, so none of its cases changed.

## Gates (step 5)

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — `feature-check-5.log`, the tree this
report describes. The same gates run again inside `submit_check.py` on the committed trees: `submit-check-1.log`
(at the first commit) and `submit-check-2.log` (at this one), both `RESULT: PASS - submit`:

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
EXIT=0
```

`feature-check-1.log` (EXIT=1) and `feature-check-2.log` (EXIT=1) are the earlier runs: the first failed
file-length on the over-long test file, the second failed the two manifests because the new test file was not yet
staged (`git ls-files` could not derive it). Both were fixed as above; no gate was weakened or re-anchored.
`feature-check-3.log` and `feature-check-4.log` are the green runs between those two repairs and the final
test/case set; `feature-check-5.log` is the run cited here.

## GUI artifact

The changed entry point driven for real: `QTest::mouseClick` on `mixerModePickSelected` (the Mixer bar's Pick...),
the modal it opens read, then captured with the product's own command
`window.screenshot {path: <logs>/channel-picker-empty.png, window: "active"}` and rejected.
The test logs which mechanism produced it (`test-17-green-restored.log`):

```
QINFO  : ChannelPickDialogTest::anEmptyPickerSaysWhyItHasNothingToShow() captured the picker with
         window.screenshot window=active: ".../logs/channel-picker-empty.png"
```

The PNG shows the fixed dialog: "No channels to choose from. / The master is never offered here; add a channel in
the mixer, then pick again." with OK greyed and Cancel live. `sha256
07bec7cce0e7b0a8ae1304b9695772c7660cbb94cc94a8e6209991d129063d5f`.

## Files

```
 src/gui/ChannelPickDialog.cpp                  | 23 ++++++++++++++++
 tests/src/gui/ChannelPickDialogTest.cpp        | new, 261 lines (registered below)
 tests/CMakeLists.txt                           |  3 +++   (registration + offscreen property)
 tests/all-sources.txt                          |  1 +     (derived manifest)
 tests/fork-sources.txt                         |  4 ++++  (the new test and this report)
 tests/upstream-modifications.txt               |  1 +     (tests/CMakeLists.txt, with the reason)
```

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Reverted: ctest EXIT=8, `facts.explained` FALSE in both empty-state cases (`test-16-red-reverted.log`).
  Restored: ctest EXIT=0 (`test-17-green-restored.log`). Both in `logs/4b-commands.log`, rebuilt each way.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses the established seam: the modal is
  answered from a `QTimer::singleShot` retry inside `exec()` (`onceModal`), the mixer is emptied and refilled
  synchronously (`Engine::mixer()->clear()` / `createChannel()`), there is no sleep, no threshold and no ordering
  assumption between threads. The capture asserts the image is the dialog by comparing its size with
  `dialog->size()`, and falls back to `QWidget::grab()` only when the platform names no active window.
- **The fix is at the cause and complete; every caller and sibling was checked.** All four callers
  (`MixerModeBar.cpp:216`, `EffectDeviceMenu.cpp:93`, `ShellCommandMenus.cpp:431` and `:442`) go through the one
  function, so all four get the explanation; none of them reads the list's visibility, its row count or the label.
  The dialog has no header declaration to keep in step (`include/ChannelPickDialog.h` unchanged), and no sibling
  path opens the checklist differently.
- **No collateral damage.** Old projects and saved data are untouched (no serialisation, no model, no command).
  The only new branch triggers on `list->count() == 0`, which can only happen when no channel besides the master
  exists or the single other channel is the caller's own; every caller with rows is unaffected, as the normal-path
  case and the pre-existing `EffectDeviceMenuTest::theChannelPickerListsEveryChannelButTheMasterAndTheExcludedOne`
  (PASS) both show. Undo and realtime are untouched: the dialog only reads `Engine::mixer()`.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable — the verdict is REAL, evidenced at
  `src/gui/ChannelPickDialog.cpp:66` (the loop that skips the master) with `data/projects/templates/default.mpt:55-58`.

## Other findings

- `tests/src/gui/EffectDeviceMenuTest.cpp` is 527 physical lines and clears the 500 **code**-line ratchet only because
  comments and blank lines do not count there. Adding this case took it to 522 counted lines and gate 7 refused it
  (`feature-check-1.log`), which is why the regression has its own file. Splitting its existing cases is a separate job.
- The lane build tree does not pick up a new test target from `cmake --build`; it needed its own makefile
  regeneration (`make -C build cmake_check_build_system`, `configure-2.log` EXIT=0). Direct `cmake -S/-B` is refused
  by the lane guard (exit 97), so the regeneration has to go through the tree's own makefiles.
- Several `onceModal` handlers in `tests/src/gui/EffectDeviceMenuTest.cpp` assert with `QVERIFY`/`QCOMPARE` before
  they accept or reject the dialog; a failing assertion returns from the handler and leaves `exec()` running, which
  hangs the suite (this run hit exactly that, `test-2-single.log`). The new file records facts and closes the dialog
  before asserting. Fixing the older handlers is a separate job.
