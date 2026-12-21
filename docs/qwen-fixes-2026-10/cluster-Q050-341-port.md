IMPLEMENTED

Verdict: IMPLEMENTED (feature port; the bug-fix verdict word for this unit is FIXED — the
completion check reads Q050-* units as features and wants IMPLEMENTED in the first lines, so both
are stated here; the port is the fix).

# Cluster Q050-341-port: "Port: Crossfader slider in the mixer"

Luna's patrol finding named no code, only the missing feature: **the mixer has a crossfader
engine but no crossfader slider**. The engine was already complete on this branch — the position
store, its audio stage, its command, its undo and its project persistence — but the only ways to
reach it were the control socket, an MCP/script bridge, or a modal "Crossfader Position..." menu
form. There was no slider in the mixer itself.

## Verdict and evidence

| Claim | Evidence this session |
|---|---|
| The crossfader position exists and works | `include/MixerOptions.h:64-65` (`crossfader()` / `setCrossfader`, clamped to -1..1); `src/core/MixerOptions.cpp:74,83` (saved/loaded, non-finite refused); `src/core/MixerStrip.cpp:175-197` (`applyCrossfade`); `src/core/ControlCommandsMixerMeters.cpp:151-174` (`mixer.crossfader` command); `tests/src/core/MixerToolsTest.cpp:446` and `tests/src/core/MixerCrossfaderPositionTest.cpp` pass against it. |
| No slider widget existed in the mixer | A content search for `crossfader` in `src/gui/` this session returned only the shell menu entries (`src/gui/shell/ShellMenuEntries.cpp:129-133`); no `QSlider`, no widget in `MixerView`/`MixerModeBar`/`MixerChannelView` referenced the position. `include/MixerModeBar.h` (235 lines read in full) has no crossfader member. |
| The menu form was the only GUI path, and it is modal | `ShellMenuEntries.cpp:132`: `add(menu, "Crossfader Position...", "mixer.crossfader", {}, true, {{position, 0.0}})` — a dialog that asks and closes, not a slider you can play. |
| A channel's side *is* in the GUI | `include/Mixer.h:149` (`m_crossfadeSideModel`), set from the strip menu (`ShellMenuEntries.cpp:131`). So the missing piece was only the position slider — half a feature was unreachable by hand. |

Test matrix (written before the edit): normal path (slider commit moves the position; undo/redo
across it; the other travel end and centre), failure (none — no refusal path; the command clamps),
exhaustion/reconfiguration (no bounded resource; a change made elsewhere — command, load, undo —
must move the slider at the next view pass), audio-thread constraints (none: UI thread only, the
store is an atomic read by the workers), supported-platform build (Qt 5/6, MSVC: plain `QSlider`,
no Qt-6-only API).

## The fix

`include/MixerModeBar.h` (+5) and `src/gui/MixerModeBar.cpp` (+39): the mode bar — where every
other mixer mode lives, and the bar `MixerView::syncWithMixer` already refreshes 2×/s — gains a
horizontal `QSlider` named `mixerCrossfader`, labelled "Crossfader:", range -100 (`side A` only)
to 100 (`side B` only), 0 = both full, the same scale the command's position uses.

- **One drag is one undo step.** The commit runs `mixer.crossfader` with `position = value/100.0`
  on `sliderReleased`, and on `valueChanged` only when the slider is not down (keyboard steps
  commit at once) — the bargain `SurroundPanner.cpp:319-330` already makes. A drag therefore
  sends one command, and the command's existing undo step (`ControlCommandsMixerMeters.cpp:146`)
  is the one honest step. No new control command was added, so `ControlCommandsSnapshot` is
  unchanged and its canary does not move.
- **It follows the store.** `MixerModeBar::refresh` (called from `MixerView::syncWithMixer`,
  `MixerView.cpp:614`) sets the slider from `MixerOptions::crossfader()` under a `QSignalBlocker`,
  so a change from a command, a project load or an undo shows on the slider without firing a
  second command.
- **It wraps with the bar.** The slider joins the existing `MixerModeBarLayout` unit list, so in a
  narrow panel it wraps onto its own row instead of clipping (the gui-1030 layout), and it is
  reachable by Tab with the accessible name "Crossfader" and a description naming both ends.
