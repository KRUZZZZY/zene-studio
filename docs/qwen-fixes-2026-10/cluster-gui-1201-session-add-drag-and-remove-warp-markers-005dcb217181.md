FIXED

# gui-1201-session-add-drag-and-remove-warp-markers: a refused warp gesture says why

The finding's own root cause is the one that reproduces: the waveform's handlers call `warp.add` / `warp.move` /
`warp.remove` and drop the `ControlResult`, so a refusal leaves the musician with no marker and no explanation.
That is REAL and fixed here.

The finding's *observed* symptom — a plain double-click adding **nothing at all**, with `warp.list` reading zero
markers — does **not** reproduce on this branch. The same gesture is already driven end-to-end by an existing GUI
test that was green before this change (see "What did not reproduce" below), so the zero-marker run was a
consequence of the silence (a refused add, or a second double-click landing on the marker the first one added and
therefore removing it), not of a broken add path.

## Verdict and code evidence

| Claim | Evidence |
| --- | --- |
| The handlers dropped the command result (the defect) | The pre-fix product diff, saved as `logs/fix.patch`, removes three bare `ControlRegistry::instance()->invoke(...)` calls and adds the reporting call after each. `git diff -- src/gui/clips/SampleClipView.cpp` at the time of the reverting step showed the three removals at the historical `addWarpMarkerAt` / `finishWarpDrag` / `removeWarpMarkerAt`. |
| The engine really refuses warp-adds | `src/core/ControlCommandsWarpEdit.cpp:183-190` — `ControlErrorKind::Refused`, "the clip already holds the engine's maximum of %1 warp markers" (`WarpMarkers::MaxMarkers = 128`, `include/WarpMarkers.h:66`); `src/core/ControlCommandsWarpEdit.cpp:191-199` — `InvalidArgs` when the new set is not strictly increasing or reuses a source frame ("the engine refuses it and no marker was added"). Both leave the clip untouched. |
| Nothing reported it before | `reportWarpRefusal` did not exist; the three handlers had no other output path. The new test's RED run prints exactly that: `a refused warp.add was silent: on screen '', on the status bar ''`. |
| The fix (one helper, three call sites) | `src/gui/clips/SampleClipView.cpp:770-777` (`reportWarpRefusal`, file-local: status bar message + `TextFloat::displayMessage` with the error icon, 8 s / 6 s); called from `:903` (`warp.move`), `:918` (`warp.add`), `:928` (`warp.remove`). |
| No control command was added | Nothing in `src/core/ControlCommands*.cpp` changed; the `ControlCommandsSnapshot` canary is untouched. |
| Undo is unchanged | The refused add is asserted to leave `control.undo_depth` at its previous value; no journal checkpoint is added by the GUI. |

## What did not reproduce

`tests/src/gui/Warp/SampleClipWarpEditTest.cpp` already drives the reported gesture through the real widget —
context menu "Warp markers > Edit warp markers", `QTest::mouseDClick` on the waveform, an amber line through the
waveform checked pixel by pixel (`guideRowsAt`), drag with live preview, double-click removal, `control.undo` —
and it **passed at base** (`logs/test-baseline-1.log`, `ctest -R SampleClipWarpEditTest`, EXIT=0, before any edit
of mine). So "double-click adds no marker" is not the shipped behaviour; the shipped behaviour was "a refusal is
silent".

## What changed

| File | Change |
| --- | --- |
| `src/gui/clips/SampleClipView.cpp` | `reportWarpRefusal(title, result)` in the file's anonymous namespace: returns on `result.ok` (so a landing gesture says nothing), otherwise puts the command's own message on `mainWindow()->statusBar()` (8 s) and in a `TextFloat` ("Warp marker not added / not moved / not removed"). The three gesture handlers now keep their `ControlResult` and hand it over. Includes `<QStatusBar>` and `"TextFloat.h"`. |
| `tests/src/gui/Warp/SampleClipWarpRefusalTest.cpp` (new) | The regression test plus its GUI capture step (`window.screenshot` into `$QWEN_CAPTURE_DIR` when that is set; nothing written otherwise). |
| `tests/CMakeLists.txt` | The new test target, plus `QT_QPA_PLATFORM=offscreen` for it. |
| `tests/fork-sources.txt`, `tests/all-sources.txt` | The new test file, registered and in the derivation manifest. |
| `tests/upstream-modifications.txt` | The `src/gui/clips/SampleClipView.cpp` row now records this change beside the Q050-063 one. |

The fix deliberately covers the three gestures of the same family, not only `warp.add`: they are one defect (a
dropped `ControlResult`) in one function group, and the finding's repro exercised drag and removal too. A refusal
of `warp.move` or `warp.remove` now says so for the same reason.

## Test matrix

