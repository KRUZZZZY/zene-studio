FIXED

# gui-1129: the Check for Updates consent prompt has no visible heading in its content

## The decision: REAL

The question named itself only in the window chrome.

- `src/gui/UpdateCheckWindows.cpp:165` creates the consent dialog with `QObject::tr("Check for Updates")`
  passed to `openWindow()`, which puts that string in `setWindowTitle()` and nowhere else
  (`src/gui/UpdateCheckWindows.cpp:57`).
- Its content layout held the question text, the pre-releases box and the button box, and no heading
  (before this change: the layout at `src/gui/UpdateCheckWindows.cpp:179-186`).
- The notice window of the same feature does carry a content heading
  (`updateNoticeHeading`, `src/gui/UpdateCheckWindows.cpp:87-89`), so the two windows disagreed about
  whether the title is part of the content.
- The sweep saw exactly that: its verdict line is
  `{"use":"c-check-for-updates-consent","verdict":"FAIL",...}` and its screenshot
  `m0-train-55/chunk-14/shot-47.png` shows the prompt drawn with no title bar and no heading above the
  body text.
- Reproduced here from the real binary over the control socket, before the fix:
  `logs/cluster-gui-1129-consent-before.png` (533x172, sha256 `0443df6d9cb6b38c488dce2bd29c8e38edef3d86b0d21bb4c2b199abb9843e49`).

## The fix

`src/gui/UpdateCheckWindows.cpp:166-175` adds the heading as the first widget of the question's content
(`src/gui/UpdateCheckWindows.cpp:203`): a `QLabel` named `updateConsentHeading`, plain text, word
wrapped, bold, holding the same `tr("Check for Updates")` string as the window title. Bold is the
existing section-title convention in this tree (`src/gui/modals/SetupDialog.cpp:82-86`); the theme sets
no font weight for `QLabel` (`data/themes/zene/zene.qss:19-22`), so the font is what is drawn.

`include/UpdateCheckWindows.h:36-40` documents the new object name beside the others, because that
comment is the contract the tests and the sweep follow.

One builder, `showConsent()` (`src/gui/UpdateCheckWindows.cpp:159`), is the only place the question is
built, and both ways in reach it: `runUpdateCheckStartup()` (`:243`) for the first run, and
`checkWindow()` (`:253`) for Help > Check for Updates / `window.update_check` while the setting is off.
Both are covered by the regression test. The notice window (`buildNotice`, `:84`) is untouched, and no
command, schema, config key, save field or undo class changed.

## Regression test

`tests/src/gui/UpdateCheckWindowsTest.cpp:181` `UpdateCheckWindowsTest::theQuestionCarriesItsTitleInItsContent`
drives both entry points of the real UI: `runUpdateCheckStartup()` (the first run) and
`checkForUpdatesAction()->trigger()` (the real Help menu action). For each it finds the open
`updateConsentDialog` and requires a **visible**, **bold** `updateConsentHeading` whose text equals the
dialog's `windowTitle()` (`:184-190`, asserted at `:194` and `:199`). Deterministic: no clock, no sleep,
no injected time - a widget lookup and a string comparison on a dialog that `show()` has already laid out.

## Commands and their exit codes (logs in the run's log folder)

| Step | Command | EXIT |
|---|---|---|
| first build of the test target (no test binary existed; the compile picked up the new case, so this binary is the RED one) | `cmake --build build --target UpdateCheckWindowsTest -j4` - `build-0-baseline.log` | 0 |
| RED build (test added, product unchanged) | `cmake --build build --target UpdateCheckWindowsTest -j4` - `build-1-red.log` | 0 |
| RED test | `cd build/tests && ctest -R '^UpdateCheckWindowsTest$' --output-on-failure` - `test-1-red.log` | 8 (1 failed: `theQuestionCarriesItsTitleInItsContent`, `contentHeading(question) != nullptr`, line 194; 12 passed) |
| GREEN build | `cmake --build build --target zene UpdateCheckWindowsTest UpdateCheckHiddenTest -j4` - `build-2-green.log` | 0 |
| GREEN test | `ctest -R '^UpdateCheckWindowsTest$' --output-on-failure` - `test-2-green.log` | 0 (1/1) |
| 4b patch out | `git diff -- src/gui/UpdateCheckWindows.cpp include/UpdateCheckWindows.h > logs/fix.patch` - `patch.log` | 0 |
| 4b reverse | `git apply -R logs/fix.patch` - `patch.log` | 0 |
| 4b RED build | `cmake --build build --target zene UpdateCheckWindowsTest -j4` - `build-3-red.log` | 0 |
| 4b RED test | `ctest -R '^UpdateCheckWindowsTest$' --output-on-failure` - `test-3-red.log` | 8 (same single case; 12 passed) |
| 4b restore | `git apply logs/fix.patch` - `patch.log` | 0 |
| 4b GREEN build | `cmake --build build --target zene UpdateCheckWindowsTest UpdateCheckHiddenTest -j4` - `build-4-green.log` | 0 |
| 4b GREEN test | `ctest -R '^UpdateCheckWindowsTest$' --output-on-failure` - `test-4-green.log` | 0 (1/1) |
| family | `cmake --build build --target UpdateCheckTest -j4` - `build-5-family.log` | 0 |
| family | `ctest -R '^(UpdateCheckTest\|UpdateCheckWindowsTest\|UpdateCheckHiddenTest\|ControlUpdateCheck)$' --output-on-failure` - `test-5-family.log` | 0 (4/4) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `gates-1.log` | 0 (eight rows PASS, `RESULT: PASS`) |

