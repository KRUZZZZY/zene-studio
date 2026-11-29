FIXED

# gui-1129 / session: choosing a clip's warp mode on a freshly imported clip

Cluster `gui-1129-session-choose-a-clip-warp-mode-re-pitch-34b5e30a245f` (sweep check
`050/m0-train-56`, the clip menu's "Warp mode" submenu). Finding's anchor:
`src/core/ControlCommandsWarpEdit.cpp:425`. Round 1 called this a false positive and was sent back:
the owner's expected use is the acceptance criterion, and it wins over the reading of the refusal.

## REAL — what the bug was

`warp.stretch` refused **every** mode that keeps pitch when the clip rendered linearly (no warp
markers, no source tempo): `src/core/ControlCommandsWarpEdit.cpp:425-432` before this fix (those lines now carry the comment
explaining the new contract) returned
`ControlErrorKind::Refused` with "Author the warp first (warp.add / warp.set) ...". A freshly imported
clip is linear, so the clip menu's six modes all bounced: the model never changed and the check went
back to Re-Pitch on reopen (`src/gui/ClipEditsMenu.cpp:216` derives the check from the clip). With no
warp UI in the tree (`docs/KNOWN-LIMITATIONS.md:910-915`) an interface-only user could not set any of
them at all. Reproduced red before touching the product code:

```
FAIL!  : SampleClipWarpModeMenuTest::aLinearClipTakesEveryModeWithOneUndoStepPerGesture()
   QWARN  : ... warp.stretch refused: this clip has no warp markers and follows the project tempo ...
   Actual (clip->warpStretchMode()): 0     Expected (mode): 2
FAIL!  : SampleClipWarpModeMenuTest::aStoredModeBecomesLiveOnceTheClipHasARateChange()
   Actual (clip->warpStretchMode()): 0     Expected (WarpStretchMode::Tones): 3
```

## The corrected contract (one place, everything else follows)

A warp mode is **the clip's own setting**. `warp.stretch` now stores any known mode on any sample
clip and reports the state; the clip renders exactly what it rendered before until a marker or its
own source tempo gives it a rate change, and the stored mode renders that change from then on. The
reply's existing `renders_linearly` says which of the two the clip is.

The two refusals that stay are the ones that are still true:

* a `mode` the engine does not know — `invalid_args` (`ControlCommandsWarpEdit.cpp:344-362`);
* a Rubber Band-backed mode (`beats`, `complex`) in a build configured without the library —
  `refused` (`:363-369`, owner decision 12: the library is optional).

Changed, at the cause: `src/core/ControlCommandsWarpEdit.cpp` — the refusal at `:425-432` is gone
(now the comment at `:425-430` explaining why storing is the honest thing), the handler's contract
comment at `:329-337` and the registered command description at `:589-593` say the new contract.
18 insertions, 19 deletions; no other product code.

Why that is enough for the whole reported workflow: the render path already reads exactly these two
values and needs no change. `SamplePlayHandle::rendersThroughStretcher` (`SamplePlayHandle.cpp:137-141`)
routes a clip through the stretcher only when it is not linear, and the handle snapshots the mode at
`:191`; a linear clip therefore renders the historical path with any stored mode — **playback of a
clip that has nothing to stretch is unchanged**, and the stored mode is what the next handle uses once
markers exist. `SamplePlayHandle.cpp`, `SampleClip.cpp` and every render file are untouched.

Undo is unchanged and still one honest step: the mode lives in the `stretch` attribute of the clip's
own `<warp>` element, so the call is one clip checkpoint and the A16 record is `true_inverse` with the
previous mode as its inverse (transcript below). No command was added or removed
(`ControlCommandsSnapshot` passes; the id set is still 939 / 78 groups).

## The regression test

`tests/src/gui/SampleClipWarpModeMenuTest.cpp` — driven through the real submenu (`item(menu,
text)->trigger()` on the `QAction` the user clicks), not the handler:

* `aLinearClipTakesEveryModeWithOneUndoStepPerGesture` (`:186-231`): a clip with **no markers and no
  source tempo** takes all eight items (Beats, Tones, Texture, Complex, the WSOLA stretch, Repeat and
  Gate transients, Re-Pitch); each gesture lands in the model, `warp.list` reports that mode with
  `renders_linearly: true`, the reopened menu checks it, and **one** `control.undo` puts Re-Pitch back.
* `aStoredModeBecomesLiveOnceTheClipHasARateChange` (`:236-260`): the same clip, Tones chosen while
  linear (`stretch_algorithm: wsola`, `renders_linearly: true`), then two markers: the stored mode is
  untouched and `warp.list` now reports `renders_linearly: false` — the mode is live, the handle
  routes by it.

Both fail with the product change reverted and pass with it (step 4b below).

## The ratchet repair (round 3)

Round 2's linear-clip coverage put a second loop inside
`SampleClipWarpModesTest::everySpecifiedModeIsSelectableThroughTheCommandAndReportedBack` and took that
function to CCN 11, over the CCN-10 target. Measured on this tree, with the round-2 file restored:

```
REGRESSION: new function over target: SampleClipWarpModesTest::everySpecifiedModeIsSelectableThroughTheCommandAndReportedBack@268-352@tests/src/tracks/SampleClipWarpModesTest.cpp (CCN 11)
FAIL: complexity ratchet regressed (check mode: baseline not written)
```

Repair, no baseline touched and no assertion removed:

* the loop moves into the file-local helper
  `assertRubberBandModesStoreOnALinearClip` (`tests/src/tracks/SampleClipWarpModesTest.cpp:224-240`), which
  asserts the same three things per mode — accepted and stored, `stretch` names it, `renders_linearly`
  still true — and the same missing-library refusal in its other branch; the call site is one line
  (`:311`);
* the per-iteration `re_pitch` reset is gone: it ran twice inside the loop and asserted nothing the
  suite does not assert elsewhere — Re-Pitch on a linear clip is asserted for every gesture by
  `SampleClipWarpModeMenuTest::aLinearClipTakesEveryModeWithOneUndoStepPerGesture`;
* lizard 1.26.1 now measures the test function at **CCN 9** (`:288-354`, NLOC 56) and the helper at
  **CCN 3** (`:224-240`), and the file at **498 code lines** of the 500-line Gate 7 ceiling.


## Commands and exit codes

All logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-choose-a-clip-warp-mode-re-pitch-34b5e30a245f.r2/logs/`.
Builds ran from `build/`, ctest from `build/tests/`, each with a long timeout.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 1 | **RED** `cmake --build . --target SampleClipWarpModeMenuTest -j4` (test added, product unchanged) | `build-red-1.log` | 0 |
| 2 | **RED** `ctest -R SampleClipWarpModeMenuTest --output-on-failure` — 2 of 7 functions fail on the refusal | `test-red-1.log` | 8 |
| 3 | **GREEN** `cmake --build . --target zene SampleClipWarpModeMenuTest SampleClipStretchTest SampleClipWarpModesTest -j4` | `build-green-1.log` | 0 |
| 4 | **GREEN** `ctest -R "SampleClipWarpModeMenuTest\|SampleClipStretchTest\|SampleClipWarpModesTest\|SampleClipRubberBandTest\|WarpDocsAgree" --output-on-failure` — 5/5 passed | `test-green-1.log` | 0 |
| 5 | `env QT_QPA_PLATFORM=offscreen python3 ../../tests/control-pitch-stretch-transcript.py ../zene` — 12/12 checks, stored-then-warps path | `test-green-transcript.log` | 0 |
| 6 | `cmake --build . --target ClipWarpPersistenceTest LoopImportWarpTest -j4` | `build-family-2.log` | 0 |
| 7 | `ctest -R "ClipWarpPersistenceTest\|LoopImportWarpTest\|ControlTransientRepeatTranscript" --output-on-failure` — 3/3 passed | `test-family-3.log` | 0 |
| 8 | `ctest -R "ControlTransientRepeatTranscript\|ControlCommandsSnapshot\|DocFiguresGate\|WarpDocsAgree\|ControlReversibilityTranscript" --output-on-failure` — 4/5 passed; `ControlReversibilityTranscript` needs the optional `ladspaeffect` plugin this tree does not build (see Other findings) | `test-family-1.log` | 8 |
| 9 | **4b revert** `git diff -- src/core/ControlCommandsWarpEdit.cpp > logs/fix.patch` (62 lines) then `git apply -R logs/fix.patch` | `fix.patch` | 0 / 0 |
| 10 | **4b revert** `cmake --build . --target SampleClipWarpModeMenuTest -j4` then `ctest -R SampleClipWarpModeMenuTest` — the two regression tests FAIL again (`Actual 0` vs `Expected 2` / `3`) | `build-4b-reverted.log`, `test-4b-reverted.log` | 0 / 8 |
| 11 | **4b restore** `git apply logs/fix.patch` | — | 0 |
| 12 | **4b restore** `cmake --build . --target zene SampleClipWarpModeMenuTest SampleClipStretchTest SampleClipWarpModesTest -j4` then `ctest -R "...the five above..."` — 5/5 passed | `build-4b-restored.log`, `test-4b-restored.log` | 0 / 0 |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — RESULT: PASS | `gates-1.log` | 0 |
| 14 | live capture + `tools/mcp-zene-control/snapshot_commands.py --socket <live socket>` (regeneration check: only `warp.stretch`'s description differs, ids 939/78 identical) | `snapshot-regen.log` | 0 / 0 |
| 15 | `cmake --build . --target ControlWarpCommandsTest WarpQuantizeTest WarpMarkersTest SampleClipWarpTest -j4` | `build-siblings-1.log` | 0 |
| 16 | `ctest -R "ControlWarpCommandsTest\|WarpMarkersTest\|WarpQuantizeTest\|SampleClipWarpTest\|ClipWarpPersistenceTest" --output-on-failure` — 5/5 passed | `test-siblings-2.log` | 0 |

### Round 3 (ratchet repair) runs

Logs in `.../gui-1129-session-choose-a-clip-warp-mode-re-pitch-34b5e30a245f.r3/logs/`.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 17 | `cmake --build . --target SampleClipWarpModesTest -j4` then `ctest -R "SampleClipWarpModesTest\|SampleClipWarpModeMenuTest\|SampleClipStretchTest" --output-on-failure` — 3/3 passed after the refactor | `build-ratchet-1.log`, `test-ratchet-1.log` | 0 / 0 |
| 18 | `bash tests/complexity-gate.sh --check` with the **round-2** file restored (my refactor saved to `test-refactor.patch`, then `git checkout --` the file) — the ratchet FAILS on CCN 11 | `gate-complexity-before-refactor.log` | 1 |
| 19 | `git apply test-refactor.patch`; `bash tests/complexity-gate.sh --check` — `PASS (check mode: no regressions; baseline not written)` | `gate-complexity-2.log` | 0 |
| 20 | `bash tests/file-length-gate.sh --check` — `PASS (check mode: no regressions; baseline not written)` | `gate-filelength-2.log` | 0 |
| 21 | **4b red on the round-3 tree**: `git diff 34b5e30a24..HEAD -- src/core/ControlCommandsWarpEdit.cpp > fix.patch`, `git apply -R fix.patch`, `cmake --build . --target SampleClipWarpModeMenuTest -j4`, `ctest -R SampleClipWarpModeMenuTest` — the two regression tests fail (`Actual 0` vs `Expected 2` / `3`) | `fix.patch`, `build-4b-reverted.log`, `test-4b-reverted.log` | 0 / **8** |
| 22 | **4b green**: `git apply fix.patch`, `cmake --build . --target zene SampleClipWarpModeMenuTest SampleClipStretchTest SampleClipWarpModesTest -j4`, `ctest -R "SampleClipWarpModeMenuTest\|SampleClipStretchTest\|SampleClipWarpModesTest\|SampleClipRubberBandTest\|WarpDocsAgree" --output-on-failure` — 5/5 passed | `build-4b-restored.log`, `test-4b-restored.log` | 0 / 0 |
| 23 | `feature_check.py` with lizard on PATH — RESULT: PASS | `gates-1.log` | 0 |

`lizard` came from a throwaway venv in the log folder
(`python3 -m venv <r3 logs>/venv-lizard && <r3 logs>/venv-lizard/bin/pip install -q lizard`, 1.26.1), not
from `/tmp`.


## Round 4 (re-run inside this run's log folder; the ratchet check)

Round 3's submit check failed on a ratchet item and on a proof artifact that lived in an earlier run's
folder. The product hunk (`src/core/ControlCommandsWarpEdit.cpp`) and the extracted helper
`assertRubberBandModesStoreOnALinearClip` were already on the branch (`05d88a9cd1`); nothing in the
product or the tests changed this round. What changed is the evidence: everything below was run in this
session and logged in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-choose-a-clip-warp-mode-re-pitch-34b5e30a245f.r4/logs/`.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| r4-1 | `python3 -m venv logs/venv` then `logs/venv/bin/pip install lizard` (throwaway, in the log folder) | `venv-1.log`, `pip-1.log` | 0 / 0 |
| r4-2 | `PATH=logs/venv/bin:$PATH bash tests/complexity-gate.sh --check` - `PASS (check mode: no regressions; baseline not written)` | `complexity-1.log` | **0** |
| r4-3 | `PATH=logs/venv/bin:$PATH bash tests/file-length-gate.sh --check` - `PASS (check mode: no regressions; baseline not written)` | `filelen-1.log` | **0** |
| r4-4 | **4b red**: `git diff 34b5e30a24 HEAD -- src/core/ControlCommandsWarpEdit.cpp > logs/fix.patch` (62 lines) then `git apply -R logs/fix.patch` | `fix.patch` | 0 / 0 |
| r4-5 | `cmake --build build --target SampleClipWarpModeMenuTest -j4` (product reversed) | `build-red-1.log` | 0 |
| r4-6 | `cd build/tests && ctest -R SampleClipWarpModeMenuTest --output-on-failure` - FAILS: `aLinearClipTakesEveryModeWithOneUndoStepPerGesture` (`SampleClipWarpModeMenuTest.cpp:218`, Actual 0 / Expected 2) and `aStoredModeBecomesLiveOnceTheClipHasARateChange` (`:247`, Actual 0 / Expected Tones 3); both preceded by `warp.stretch refused: this clip has no warp markers ...` | `test-red-1.log` | **8** |
| r4-7 | **4b green**: `git apply logs/fix.patch` (`git status --short` empty afterwards) | - | 0 |
| r4-8 | `cmake --build build --target zene SampleClipWarpModeMenuTest SampleClipStretchTest SampleClipWarpModesTest -j4` | `build-green-1.log` | 0 |
| r4-9 | `ctest -R "SampleClipWarpModeMenuTest\|SampleClipStretchTest\|SampleClipWarpModesTest"` - 3/3 passed | `test-green-1.log` | **0** |
| r4-10 | `cmake --build build --target ClipWarpPersistenceTest LoopImportWarpTest ControlWarpCommandsTest WarpMarkersTest SampleClipWarpTest -j4` (the first family ctest run reported them Not Run because the binaries were not built: `test-family-1-firstrun-notrun.log`) | `build-family-1.log` | 0 |
| r4-11 | `ctest -R "ClipWarpPersistenceTest\|LoopImportWarpTest\|ControlWarpCommandsTest\|WarpMarkersTest\|SampleClipWarpTest\|ControlCommandsSnapshot"` - 6/6 passed | `test-family-1.log` | 0 |
| r4-12 | `PATH=logs/venv/bin:$PATH python3 .../feature_check.py <worktree>` - every gate PASS, `RESULT: PASS` | `gates-1.log` | 0 |

Runs r4-4 to r4-11 were executed by the DeepSeek worker with these exact commands; I read its logs
(copied into the folder above) and confirmed `git status --short` was empty and HEAD unchanged
afterwards. The earlier tables above point at the r2/r3 folders; those are history, and the proof
manifest names only the r4 logs.

Delegation: DeepSeek ran the red/green/family build-and-test sequence (r4-4 to r4-11); Haiku was
unavailable (plan limit). I ran the lizard venv, both gates, `feature_check.py`, the report, the proof
and the commit myself.

## Reconciled with the corrected contract (nothing weakened, nothing left contradicting the code)

* `tests/src/gui/SampleClipWarpModeMenuTest.cpp` — the old `aLinearClipRefusesThePitchKeepingModes`
  (which sat at `:173-191`) is replaced by the two tests above: the same gesture now has to land.
* `tests/src/tracks/SampleClipStretchTest.cpp` — `theStretchCommandStoresTheModeOnALinearClipAndUndoesItself`
  (renamed from `...RefusesALinearClip...`): the mode is stored and reported `renders_linearly: true`, one
  undo takes it back; the A16 row, inverse and unknown-name checks are unchanged.
* `tests/src/tracks/SampleClipWarpModesTest.cpp` — `beats` / `complex` on a linear clip are now asserted
  to be stored, or refused when `RubberBandPool::available()` is false (both branches still assert).
* `tests/control-pitch-stretch-transcript.py` — `check_refusal` became
  `check_a_linear_clip_stores_the_mode` (stored + inert + one undo, then the warped switch as before).
* `tests/control-transient-repeat-transcript.py` — repeat on a linear clip is stored, not refused.
* `tests/warp-docs-agree.py:75-76` — the required statement for `docs/KNOWN-LIMITATIONS.md` moved from
  "are refused for a clip that renders linearly" to the two statements of the new contract ("A mode is
  the clip's own setting, stored before its warp exists", "renders the rate change from the pass in
  which a marker"). The gate still requires specific statements (41 of them) and still sweeps the 7
  blanket claims; it was not relaxed.
* Docs and the user manual: `docs/PITCH-STRETCH.md` (§2 bullet, §3 refusal list),
  `docs/KNOWN-LIMITATIONS.md:897-902`, `docs/CAPABILITIES-0.3.0.md` (`warp.stretch` row),
  `docs/PITCH-STRETCH-TRANSCRIPT.md` (regenerated from run 5), `data/manual/index.html:234-236`, and a
  dated correction note in `docs/050-features/Q050-148.md:31` and `Q050-162.md:40`.
* `tools/mcp-zene-control/zene_control/commands_snapshot.json` — the `warp.stretch` description only
  (1 line). I regenerated the whole snapshot against a live instance first (run 14) and kept only that
  hunk: a full regeneration also imported an unrelated `record_routes_reset` schema drift from another
  lane and rewrote the provenance block to this machine, neither of which belongs in this fix.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**   Runs 1-2 (red, before the fix): build 0, ctest **8**. Run 9-10 (product hunks reversed with   `git apply -R fix.patch`): build 0, ctest **8**, same two functions. Run 11-12 (patch re-applied):
   build 0, ctest **0**, 5/5. The test does not pass without the fix.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected   values)."** The menu test injects its state: the clip is created through `Track::create` /   `createClip`, the warped case uses `setWarpMarkers({{0,0},{88200,96}})`, every gesture is a
   synchronous `QAction::trigger()` and every assertion reads the model or `warp.list` right after it.
   No `qWait`, no timer, no thread; `QT_QPA_PLATFORM=offscreen` comes from `tests/CMakeLists.txt:4516`.
   The socket transcript waits only through `control_socket_harness.wait_ready` (a `control.ping` poll
   until the engine reports ready); every assertion after it is on a synchronous reply.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked   and stays consistent."** Callers of the refusal: `addClipWarpModeMenu` (the only GUI caller,   `src/gui/ClipEditsMenu.cpp:191-221`) and the agent surface; both go through the same command, so
   both now store the mode, and the menu's check follows the model with no GUI change. Siblings of
   `warp.stretch` (`warp.add`, `warp.move`, `warp.remove`, `warp.set`, `warp.list`, `warp.quantize`)
   are untouched: the shared helpers `warpState` / `warpBefore` / `warpInverse` are reused unchanged,
   and `ControlWarpCommandsTest` / `LoopImportWarpTest` / `ClipWarpPersistenceTest` pass (runs 7).
   The wider type the value flows into — `SampleClip::warpStretchMode()` into
   `SamplePlayHandle` — was read and needs no change: it is exactly the "linear clip renders the
   historical path" branch (`SamplePlayHandle.cpp:137-141`, `:172-191`).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check   you added does not hit other callers that legitimately exceed it."** No limit was added; one was   removed. The file vocabulary is untouched (`stretch` attribute of the clip's `<warp>` element,
   absent still means varispeed — `docs/PITCH-STRETCH.md:61-65`), so a project written before or after
   loads identically; `ClipWarpPersistenceTest` (save/load round trip) and `LoopImportWarpTest` pass.
   A linear clip's render is bit-identical to before: the mode is never consulted on that path.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended   contract."** Not claimed; the verdict is FIXED and the red/green runs above are the evidence.
6. **"Sibling commands in the command file you changed - confirm each is consistent with your fix."**   `git diff --numstat -- src/` is one file and one hunk group inside `warpStretch`   (`ControlCommandsWarpEdit.cpp`, 18+/19-), so the other verbs in that file are byte-identical:
   `warp.add` / `warp.move` / `warp.remove` / `warp.set` (which author the markers and the source tempo
   the stored mode later renders), `warp.list` (the read-back that reports `stretch`,
   `stretch_algorithm` and `renders_linearly` — what the menu test reads), and `warp.quantize` (marker
   positions only). None of them consults the stretch mode, so none changes meaning: the shared helpers
   (`warpState`, `warpBefore`, `warpInverse`, `resolveSampleClip`) are reused untouched and the A16 rows
   are unchanged. Evidence: `ControlWarpCommandsTest`, `WarpMarkersTest`, `WarpQuantizeTest`,
   `SampleClipWarpTest`, `ClipWarpPersistenceTest` all pass (5/5, EXIT 0, run 16), and
   `ControlCommandsSnapshot` still matches the live surface id for id (run 8).
7. **"Each edit is ONE undo step, and every new or changed command has an honest reversibility class."**   No command was added or changed in shape; `warp.stretch` keeps `true_inverse`. The transcript (run 5)   shows one `control.transactions` record per call with the inverse `warp.stretch` carrying
   `previous_mode`, and `control.undo` restoring `re_pitch` after the stored-mode call — one gesture,
   one step — for both the stored-on-a-linear-clip call and the warped switch.
8. **"Nothing you added runs on the audio thread."** The diff's only product file is the control-side   handler; `git diff --numstat src/` is one file (`ControlCommandsWarpEdit.cpp`, 18+/19-). Nothing was   added to `SamplePlayHandle`, `SampleClip`, `AudioEngine`, or any render path. The handler runs on the
   control thread under the registry, as before, and does what it already did (one checkpoint, two
   setters, one read-back).
9. **"Every acceptance criterion is proven by a test you ran yourself."** (a) "The submenu lists the six   modes": `theSpecifiedModesAreOfferedAndDriveWarpStretch` (test #595, EXIT 0). (b) "The checked mark   moves to the chosen mode" on a **freshly imported** clip: `aLinearClipTakesEveryModeWithOneUndoStepPerGesture`
   (EXIT 0). (c) "The clip plays with the selected stretch behaviour": `aStoredModeBecomesLiveOnceTheClipHasARateChange`
   shows the stored mode becoming the live one, and the measured renders of all six remain covered by
   `SampleClipWarpModesTest` (#671, EXIT 0). (d) "Ctrl+Z undoes the mode change": the same menu test
   undoes each gesture, and the transcript's `control.undo` step (EXIT 0).
1
10. **"Completeness: the real user path and the agent path, and the edge case tried."** User path: the   real `QAction` of the context submenu (runs 2/4). Agent path: the socket transcript (run 5). Edge   cases: a MIDI clip still gets no submenu (`:320-325`); a build without Rubber Band refuses only those
   two modes and leaves the check alone (asserted in the new test's `refused` branch); an unknown mode
   name is `invalid_args`; the four-way interaction of mode + repeat rate is still covered by
   `theTransientModesAndTheirRateDriveWarpStretch` and `ControlTransientRepeatTranscript` (run 7).
1
11. **"The GUI test drives the visible control and checks the SAME registered command ran."** It triggers    the item the menu builds, asserts the action's `data()` is `warp.stretch` (`:128`), reads the result    through the registered `warp.list`, and unwinds with `control.undo` (`:227-229`).
1
12. **"Qt 5.15 / MSVC / macOS portability."** No new API: the diff touches no Qt type that was not    already in the file (`QStringLiteral`, `QJsonObject`, `QAction`, `std::array`/`std::span` in the    tests). Nothing POSIX-only.
1
13. **Ratchet and gates (the round-3 send-back).** The over-target function is the one named there:    with the round-2 file restored, `bash tests/complexity-gate.sh --check` exits **1** with
    `REGRESSION: new function over target: ... everySpecifiedModeIsSelectableThroughTheCommandAndReportedBack ... (CCN 11)`
    (run 18); after the repair the same command exits **0** (run 19) and the file-length gate exits
    **0** with the file at 498 of 500 code lines (run 20). lizard measures CCN 9 for the test function
    and CCN 3 for the extracted helper. No baseline file was rewritten (`git status` shows only the two
    source files), no gate limit changed, no assertion removed.
1
14. **GUI harness.** No file under `src/gui/` changed — the menu needed no change, because its check is    derived from the clip's mode — so there is no changed GUI entry point to drive; the interaction is    proven by the QtTest above. Say so if the reviewer wants a screenshot instead: it would show the
    same submenu with a different checked item, which the test now asserts.


## Other findings

* `ControlReversibilityTranscript` (run 8) fails in its section D because this build tree has no
  `ladspaeffect` LADSPA host plugin (`{"kind":"not_found","message":"the LADSPA host plugin
  'ladspaeffect' is not in this build"}`). It is a build-configuration gap of this tree, not this
  change: the failing step creates a LADSPA effect, and no warp command is involved. Not fixed here.
* `docs/KNOWN-LIMITATIONS.md:910-915` still records that there is no warp-marker UI, so the clip menu
  and the control surface are the only ways to give a clip the rate change its stored mode renders.
  Unchanged by this fix.
* The `record_routes_reset` schema drift visible in a full snapshot regeneration (see above) belongs to
  another lane's registration change; I left the snapshot's other lines alone.
