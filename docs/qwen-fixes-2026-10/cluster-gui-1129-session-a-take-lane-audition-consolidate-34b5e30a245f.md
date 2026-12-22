FIXED

# cluster gui-1129-session-a-take-lane-audition-consolidate: the take-lane status line speaks API

Verdict: **REAL, FIXED**. The take-lanes panel put two kinds of internal identifier in front of the musician:
the command key on its "done" line (`clip.consolidate: done`) and, on a refusal, the engine's raw prose
verbatim - `clip-10 (0..56) crosses the region's edge (0..28); split it there first (clip.split) ...`. Both are
the shapes T04 forbids (`ux-heuristics.md:32`: "raw ids or keys instead of names: snake_case, ui.menu.x, UUIDs").
The fix removes the API vocabulary at both ends: the panel names the action, the command names the clips in
positions and words - so the refusal still says the way forward (T13, `ux-heuristics.md:38`).

## Evidence of the defect (this branch, before the fix)

- `src/gui/TakeLanesPanel.cpp:239` (HEAD): `m_status->setText(result.ok ? tr("%1: done").arg(command) : result.errorMessage);`
  - the success text is built from the command **key**; the failure text is the reply **verbatim**. This is the
  line the finding names (it is still 239).
- `src/core/ControlCommandsConsolidate.cpp:106-108` (HEAD): the refusal the sweep saw -
  `"%1 (%2..%3) crosses the region's edge (%4..%5); split it there first (clip.split) - ..."` with `%1` =
  `control::clipIdOf(clip)` (`clip-<n>`) and the literal `clip.split`.
- Siblings of that message, reachable from the same "Consolidate the comp" button in the same file:
  `ControlCommandsConsolidate.cpp:138` (`"no unmuted clip of %1 lies in %2..%3"` - raw `trk-<n>`),
  `:172-175` (`"%1's composite ... over %2..%3"` - raw id and raw ticks), `:219`
  (`"%1 is frozen: ... freeze.unfreeze first"` - raw id and command key). The four were rewritten together.
- The fifth refusal in that handler, `:213` ("%1 is not a sample track"), cannot reach this label: the panel
  hides the button for a non-sample track (`src/gui/TakeLanesPanel.cpp:203`). Left as it is, on purpose.
- Reproduced in this session by the new test on the unmodified product code (see the RED runs below):
  `the refusal shows clip-10, clip.split: "clip-10 (0..56) crosses the region's edge (0..28); split it there
  first (clip.split) - which half belongs to the consolidated clip is the caller's call"`.
- The sweep's own record agrees: `~/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-56/verdicts.jsonl`
  has `{"id": "flip|a-take-lane-audition-consolidate|T04", "verdict": "FAIL", "saw": "... exposes the raw clip
  identifier 'clip-12' and command key 'clip.split' ..."}`, and `chunk-02/final.md` carries the same line.

## The fix (two causes, both at the source of the words)

1. **The panel no longer prints the command key.** `TakeLanesPanel::run` takes the control's own label
   (`include/TakeLanesPanel.h:83-85`, `src/gui/TakeLanesPanel.cpp:238-243`), and all five callers pass the text
   the user reads on the button: "Add lane", "Use take", "Play all takes", "Comp", "Consolidate the comp"
   (`TakeLanesPanel.cpp:105, 131, 140, 193, 213`). The status now reads `Consolidate the comp: done`.
