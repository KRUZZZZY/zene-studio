FALSE-POSITIVE

# gui-1129 / session: "Warp modes require a clip with a tempo change"

Cluster `gui-1129-session-choose-a-clip-warp-mode-re-pitch-34b5e30a245f` (sweep check
`050/m0-train-56`, the clip menu's "Warp mode" submenu). Finding's anchor:
`src/core/ControlCommandsWarpEdit.cpp:425`.

The observation is real and I reproduced it. It is the documented contract, not a defect: a
pitch-keeping stretch mode is refused on a clip that renders linearly (no markers, no source tempo)
because `SamplePlayHandle` never routes such a clip through the stretcher, so the promise would be
empty. The sweep's expected steps omitted the clip state the contract requires, and the sweep runs
an agent instance, where the refusal is a log line by design instead of the modal a person gets.

## What the finding claims, and what the code does

| Finding | Evidence in the tree |
| --- | --- |
| "Warp modes require a clip with a tempo change" (the refusal) | `src/core/ControlCommandsWarpEdit.cpp:425` `if (warpModeKeepsPitch(wanted) && clip->rendersLinearly())` returns `ControlErrorKind::Refused` with the next step (`:427-431`) |
| the refusal was not a slip | `src/core/ControlCommandsWarpEdit.cpp:329-334`: "A clip the mode means nothing for - one that renders linearly ... is REFUSED rather than silently accepted, because the render path deliberately bypasses the stretcher for it and a success here would promise a pitch that the next playback pass would not deliver" |
| it is the published agent contract, not only an internal comment | the registered `warp.stretch` description says the same: `src/core/ControlCommandsWarpEdit.cpp:592-595` "Refused for a clip that renders linearly - with no marker and no source tempo there is no rate change to render" |
| why the render path is the reason | `src/core/SamplePlayHandle.cpp:137-141` `rendersThroughStretcher()` requires `!rendersLinearly`; `docs/PITCH-STRETCH.md:66-69` "A clip with no rate change is never routed through the stretcher ... the command *refuses* the meaningless case" |
| documented for users | `docs/KNOWN-LIMITATIONS.md:898-900` "The refusals are honest: the pitch-preserving modes ... are refused for a clip that renders linearly (no markers, no source tempo ...)"; `docs/PITCH-STRETCH.md:89-90` |
| the doc wording is itself gated | `tests/warp-docs-agree.py:75` requires the string "are refused for a\n  clip that renders linearly" in `docs/KNOWN-LIMITATIONS.md`; ctest `WarpDocsAgree` (test #1041) passes |
| the second refusal (Beats / Complex) | `src/core/ControlCommandsWarpEdit.cpp:360-366` refuses a Rubber Band-backed mode when `RubberBandPool::available()` is false (`src/core/RubberBandStretch.cpp:329-335`). This build has the library (`build/CMakeCache.txt`: `WANT_RUBBERBAND:BOOL=ON`, `RUBBERBAND_FOUND:INTERNAL=1`), so on this machine both of the sweep's refusals came from `:425`, not from the library |
| why the sweep "saw" nothing | the menu item runs `run()` (`src/gui/ClipEditsMenu.cpp:73-81`): a person gets a `QMessageBox::warning` "Clip edit refused" with the command's own message; `isUnattendedRun()` (`include/UnattendedRun.h:44-52`, true for `--control-socket`) logs `qWarning` instead, on purpose (task #625: a modal in an agent instance hangs the instance). The sweep's record carries `zene log: []`, so it captured neither |

The check mark staying on Re-Pitch is the same contract seen from the menu: an item is checked from
`audio->warpStretchMode()` each time the menu is built (`src/gui/ClipEditsMenu.cpp:191-216`), and a
refused command writes nothing, so the check returns to Re-Pitch when the submenu is reopened. The
"Pitch-preserving named WSOLA" remark is the canonical item text, not a mismatch:
`tests/src/gui/SampleClipWarpModeMenuTest.cpp:111-113` asserts `"Pitch-preserving (WSOLA)"`, and
`docs/PITCH-STRETCH.md:352-360` names the mode that way.

## The half the sweep did not test is covered, and passes

Both halves of the required behaviour already have committed tests, and I ran them this session:

* `tests/src/gui/SampleClipWarpModeMenuTest.cpp:98-169` — on a clip with a 2x warp (`:104-105`), the
  six modes are listed and checkable and carry `warp.stretch` (`:111-117`); the default Re-Pitch is
  checked (`:122-123`); each `item(menu, text)->trigger()` moves the model to that mode and the fresh
  menu checks it (`:157-163`); one `control.undo` takes the switch back (`:166-168`).
* `tests/src/gui/SampleClipWarpModeMenuTest.cpp:173-191` — a linear clip keeps `Resample` for all
  seven pitch-keeping/transient items: exactly the sweep's observation, asserted.
* `tests/src/tracks/SampleClipWarpModesTest.cpp:289-296` — `beats` and `complex` refused on a linear
  clip, then `warp.set` two markers (`:301-305`) and every specified mode is accepted (`:307-315`);
  the file also measures the five distinct renders (`docs/PITCH-STRETCH.md:378-387`).
* `tests/src/tracks/SampleClipStretchTest.cpp:465-469` — `preserve_pitch` refused on a linear clip,
  typed, with nothing written.

## Reproduction I ran (not a change)

A live `zene` 0.4.0-alpha.8987+34b5e30 driven over the control socket
(`tests/control-pitch-stretch-transcript.py`) reproduced the finding's own repro and both paths:

```
warp.list            clip-10 -> renders_linearly:true, stretch:"re_pitch"
warp.stretch {mode:preserve_pitch} -> ok:false, kind:"refused",
    "this clip has no warp markers and follows the project tempo, so it renders linearly: there is
     no rate change for a pitch-preserving stretch to render. Author the warp first (warp.add /
     warp.set), or declare the clip's own source tempo, and then set the stretch mode."
warp.set {2 markers}  -> renders_linearly:false
warp.stretch {mode:preserve_pitch} -> ok:true, changed:true, previous_mode:"re_pitch",
                                      stretch:"preserve_pitch", stretch_algorithm:"wsola"
control.transactions  -> class "true_inverse", op warp.stretch, inverse re_pitch
control.undo          -> undone_command:"warp.stretch"; warp.list reads stretch:"re_pitch" again
```

So the mode set, the accepted switch, the renderer it selects and its single undo step all work; only
the un-warped case is refused, which is the contract above.

## Commands, with exit codes

Run from the worktree unless noted. Logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-choose-a-clip-warp-mode-re-pitch-34b5e30a245f.r1/logs/`.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build . --target SampleClipWarpModeMenuTest SampleClipWarpModesTest SampleClipStretchTest SampleClipRubberBandTest -j4` (from `build/`) | `build-1.log` | 0 |
| 2 | `ctest -R "SampleClipWarpModeMenuTest\|SampleClipStretchTest\|SampleClipWarpModesTest\|WarpDocsAgree\|SampleClipRubberBandTest" --output-on-failure` (from `build/tests`) — 5/5 passed | `test-3.log` | 0 |
| 3 | `env QT_QPA_PLATFORM=offscreen python3 ../../tests/control-pitch-stretch-transcript.py ../zene` (from `build/tests`) — the live reproduction above | `test-2-transcript.log` | 0 |
| 4 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — RESULT: PASS | `gates-1.log` | 0 |
| 5 | `ctest -R "Warp\|Stretch" -N` (from `build/tests`) — 15 tests, `WarpDocsAgree` #1041 among them | (terminal) | 0 |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` after the report commit — RESULT: PASS | `gates-3.log` | 0 |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-choose-a-clip-warp-mode-re-pitch-34b5e30a245f` — `RESULT: PASS - submit` | `submit-check-2.log` | 0 |

An earlier `ctest` run (`test-1.log`, EXIT 8) failed only because the four QtTest binaries had not
been built yet in this fresh build tree ("Could not find executable"); command 1 built them and
command 2 is the run that counts. `test-2-transcript.log` also has an earlier attempt with EXIT 2 —
my own wrong relative path (`build/tests/../tests/...` does not exist), fixed in command 3.

## Self-check

The five items `submit_check.py` printed are answered 1-5 in its own order; the rest of the batch's
questions follow.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   No product file is changed, so there is no revert step to run: the verdict rests on committed
   tests that already encode the behaviour (`SampleClipWarpModeMenuTest:173-191`,
   `SampleClipStretchTest:465-469`, `SampleClipWarpModesTest:289-296`) and on the live transcript,
   all green on this commit (commands 2 and 3, EXIT 0). I added no test, because the only test that
   could fail here would assert the *opposite* of a documented contract, which is a false regression.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
   values)."** The three tests that carry the verdict inject their state and never wait:
   `SampleClipWarpModeMenuTest` builds the clip with `setWarpMarkers({{0,0},{88200,96}})` (`:104-105`)
   and re-drives the menu synchronously per gesture (`:141-163`); `SampleClipWarpModesTest` injects
   `warp.set` markers `{0,0}` / `{88200,96}` (`:301-305`); `SampleClipStretchTest:465-469` reads only
   the command reply. No `QTest::qWait`, no timer, no thread. The live transcript's only waiting is
   `control_socket_harness.wait_ready`, which polls `control.ping` until the engine reports ready;
   every assertion after it is on a synchronous command reply, and ctest sets
   `QT_QPA_PLATFORM=offscreen` for the menu test (`tests/CMakeLists.txt:4516`).
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked
   and stays consistent."** Nothing was changed, so no caller moved. For completeness: the only
   product caller of the refusal is `addClipWarpModeMenu` (`src/gui/ClipEditsMenu.cpp:191-221`),
   whose items all carry `warp.stretch` and route through `run()`; the sibling verbs of the group
   (`warp.add`, `warp.move`, `warp.remove`, `warp.set`, `warp.list`, and the transient modes'
   `rate_division` / `rate_ms`) are untouched and were exercised or read this session
   (`ControlWarpSupport.h`; the transcript calls `warp.set`, `warp.list`, `warp.stretch`,
   `control.transactions`).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check
   you added does not hit other callers that legitimately exceed it."** No limit or check was added,
   and no product file changed, so no legacy behaviour can move: the on-disk format is untouched
   (`warp.stretch` still writes only the `stretch` attribute of the clip's `<warp>` element, absent
   still means varispeed — `docs/PITCH-STRETCH.md:63-65`, `:368-372`).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** The table at the top: `src/core/ControlCommandsWarpEdit.cpp:329-334`,
   `:425-431`, `:592-595`; `src/core/SamplePlayHandle.cpp:137-141`; `docs/PITCH-STRETCH.md:66-69`,
   `:89-90`; `docs/KNOWN-LIMITATIONS.md:898-900`; and the tests that already assert it
   (`SampleClipWarpModeMenuTest.cpp:173-191`, `SampleClipStretchTest.cpp:465-469`,
   `SampleClipWarpModesTest.cpp:289-296`), with `WarpDocsAgree` gating the wording
   (`tests/warp-docs-agree.py:75`).
* **"Every acceptance criterion proven by a test you ran yourself."** Criterion 1, "the submenu lists
  six modes": `SampleClipWarpModeMenuTest:111-117` (test #595, EXIT 0). Criterion 2, "the checked
  mark moves to the chosen mode": `:157-163` (EXIT 0). Criterion 3, "the clip plays with the selected
  stretch behaviour": `SampleClipWarpModesTest` (#671) measures all six renders distinct, and
  `doc-figures`/`WarpDocsAgree` keep the numbers honest (EXIT 0). Criterion 4, "Ctrl+Z undoes the
  mode change": `:166-168` and the transcript's `control.undo` step (EXIT 0). All four hold once the
  clip has the rate change the contract requires; on a linear clip the command refuses, by contract.
* **"Each edit is ONE undo step, and every new or changed command has an honest reversibility
  class."** I changed no command. `warp.stretch` is `true_inverse`; the live
  `control.transactions` reply shows one record per call with the inverse `warp.stretch` re-issued
  with `previous_mode`, and one `control.undo` restored `re_pitch` (log `test-2-transcript.log`).
* **"Nothing you added runs on the audio thread."** Nothing was added to any `src/` file; the only
  committed file is this report. The invocation chain I exercised
  (`warp.stretch` -> `SampleClip::setWarpStretchMode` -> the clip's journal checkpoint) is the
  existing control-thread path, unchanged.
* **"Old projects still load and render exactly as before; new data round-trips."** See item 4: no
  product file changed, so the format and every legacy render are the ones already shipped.
* **"Completeness: the real user path and the agent path, and the edge case tried."** Agent path: the
  transcript above (refused -> markers -> accepted -> undo). User path: the menu test triggers the
  real `QAction` of the submenu and reads the model through `SampleClip::warpStretchMode()`. Edge
  cases covered by the same tests: a MIDI clip gets no submenu (`:252-257`), a build without Rubber
  Band refuses only Beats/Complex and keeps the previous check (`:146-156`), unknown mode name is
  `invalid_args` (`SampleClipWarpModesTest:297-299`), and the refusal writes nothing
  (`SampleClipStretchTest:465-469`).
* **"The GUI test drives the visible control and checks the SAME registered command ran."**
  `SampleClipWarpModeMenuTest` triggers each `QAction` (`:145`), asserts the action's `data()` is
  `warp.stretch` (`:117`), and unwinds through the registry's `control.undo` (`:167`).
* **"Qt 5.15 / MSVC / macOS portability."** No code was added; the cited code uses `QStringLiteral`,
  `QActionGroup` and `std::span`/`std::array`, all already in this file.

## Why I did not "fix" it instead

Making `warp.stretch` store a pitch-keeping mode on a linear clip would delete a documented refusal,
rewrite five documents (`docs/PITCH-STRETCH.md`, `docs/KNOWN-LIMITATIONS.md`,
`docs/CAPABILITIES-0.3.0.md:1304`, `docs/PITCH-STRETCH-TRANSCRIPT.md:11`, `docs/050-features/Q050-148.md:31`),
weaken the doc gate `tests/warp-docs-agree.py:75` and reverse four committed assertions. That is a
product decision about what the menu should do before a warp exists (Live greys the modes out until
Warp is on; this product refuses with a typed message and a next step), not a bug fix, and AGENTS.md
draws the line at "change only the buggy behaviour".

## Other findings

* `docs/KNOWN-LIMITATIONS.md:910-915` still states there is no warp UI at all, so an interface-only
  user cannot author the markers the refusal asks for; the pitch-preserving modes are reachable from
  the interface only after a warp exists. Not changed here — that is a feature lane, not this bug.
* The sweep record's `tooltip: ''` is a property of the catalog entry; the menu items do not set
  tooltips (only some, e.g. "Invert polarity", do). Cosmetic, unrelated to the refusal.