## GUI harness (a changed GUI entry point)

The driver is `logs/gui-consent-shot.py`: it starts the built `build/zene` under the shared control
harness (`tests/control_socket_harness.py`, `QT_QPA_PLATFORM=offscreen`, fresh HOME), invokes
`window.update_check` - the command the Help entry runs, which opens the question while the setting is
off - and then renders the focused top-level window with the control socket's `window.screenshot`
(`window: "active"`).

| Build | Command | EXIT | Image |
|---|---|---|---|
| fixed | `QT_QPA_PLATFORM=offscreen python3 gui-consent-shot.py build/zene .../cluster-gui-1129-consent-heading.png` - `gui-shot-2.log` | 0 | 533x193, sha256 `0d6435854056fb6cd1d0889bd6ba19f98094d66bf12a4686ee1366b84332e8ef` - bold "Check for Updates" on the first line |
| reverted (4b) | same driver - `gui-shot-3-before.log` | 0 | `cluster-gui-1129-consent-before.png`, 533x172 - body text starts at the top edge, no heading |
| restored | same driver - `gui-shot-4-after.log` | 0 | `cluster-gui-1129-consent-heading.png` (regenerated, same 533x193) |

`gui-shot-1.log` (EXIT=1) is a bug in the driver's first version (it read `["result"]` off a dict
`ok_result` had already unwrapped), fixed before the runs above.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Proven twice with
  exit codes I read: `test-1-red.log` EXIT 8 (the case fails at line 194, 12 other cases pass),
  `test-3-red.log` EXIT 8 after `git apply -R logs/fix.patch` (REVERSE_EXIT=0), and
  `test-2-green.log` / `test-4-green.log` EXIT 0 after the fix and after `git apply logs/fix.patch`
  (RESTORE_EXIT=0). The before/after screenshots show the same difference in the rendered UI.
- **The test is deterministic.** No wall clock, sleeps, timers or injected time: the oracle is a
  `findChild<QLabel*>("updateConsentHeading")` on the dialog `showConsent()` has just shown, checking
  `isVisible()`, `font().bold()` and `text() == windowTitle()`. The two entry points are driven
  synchronously (`runUpdateCheckStartup()`; `QAction::trigger()` for the real menu entry) exactly as the
  neighbouring cases in the file already do.
- **The fix is at the cause and complete.** `showConsent()` is the only builder of the question and both
  its callers (`runUpdateCheckStartup`, `checkWindow` / `window.update_check`) are covered by the test.
  The sibling window in the same feature (`buildNotice` / `updateNoticeHeading`) already had a heading
  and is unchanged; the header comment listing the window's object names was updated
  (`include/UpdateCheckWindows.h:36-40`); the `-DZENE_UPDATE_CHECK=OFF` build removes the `.cpp`
  entirely and `UpdateCheckHiddenTest` still passes in the family run.
- **No collateral damage.** The change adds one label: no config key, save field, command id, schema,
  undo class or engine code changed, so old projects and saved data load exactly as before and nothing
  gains a limit. The question's text, buttons and defaults are byte-for-byte what they were. The family
  run (4/4) and the gates (8/8) are the mechanical check.
- **Verdict is neither ALREADY-FIXED nor FALSE-POSITIVE**, so no code reference is needed for that
  alternative; the REAL evidence is above (`src/gui/UpdateCheckWindows.cpp:165/166-175/203`,
  `include/UpdateCheckWindows.h:37`, the sweep's `shot-47.png`, and the before screenshot).
- **Undo and realtime.** Nothing here runs on the audio thread (a `QDialog` shown on the main thread),
  and no undo step is created or changed - the question still saves its answer through the existing
  `app.update_check_set` command, which `settingsSaveThroughTheCommandOneUndoStep` keeps at one step
  (it passes in every run above).

## Completion check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-check-for-updates-consent-prompt-34b5e30a245f`
- `submit-1.log`, EXIT 0:

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-gui-1129-session-check-for-updates-consent-prompt-34b5e30a245f.md
  PASS  tests added or changed - tests/src/gui/UpdateCheckWindowsTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

`feature_check.py` was run again after the report was committed (`gates-2.log`, EXIT 0, eight rows
PASS).

## Other findings

- The question's body text is clipped at the top and bottom in this headless rendering: the first line
  is sliced and the last line runs under the pre-releases box. It is **pre-existing** - the same clipping
  is in `cluster-gui-1129-consent-before.png` (no heading, 533x172) as in the after-shot - so it is not
  part of this fix and was left alone. The dialog never calls `resize()`, so it takes its layout's
  size hint, which does not account for the word-wrapped label's height-for-width. Worth its own
  finding.
- The same pattern (title only in the chrome, no heading in the content) exists in
  `src/gui/TelemetryConsentDialog.cpp:41` (`setWindowTitle(tr("Telemetry - what we send"))`, content
  starts with the notice label). Not reported, not touched here.