2. **The refusals speak of clips by place, not by id.** `src/core/ControlCommandsConsolidate.cpp` now renders
   every position with `musicaltime::positionText` (the user's own time format, as the panel does) and names the
   action in words:
   - `:104-113` `"a clip from %1 to %2 crosses the edge of %3 to %4: split it at the edge first - which half
     belongs to the consolidated clip is your call"`
   - `:140-143` `"nothing to consolidate: no unmuted clip lies between %1 and %2"`
   - `:174-180` `"the comp cannot take the consolidated clip from %1 to %2 on its base lane: that lane would
     exceed %3 spans; ..."`
   - `:221-225` `"the track is frozen: its clips are not what plays; unfreeze it first (Unfreeze track, in the
     track's menu)"`

Why here and not in the panel: showing `ControlResult::errorMessage` in a status line is the app's normal
convention (`src/gui/CollabPanel.cpp:137,145`, `src/gui/instrument/ExternalDeviceCard.cpp:159`), and the raw ids
in refusal prose are deliberate for the socket surface (`tests/src/core/ArrangementModesTest.cpp:377` asserts a
refusal *contains* the clip id). A panel-side humaniser would have to parse English. So the message that a
musician reads is written for a musician, and the panel's own contribution to the leak (the command key) is
removed. Structured reply fields (`result`, error kinds) are unchanged; no command, schema or snapshot changed.

## Test matrix

| Path | Covered by |
| --- | --- |
| Normal: a comp that covers the take, consolidate succeeds | new test, second half: status `Consolidate the comp: done`, one clip left |
| Failure: a take crossing the comp edge -> refusal | new test, first half: no id, no key, and it still says "split" |
| Sibling refusals of the same button (empty range, frozen track, composite budget) | same handler, same edit; empty-range path also driven by `ClipConsolidateTest::refusalsChangeNothing` |
| Exhaustion / large range | untouched: `ClipConsolidateTest::aRangeTooLargeToRenderIsRefusedBeforeItIsAllocated`, `theWholeSongRangeOfACommandIsRefusedAndChangesNothing` pass |
| Reconfiguration | untouched: comp spans, lanes and the panel's `refresh()` path are not edited |
| Audio thread | no change on it: a status label and error strings; nothing added to `process*`/`play*` |
| Platforms | `QString`, `QStringList`, `QRegularExpression`, `qEnvironmentVariable`, `QDir`, `std::vector` - Qt 5.15-safe; no Qt-6-only API; no POSIX path handling in the test |

## Determinism

The test drives real `QToolButton` clicks and reads the label; no timers, no sleeps, no threads. The only
environment input is `ZENE_GUI_SHOT_DIR` (evidence screenshots, unset in ordinary runs, no assertion depends on
it). Positions come from the app's own time format (bars/beats by default in the test), not from a clock.

## Commands run (EXIT codes copied from the logs)

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-a-take-lane-audition-consolidate-34b5e30a245f.r1/logs`

| Step | Command | Exit |
| --- | --- | --- |
| RED, first attempt (new test, product untouched) | `cmake --build build --target TakeLanesPanelTest -j4 > LOGS/build-1-red.log 2>&1` | 0 |
| RED, first attempt | `ctest -R '^TakeLanesPanelTest$' --output-on-failure > LOGS/test-1-red.log 2>&1` (from `build/tests`) | 8 (`the refusal shows clip-10, clip.split: "clip-10 (0..56) crosses the region's edge (0..28); split it there first (clip.split) ..."`) |
| GREEN build (panel + core) | `cmake --build build --target zene TakeLanesPanelTest -j4 > LOGS/build-2-green.log 2>&1` | 0 |
| GREEN | `ctest -R '^TakeLanesPanelTest$' --output-on-failure > LOGS/test-2-green.log 2>&1` | 0 (1/1) |
| Family | `cmake --build build --target ClipConsolidateTest TakeLaneCompTest -j4 > LOGS/build-3-family.log 2>&1` | 0 |
| Family | `ctest -R '^(ClipConsolidateTest\|TakeLaneCompTest\|TakeLanesPanelTest\|MidiCompLaneGuiTest)$' --output-on-failure > LOGS/test-3-family.log 2>&1` | 8 - `ClipConsolidateTest::refusalsChangeNothing` asserted the old wording `contains("clip.split")` (`ClipConsolidateTest.cpp:297`); `MidiCompLaneGuiTest` was not built in this tree yet (`Not Run`) |
| Family rebuilt (`MidiCompLaneGuiTest` built; the stale assertion re-pointed at "split") | `cmake --build build --target ClipConsolidateTest MidiCompLaneGuiTest -j4 > LOGS/build-4-family-and-midicomp.log 2>&1` | 0 |
| Family | `ctest -R '^(ClipConsolidateTest\|TakeLaneCompTest\|TakeLanesPanelTest\|MidiCompLaneGuiTest)$' --output-on-failure > LOGS/test-4-family.log 2>&1` | 0 (4/4) |
| 4b: product patch out | `git diff -- src/core/ControlCommandsConsolidate.cpp src/gui/TakeLanesPanel.cpp include/TakeLanesPanel.h > LOGS/fix.patch` | 0 |
| 4b: revert | `git apply -R LOGS/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target zene TakeLanesPanelTest -j4 > LOGS/build-5-reverted.log 2>&1` | 0 |
| 4b: reverted run | `ctest -R '^TakeLanesPanelTest$' --output-on-failure > LOGS/test-5-reverted.log 2>&1` | 8 |
| 4b: restore | `git apply LOGS/fix.patch` | 0 |
| Screenshot seam added to the test, rebuilt | `cmake --build build --target TakeLanesPanelTest -j4 > LOGS/build-6-shots.log 2>&1` | 0 |
| Single test with shots | `ZENE_GUI_SHOT_DIR=LOGS ./TakeLanesPanelTest theConsolidateStatusShowsNoClipIdOrCommandKey > LOGS/test-6-shots.log 2>&1` (from `build/tests`) | 0 (3 passed) |
| **4b final, RED** (patch out again) | `git diff -- ... > LOGS/fix.patch`, `git apply -R LOGS/fix.patch` | 0 / 0 |
| **4b final, RED build** | `cmake --build build --target zene TakeLanesPanelTest -j4 > LOGS/build-7-red-proof.log 2>&1` | 0 |
| **4b final, RED run** | `./TakeLanesPanelTest theConsolidateStatusShowsNoClipIdOrCommandKey > LOGS/test-7-red-proof.log 2>&1` | **1** (`the refusal shows clip-4, clip.split: "clip-4 (0..56) crosses the region's edge (0..28); split it there first (clip.split) ..."`) |
| **4b final, restore** | `git apply LOGS/fix.patch` | 0 |
| **4b final, GREEN build** | `cmake --build build --target zene TakeLanesPanelTest ClipConsolidateTest -j4 > LOGS/build-8-green-proof.log 2>&1` | 0 |
| **4b final, GREEN run** | `ZENE_GUI_SHOT_DIR=LOGS ./TakeLanesPanelTest theConsolidateStatusShowsNoClipIdOrCommandKey > LOGS/test-8-green-proof.log 2>&1` | **0** (3 passed, 0 failed) |
| Family, final state | `ctest -R '^(ClipConsolidateTest\|TakeLaneCompTest\|TakeLanesPanelTest\|MidiCompLaneGuiTest)$' --output-on-failure > LOGS/test-9-family-final.log 2>&1` | 0 (4/4) |
| GUI harness (socket, `window.screenshot`) | `mkdir -p LOGS/shell-shots && python3 tests/control-shell.py build/zene LOGS/shell-shots > LOGS/gui-1-control-shell.log 2>&1` | 0 (`PASS: shell control-surface driver (every check held)`) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gate-1-feature-check.log 2>&1` | 0 (`RESULT: PASS`, 8 rows PASS) |
| Pre-submit check (before the commit: expected FAILs) | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-a-take-lane-audition-consolidate-34b5e30a245f > LOGS/check-1-submit.log 2>&1` | 1 |

### One assertion re-pointed, not weakened

`tests/src/core/ClipConsolidateTest.cpp:297` asserted the refusal `contains("clip.split")`. The fix's whole point
is that this key leaves the message, so the assertion now requires `contains("split")`: the same requirement (the
refusal names the split step), in the words the user reads. The old expectation failed loudly
(`LOGS/test-3-family.log`), it did not disappear.

## Screenshots (evidence for the changed GUI entry point)

Both are the driven panel, `TakeLanesPanelTest theConsolidateStatusShowsNoClipIdOrCommandKey` with
`ZENE_GUI_SHOT_DIR` set (`LOGS/test-8-green-proof.log`, EXIT=0; the pictures are the `panel.grab()` the test takes
right after the real button click):

| File | sha256 | Shows |
| --- | --- | --- |
| `LOGS/take-lanes-consolidate-refused.png` | `de23891f7392ad29868a53fc054017f3bd63277b4a5deb304c3f2ee5f211d68b` | the status line: "a clip from 1.1.1 to 1.2.1.8 crosses the edge of 1.1.1 to 1.3.4: split it at the edge first - which half belongs to the consolidated clip is your call" |
| `LOGS/take-lanes-consolidate-done.png` | `7e0c80fa8a7c4b66a5293c4fd86ab134834b42d1a466a3dc6ac5ab120a85e743` | the status line after the click: "Consolidate the comp: done", the comp "1.1.1 to 1.2.1.8" |

The socket harness run also rendered the three views through `window.screenshot`
(`LOGS/shell-shots/shell-{arrange,mix,edit}.png`, sha256 `7ccf55fa…3029`, `673305db…efc1`, `7d305784…849a`):
the app still starts and paints with the changed panel.

## Files changed

- `src/core/ControlCommandsConsolidate.cpp` (fork-NEW, `tests/fork-sources.txt:1786`)
- `src/gui/TakeLanesPanel.cpp` (fork-NEW, `tests/fork-sources.txt:2464`) and `include/TakeLanesPanel.h`
- `tests/src/gui/TakeLanesPanelTest.cpp` (registered, `tests/upstream-modifications.txt:2127`)
- `tests/src/core/ClipConsolidateTest.cpp` (registered, `tests/upstream-modifications.txt:5661`)
- this report

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED with the final test:
  `LOGS/test-7-red-proof.log` EXIT=**1** (`leaked.isEmpty()` returned FALSE, printing
  `clip-4 ... (clip.split)`), GREEN: `LOGS/test-8-green-proof.log` EXIT=**0** (3 passed, 0 failed). The same pair
  was also taken earlier with `ctest` (`LOGS/test-5-reverted.log` EXIT=8 vs `LOGS/test-2-green.log` EXIT=0).
- **Deterministic.** No sleeps, timers, threads or wall-clock values: the test clicks five real `QToolButton`s and
  one `QCheckBox` through `QTest::mouseClick` and reads `panel.statusText()`; positions are the app's own
  `musicaltime` text, and the single environment seam (`ZENE_GUI_SHOT_DIR`) only writes PNGs.
- **Fix at the cause and complete - every caller and sibling checked.** Callers of the changed panel function:
  all five (`Add lane` `TakeLanesPanel.cpp:105`, `Use take` `:131`, `Play all takes` `:140`, `Comp` `:193`,
  `Consolidate the comp` `:213`) pass a label; `audition()` keeps its own wording ("Playing the comp" /
  "Auditioning lane %1") and is unchanged. Siblings of the changed messages: the four refusals of the same
  handler reachable from that button were rewritten together (`ControlCommandsConsolidate.cpp:104-113,140-143,
  174-180,221-225`); the fifth (`:213`, "not a sample track") cannot reach the label because the button is hidden
  for a non-sample track (`TakeLanesPanel.cpp:203`). The header declaration and the definition changed together,
  and every target that includes it was rebuilt (`zene`, `TakeLanesPanelTest`).
- **No collateral damage.** No reply field, error kind, schema, command id, undo step or save format changed -
  only the prose of four refusals and one label. Old projects load as before: nothing added touches persistence,
  and the family runs (`LOGS/test-4-family.log`, `LOGS/test-9-family-final.log`, 4/4) include the comp/consolidate
  and MIDI-comp paths. No limit was added, so nothing can reject a caller that legitimately exceeds one.
  `ClipConsolidateTest` and `TakeLaneCompTest` pass.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed: the verdict is FIXED.
- **Realtime / undo / commands.** Nothing added runs on the audio thread: the change is a `QLabel::setText` and
  four error strings, all on the GUI thread and in the command handler. No control command added or changed
  (`commands_snapshot.json` is untouched), so the canary does not move. Undo: `clip.consolidate` still records its
  one Track checkpoint; the test's success path leaves exactly one clip and the existing undo test still passes.
- **Registration and gates.** `LOGS/gate-1-feature-check.log` EXIT=0, all 8 rows PASS (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity,
  file-length - the last two "no new item in your files").
- **Tests added or changed** (pre-submit FAIL is about the commit, fixed by the commit that carries this report):
  `tests/src/gui/TakeLanesPanelTest.cpp` (new regression + two small helpers) and
  `tests/src/core/ClipConsolidateTest.cpp` (one assertion re-pointed, above).

## Other findings (not fixed here)

1. `src/core/ControlEditSupport.cpp:138-139` and `:193-194` (and the sibling
   `src/core/ControlCommandsVcaEditSet.cpp:185`) answer a bad or vanished target with `"'%1' is not a track id of
   the form trk-<n>"` / `"no clip %1 ..."`. The panel's `refresh()` (`TakeLanesPanel.cpp:286`) would show that
   verbatim if its track disappears, and `audition()` (`:251`) would show `comp.audition`'s refusal verbatim.
   That is the same class of leak on a rarer path; fixing it means changing the id vocabulary every command
   shares, which is out of this finding's scope.
2. The success line for the checkbox reads "Play all takes: done" (`TakeLanesPanel.cpp:140`); a state sentence
   ("Playing every take") would read better. Cosmetic, left alone (`tests/src/gui/CommandFormTest.cpp:698` style).
3. `build/tests/MidiCompLaneGuiTest` was not built in this tree at the start; the family run reported it `Not Run`
   (`LOGS/test-3-family.log`). It builds and passes after `cmake --build ... --target MidiCompLaneGuiTest`.