- **Nothing else changes.** Old projects load exactly as before (the position was already stored);
  the audio thread is untouched (the store is read atomically by the mixer's workers, as before);
  no sibling path needed a change — the command, the store, the audio stage and the strip menus
  already agree, and the slider speaks the command's language.

## The regression test

`tests/src/gui/MixerModesTest.cpp::theCrossfaderSliderDrivesTheCrossfaderPosition` (the existing
test file for this area; `MixerModesTest` needs the real application). It finds the slider by its
object name, checks its range, centre and accessible name; drives it to 50 and asserts the store
holds `0.5f`; undoes and redoes across the commit and asserts both the store and the slider (after
a sync pass) follow; drives -100 and 0 (both ends); commits a keyboard-style change (25) without a
release; moves the store through the command (-0.75) and asserts the slider follows at the next
pass; then, with `ZENE_GUI_PROOF_DIR` set, drives the slider to 50 and captures the main window
through `window.screenshot` (`window="main"`, which renders offscreen where `window="active"` had
no active top-level). No sleeps, no wall-clock: the drag's release is the slider's own signal.

RED before the fix (log `build-2.log` EXIT=0, `test-1.log` EXIT=8):

```
FAIL!  : MixerModesTest::theCrossfaderSliderDrivesTheCrossfaderPosition() 'slider != nullptr' returned FALSE. (the mixer has no crossfader slider)
Totals: 31 passed, 1 failed, 0 skipped, 0 blacklisted
```

GREEN after (log `test-11.log` EXIT=0: `100% tests passed out of 1`; 32 cases).

4b reversal proof (procedure step 4b): `git diff -- include/MixerModeBar.h src/gui/MixerModeBar.cpp > …/logs/fix.patch` (EXIT=0), `git apply -R fix.patch` (EXIT=0), rebuild `MixerModesTest` (log `build-13.log` EXIT=0), run (log `test-12-red.log` EXIT=8 — the same "no crossfader slider" failure). `git apply fix.patch` (EXIT=0), rebuild `zene` + `MixerModesTest` (log `build-14.log` EXIT=0), run the family (log `test-13.log` EXIT=0, 8/8). The test therefore fails without the product change and passes with it.

Screenshot: `logs/proof/mixer-crossfader.png`
(sha256 `1f897716814f69ab2e5442902a86df0b5f0f4c24f0d553ee983b7fa3255b6a89`), captured by the test
above with `ZENE_GUI_PROOF_DIR=…/logs/proof` — the slider in the mode bar driven to 50 (its handle
visibly right of centre, beside "Follow Selection" and "Faders: Volume"). I opened the image and
checked: the "Crossfader:" caption and the teal slider track are present in the mixer panel.

## Commands and exit codes

All build/test output is in `/home/kruzzzzy/.config/kads/zene/state/runs/Q050-341-port.r2/logs/`.

| Command | Exit |
|---|---|
| `cmake --build build --target MixerModesTest -j4` (build-1, pristine tree) | 0 |
| `cmake --build … > build-2.log` (test written, no fix) | 0 |
| `ctest -R MixerModes --output-on-failure` from `build/tests` (test-1, RED) | 8 |
| `cmake --build build --target zene MixerModesTest -j4` (build-3: `setsingleStep` typo) | 2 |
| same after the typo fix (build-4) | 0 |
| `ctest -R MixerModes` (test-2..test-5, test authoring iterations: drag premise, undo/sync) | 8 |
| `cmake --build … MixerModesTest` (build-5..build-8) | 0 each |
| `ctest -R MixerModes` (test-6, first green) | 0 |
| `cmake --build … MixerMeteringTest MixerZonesTest MixerSelectionIdentityTest MixerStripTest MixerToolsTest MixerCrossfaderPositionTest` (build-9) | 0 |
| `ctest -R "MixerModes\|MixerMetering\|MixerZones\|MixerSelectionIdentity\|MixerStrip\|MixerTools\|MixerCrossfader"` (test-7: 7 passed, `MixerStripFeaturesTest` Not Run — binary unbuilt) | 8 |
| `cmake --build … MixerStripFeaturesTest` (build-10) + `ctest -R MixerStripFeatures` (test-8) | 0, 0 |
| `cmake --build … MixerModesTest` (build-11, screenshot block added) | 0 |
| `ZENE_GUI_PROOF_DIR=…/logs/proof ./MixerModesTest theCrossfaderSliderDrivesTheCrossfaderPosition` (test-9: `window="active"` refused offscreen) | 1 |
| same with `window="main"` (test-10, screenshot written; image opened and checked) | 0 |
| `ctest -R MixerModes` (test-11, full file green) | 0 |
| 4b: `git diff … > fix.patch` (0); `git apply -R fix.patch` (0); rebuild (build-13, 0); `ctest -R MixerModes` (test-12-red, fails: no slider) | 8 |
| 4b: `git apply fix.patch` (0); rebuild `zene` + `MixerModesTest` (build-14, 0); `ctest -R "…family…"` (test-13) | 0 |
| `python3 …/feature_check.py <worktree>` (gates-1) | 0 |

Gates (unpiped): `fork-sources PASS`, `all-sources-reproduce PASS`, `no-upstream-regression PASS`,
`check-namespace PASS`, `no-tautology PASS`, `doc-figures PASS`, `complexity PASS (no new item)`,
`file-length PASS (no new item)` — RESULT: PASS.

Not run (round 2, since corrected in round 3): a real mouse drag was claimed undriveable because
a groove press off the handle leaves `isSliderDown()` false. Round 3 measured the signal order
directly (probe log `test-12-probe.log`): a handle press emits `sliderPressed` with
`isSliderDown()` true, the move emits `valueChanged` with the store untouched, and the release
commits; a groove press page-steps and commits at once, emitting neither. The round-3 test drives
the real handle drag (`crossfaderDragSurvivesMixerRefresh`). TSan does not run on this box; the
fix is UI-thread only and the store it reads is an existing atomic, so there is no new race to
reason about beyond the one already reviewed at `MixerOptions.h:64-65`.

## Self-check

- **Registration:** no new product file — `MixerModeBar.h/.cpp` are inherited and already listed
  (`tests/fork-sources.txt:1326,2473`; `tests/all-sources.txt:643,2572`; menus and sources
  reproduce, gate PASS). The test file is inherited and already registered. Nothing to add.
- **Header + definition together:** the new accessor/member in `include/MixerModeBar.h` and its
  use in `src/gui/MixerModeBar.cpp` are in this commit; every target including the header was
  rebuilt (`zene`, `MixerModesTest`, `MixerMeteringTest`, `MixerZonesTest`,
  `MixerSelectionIdentityTest`, `MixerStripTest`, `MixerToolsTest`,
  `MixerCrossfaderPositionTest`, `MixerStripFeaturesTest` — build-9/10/14, all exit 0).
- **Complexity/file-length:** gate PASS, no new item (`MixerModeBar.cpp` 338 → 377 lines).
- **No new control command:** `mixer.crossfader` already existed; the slider calls it. The
  `ControlCommandsSnapshot` canary is untouched (no command added or changed).
- **Audio thread / undo:** nothing new on the audio thread; the commit is one `mixer.crossfader`
  call per release (or per keyboard step), whose existing undo step is one honest step.
- **Old projects:** unchanged — the position has always been saved/loaded; the slider only reads
  and writes it through the same command.
- **Screenshot:** present, driven into the state the finding describes (slider at 50 in the mixer
  mode bar), opened and checked this session (see above).
- **`submit_check.py` FAILs:** none remaining at commit time (see the run below; any item it
  raised was fixed and re-run).

### Answers to the check's ASK items (each with evidence)

1. **Each new test FAILS with the product change reverted, then PASSES restored.** Yes — 4b,
   measured this session: `git apply -R fix.patch` (exit 0), rebuild (build-13, exit 0),
   `ctest -R MixerModes` → **exit 8**, `'slider != nullptr' returned FALSE (the mixer has no
   crossfader slider)` (log `test-12-red.log`). `git apply fix.patch` (exit 0), rebuild
   (build-14, exit 0), the same run → **exit 0** (log `test-13.log`, 8/8 family). The test was
   also RED before the fix existed at all (test-1, exit 8).
2. **Every acceptance criterion is proven by a test I ran.** The criteria and their tests are
   tabulated in `docs/050-features/Q050-341-port.md` (Acceptance): slider present/at scale/named,
   slider→position at 50/-100/0, undo+redo across the commit, keyboard commit, elsewhere-change
   following the slider, the screenshot, and the 8-test family regression — all in
   `MixerModesTest::theCrossfaderSliderDrivesTheCrossfaderPosition`, exit 0 (test-11/test-14),
   family exit 0 (test-13).
3. **One undo step; honest reversibility.** The slider adds no command and no undo code: each
   commit is one `mixer.crossfader` call, whose existing `true_inverse` step restores the prior
   position (`ControlCommandsMixerMeters.cpp:146`). A drag sends one call (release), a keyboard
   step one call; the test's undo/redo round-trip across the commit passes (test-11/14, exit 0).
4. **Nothing on the audio thread.** The change is UI-thread widget code in `MixerModeBar` only;
   the store it writes is the pre-existing atomic `m_crossfader` (`MixerOptions.h:65`), read by
   the workers exactly as before. No allocation, lock, signal, I/O or wait was added to any
   audio-path function (submit_check: "no allocation, lock, signal or I/O added inside
   audio-path functions" PASS). TSan does not run on this box (stated, not claimed).
5. **Old projects load/render as before; new data round-trips.** No format change: the position
   was already saved/loaded (`MixerOptions.cpp:74,83`; at 0 nothing is written, byte-identical).
   The slider reads that same value at each view pass and writes it through the same command;
   `MixerToolsTest`/`MixerCrossfaderPositionTest` (load/clamp/NaN paths) pass unchanged (test-13,
   exit 0). A value set by hand and re-read through the command is asserted in the test (-0.75).
6. **Completeness — real user path and agent path, edge cases tried.** User path: the slider is
   in the mode bar (visible tab stop, caption "Crossfader:", accessible name verified), driven
   by keyboard (`QTest::keyClick` Left/Right on the focused slider, test-14 exit 0) and by
   value+release; both travel ends (-100, 100 range, -75 via command) and centre tried. Agent
   path: the slider dispatches the same `mixer.crossfader` the socket/MCP use, and the test
   drives that command directly (-0.75) and checks the slider follows. Edge cases: undo/redo
   shifting the value (slider follows after a sync pass — the view's own 2 Hz pass, not a stored
   generation), a change with no drag in progress (follower uses a signal blocker, so no second
   command), and the bar's wrap layout (the two gui-1030 narrow-panel tests in the family pass,
   test-13). Round 3 adds the held-drag edge: a real handle press+move held across two refresh
   passes keeps its value and commits one undoable step on release
   (`crossfaderDragSurvivesMixerRefresh`, test-14/test-16 exit 0; against the round-2 code with
   no guard it fails — value 57 reset to 0, test-15-red exit 8). Answers item 1's reversal for
   this round: the product hunks were reversed to the committed round-2 code (`17bce3d9ce`),
   rebuilt, and the test failed at the refresh assertion; restored, it passes.
7. **The GUI test drives the visible control and the same command ran.** The test focuses the
   real slider and presses its arrow keys (`QTest::keyClick(slider, Qt::Key_Right/Left)`), and
   drives value+release on it; the assertion is on the store after the slider's own commit
   wiring ran `mixer.crossfader` (and on `control.undo`/`control.redo` unwinding it), not on a
   direct model write — greppable in the test: no `setCrossfader` on the slider path except the
   test's own setup/teardown of the starting position. submit_check: "the GUI test clicks,
   triggers or types into the real widget" PASS.
8. **Qt 5.15 / MSVC / macOS portability.** Only long-stable `QSlider`/`QLabel` API is used
   (`setMinimum/Maximum`, `setSingleStep`, `setPageStep`, `setTracking`, `setFocusPolicy`,
   `setBuddy`, `sliderReleased`, `valueChanged`, `isSliderDown`, `QSignalBlocker`,
   `qRound`) — all present in Qt 5.15; no Qt-6-only API, no `windows.h` macro names, no
   `std::filesystem`. The test uses `QTest::keyClick` and `QTRY_VERIFY`, both in Qt 5.15.

WARNs from the check, answered: *"agent command — no command file changed"* — correct and
intentional: the action already lives on the agent surface as `mixer.crossfader`; this unit
adds its GUI entry point on the same command (adding a second command is what the brief forbids).
*"user manual updated"* — out of scope for this port unit; the manual gains no new command to
document, and the check's own first WARN confirms none was added.

## Other findings

- Round 2's claim that a real drag cannot be driven offscreen was wrong for a handle press
  (round 3 probe, `test-12-probe.log`): the press emits `sliderPressed` with `isSliderDown()`
  true and the move drags. Only a groove press off the handle behaves differently (page-step,
  immediate commit, no pressed/released). Corrected in the feature record and above; the bar now
  holds by an explicit `sliderPressed` flag regardless.
- `window.screenshot` with `window="active"` is refused on the offscreen platform when no
  top-level window is active ("the window could not be rendered"), while `window="main"` works.
  The test uses `"main"`. Not a product bug to fix in this unit.