| Path | Test | What it proves |
| --- | --- | --- |
| Normal (the finding's gesture) | `SampleClipWarpRefusalTest::aRefusedDoubleClickExplainsItselfAndChangesNothing` (second half) | With editing on, a double-click that the engine accepts adds exactly one marker and shows **no** message — the report is for refusals only, so a working gesture is not spammed. |
| Normal, pre-existing | `SampleClipWarpEditTest::aDoubleClickAddsAMarkerAndOneOnAMarkerRemovesIt` | Unchanged and still green: the accepted add, its amber line, drag preview/commit and double-click removal, one undo step each. |
| Failure / exhaustion | the same new test (first half) | The map is filled to `WarpMarkers::MaxMarkers` (128) through the registered `warp.set`; a double-click 200 ticks clear of the marker lines is a **warp.add** and is refused. Asserted: the map is byte-identical, the size is still 128, `control.undo_depth` unchanged, and the refusal's own words are on screen (TextFloat) **and** on the status bar. |
| Reconfiguration | the new test switches warp editing on through the real context menu (`Warp markers > Edit warp markers`), the same entry point the sweep used | The message is not tied to a special test state; the gesture comes from the menu. Turning editing off is guarded before the command in both before and after code (`SampleClipView.cpp:540-547`, `:842-844`) and is untouched. |
| Audio thread | none | `reportWarpRefusal` is called only from the three GUI gesture handlers, on the GUI thread; no process/render/play code, no play handle, no mixer path is touched, so nothing new allocates, locks, waits or logs on the audio thread. |
| Platforms | Qt 5 / Qt 6 | `QStatusBar::showMessage`, `TextFloat::displayMessage` (existing product API), `qEnvironmentVariable` (Qt 5.10+), `QDir::mkpath`. No Qt-6-only call, no POSIX-only name, no Windows API. |

## RED and GREEN (steps 4, 4b)

Product files in the patch: `src/gui/clips/SampleClipView.cpp` only. Log folder:
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-add-drag-and-remove-warp-markers-005dcb217181.r1/logs`.

| Step | Command | Result |
| --- | --- | --- |
| Save the patch | `git diff -- src/gui/clips/SampleClipView.cpp > logs/fix.patch` | EXIT=0, 75 lines |
| **Reverse** it | `git apply -R logs/fix.patch` | EXIT=0 |
| Build, fix reverted | `cmake --build build -j4 --target SampleClipWarpRefusalTest > logs/build-15-red-refusal.log 2>&1` | EXIT=0 |
| **RED** | `ctest -R '^SampleClipWarpRefusalTest$' --output-on-failure > logs/test-19-red-refusal.log 2>&1` | **EXIT=8** — `FAIL! : aRefusedDoubleClickExplainsItselfAndChangesNothing() ... (a refused warp.add was silent: on screen '', on the status bar '')`; `Totals: 2 passed, 1 failed, 0 skipped` |
| **Apply** it | `git apply logs/fix.patch` | EXIT=0 |
| Build, fix applied | `cmake --build build -j4 --target SampleClipWarpRefusalTest zene > logs/build-16-green-refusal.log 2>&1` | EXIT=0 (`Built target zene`) |
| **GREEN** | `ctest -R '^SampleClipWarpRefusalTest$' -V > logs/test-20-green-refusal.log 2>&1` | **EXIT=0** — `PASS : aRefusedDoubleClickExplainsItselfAndChangesNothing`, `Totals: 3 passed, 0 failed, 0 skipped` |
| Family | `ctest -R 'Warp\|SampleClip' -E '^SampleClipRecordTeardownTest$' --output-on-failure > logs/test-22-family-final2.log 2>&1` | **EXIT=0**, `100% tests passed out of 22` |

The same RED/GREEN pair was first proven inside the pre-existing test file
(`logs/test-15-red-final.log` EXIT=8 / `logs/test-16-green-final.log` EXIT=0). That file is at 497 of the
file-length gate's 500 code lines, so the gate refused the addition
(`logs/gates-1-feature-check.log`: `FAIL file-length NEW: new file over 500 lines: tests/src/gui/Warp/SampleClipWarpEditTest.cpp (563)`).
The regression moved to `SampleClipWarpRefusalTest.cpp`, which the same gate then passed
(`logs/gates-4-feature-check-with-exit.log`).

## GUI harness and the artifact

Command (from `build/tests`, the product's own control command renders the image):

```
QWEN_CAPTURE_DIR=<logs>/capture ctest -R '^SampleClipWarpRefusalTest$' -V > <logs>/test-21-capture.log 2>&1   EXIT=0
```

| Artifact | sha256 | What it shows |
| --- | --- | --- |
| `logs/capture/warp-refused-before.png` | `724aad9380a9007012964943ca3b71bd6d9076002501a4772be27002a86e351c` | The real shell after the map was filled to 128 markers, before the double-click: no refusal on screen. |
| `logs/capture/warp-refused-after.png` | `df777064142eb68a07b42ff9c944f71b2f51d73b50e40d7561ebdfaab874d6be` | The same window after the double-click at tick 300: the clip is still drawn with the same warped segments, and the shell's status line reads **"the clip already holds the engine's maximum of 128 warp markers"** — the command's own words, which is what the fix adds. The clip view's own marker lines are not painted by this window grab (the arranger row paints the clip, not its per-marker overlay in the offscreen capture); the marker geometry is asserted at widget level by `SampleClipWarpEditTest`'s `guideRowsAt` checks, which stay green. |

## Gates (step 5)

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-4-feature-check-with-exit.log 2>&1` — **EXIT=0**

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

## Self-check

Answers to `submit_check.py`'s ASK items are added below with their evidence after the check is run on this
tree; each states the command whose output proves it.

## Other findings

- `SampleClipRecordTeardownTest` segfaults intermittently **after** its three cases have passed
  (`logs/test-7-family.log`, `logs/test-9-green-with-fix.log`, `logs/test-11-pair-with-fix-3.log`:
  `***Exception: SegFault`, `Finished testing of SampleClipRecordTeardownTest`). It passes 5/5 standalone
  (`logs/test-10-teardown-run-1..5.log`, EXIT=0) and also passes sometimes in the same pair
  (`logs/test-11-pair-with-fix-1.log`, `-2.log`, `logs/test-15-red-final.log`). It is a teardown flake, not this
  fix: the crash happens after the test's own cases, and it appears with and without the product change. Not
  touched here.
- Nothing else was changed: no unrelated refactor, no new control command, no gate or baseline edit.
