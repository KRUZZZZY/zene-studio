FIXED

# cluster gui-1201-main-vol-t04-005dcb217181 — Inspector captions expose raw track identifiers

One finding, one verdict, one fix, two regression tests, one proof screenshot before and after.

## The finding

GUI sweep `050/m0-train-57`: after one click on the Inspector's track section the panel showed
`trk-2` / `trk-3` where a person reads a name. Luna's root cause: `trackSection()` builds the visible
caption from `trackTypeNameOf()` and `trackIdOf()`.

## Verdict: REAL

Evidence in this tree (base `005dcb2171`, line numbers as they are now; the reported `:337` is `:360`):

- `src/gui/shell/InspectorPanel.cpp:337` before the change (now `:360`):
  `column->addWidget(caption(tr("%1 track - %2").arg(control::trackTypeNameOf(track->type()), control::trackIdOf(track)), section));`
  The caption is built from two API values and put under the track's name field, where a person reads it.
- `src/core/ControlVocabulary.cpp:139-146` — `trackId()` is `QStringLiteral("trk-%1").arg(index)` and
  `trackIdOf()` is `trackId(track->id())`: the **stable id the control commands take**, declared at
  `include/ControlVocabulary.h:102` as the address form. It is not a name.
- `src/core/ControlEditSupport.cpp:66-77` — `trackTypeNameOf()` is the **wire** table
  (`"instrument"`, `"hidden_automation"`, ...), the snake_case keys `track.add` takes (its comment says
  "Wire name of a track type", `include/ControlEdit.h:83`).
- The intended contract: `docs/UI-SHELL.md:252-257` describes the Inspector as showing "the track's
  colour and name ... Mute and Solo ... volume and pan knobs"; no identifier is promised. The shape the
  caption had is the one the T04 heuristic forbids (`plans/ux-heuristics.md:32`: "raw ids or keys
  instead of names: snake_case, ui.menu.x, UUIDs" — that plan is not in this code-only worktree; the
  line is quoted, with its number, in
  `docs/qwen-fixes-2026-10/cluster-gui-1129-session-a-take-lane-audition-consolidate-34b5e30a245f.md:8`).
- Reproduced on the real binary before the fix (`shots-before/shot-inspector-track-crop.png`, sha256
  `5107bc60773b7c58dbc059ca518eb945bfd56cae8d90b4ae1bb782c595b31112`): the TRACK section of a fresh
  project with the track "Drums" selected reads `sample track - trk-9` under the name — the exact shape
  the finding reports, on this branch, driven through the socket.
- The same defect one function later (`InspectorPanel.cpp:434` before): the mixer channel's caption
  `tr("Mixer channel - %1").arg(id)`, shown as `Mixer channel - ch-1` on the master
  (`shots-before/shot-inspector-channel-crop.png`).

## The fix (at the cause)

- `src/gui/shell/InspectorPanel.cpp:93` — new `trackKindCaption(Track::Type)`: a table indexed by the
  enum (the pattern `control::trackTypeNameOf` uses, with the same `static_assert` over
  `Track::Type::Count`) of the **kind in words**: `"Instrument track"`, `"Pattern track"`,
  `"Sample track"`, `"Event track"`, `"Video track"`, `"Automation track"`,
  `"Hidden automation track"`, `"Folder track"`, `"Neutral track"`. An index outside the enum answers
  `tr("Track")`, so no caller can reach an identifier through it.
- `src/gui/shell/InspectorPanel.cpp:360` — the track caption is now
  `caption(trackKindCaption(track->type()), section)`: no type key, no id.
- `src/gui/shell/InspectorPanel.cpp:108` + `:457` — the sibling caption in the same file said
  `Mixer channel - ch-1`; `channelKindCaption()` answers `Master channel` (index 0, as this file's
  `channelLabel()` already treats it), `Bus channel` or `Mixer channel`. Fixed too, so the panel does
  not keep showing a raw identifier one section down.
- Nothing else moves: the id an agent or a script needs is still in `window.select`'s reply
  (`InspectorPanel::describe`, `src/gui/shell/InspectorSections.cpp:234-252`, untouched), and every
  command argument still carries `trk-<n>` / `ch-<n>` (`:235`, `:260`'s `placeholder` — see Other
  findings —, `:351`, `:457`'s populating lambda).

## Completeness: callers and siblings checked

- The two changed expressions are the only captions the Inspector builds from an id: the other
  `caption()` calls are column headings (`:327`, the clip rows) and whole sentences.
- `trackTypeNameOf()`'s remaining uses are command refusals and agent prose (`src/core/ControlCommandsTrackFolder.cpp:74`,
  `ControlCommandsWarp.cpp:179`, `ControlCommandsReference.cpp:140`, ...). They answer an agent, not a
  person looking at the Inspector, and the fix does not touch them.
- `trackIdOf()`'s remaining GUI uses are command arguments, not text (`InspectorPanel.cpp:235`,
  `:351`; `ArrangerOverlays.cpp:199`, `CommandFormFields.cpp:131`, ...). Unchanged.
- No header changed (`include/InspectorPanel.h` untouched), so no dependent target needs a rebuild
  beyond the ones rebuilt below; `zene`, `DevicePanelTest`, `MainWindowTest` and the two other
  Inspector tests were rebuilt and re-run.
- Realtime, undo, commands: the diff is construction-time `QLabel` text. No process/render code, no
  model, no command, no journal entry, no project-file change — so the audio thread, the undo stack
  (no new step at all) and `ControlCommandsSnapshot` are untouched. `git diff --stat`: two files,
  +116/−2, product file +27/−1.

## The regression test

`tests/src/gui/DevicePanelTest.cpp` (the existing file for this area; `tests/CMakeLists.txt:1393`):

- `:519 theTrackCaptionNamesTheKindInWords()` — for each kind this build creates (Instrument, Sample,
  Automation, Folder, Neutral; `Track::create` has no Event/Video case, `src/core/Track.cpp:539-553`),
  selects the track in a shown `InspectorPanel` and reads the section's caption: no identifier
  (`namesAnIdentifier()`, `:161`: `trk-2`/`ch-9`/snake_case) and the exact words.
- `:536 theChannelCaptionSaysWhatTheChannelIs()` — a new channel (`Mixer channel`), the same channel as
  a bus (`Bus channel`), the master (`Master channel`).
- Deterministic: no wall-clock timing, no sleep, no thread. It sets `ShellSelection` — the object a
  press on a track header sets (`include/ShellSelection.h:52-56`, `trackClicks()`), which is what
  rebuilds the Inspector — then reads the label the section drew (`QCoreApplication::processEvents()`
  only lets the pending layout show it, as the file's other Inspector tests already do).

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-main-vol-t04-005dcb217181.r1/logs`.

| Step | Exact command | Exit |
|---|---|---:|
| 1 RED: build the test | `cmake --build build --target DevicePanelTest -j4 > logs/build-1-red.log 2>&1` | 0 |
| 2 RED: the test without the fix | `cd build/tests && ./DevicePanelTest theTrackCaptionNamesTheKindInWords > logs/test-1-red-track.log 2>&1` | 1 (`FAIL! … the track caption shows an identifier: instrument track - trk-3`) |
| 3 RED: the sibling without the fix | `./DevicePanelTest theChannelCaptionSaysWhatTheChannelIs > logs/test-2-red-channel.log 2>&1` | 1 (`FAIL! … the channel caption shows an identifier: Mixer channel - ch-3`) |
| 4 GREEN: build product + tests | `cmake --build build --target zene DevicePanelTest MainWindowTest -j4 > logs/build-2-green.log 2>&1` | 0 |
| 5 GREEN: the track test | `./DevicePanelTest theTrackCaptionNamesTheKindInWords > logs/test-3-green-track.log 2>&1` | 0 (`PASS`) |
| 6 GREEN: the channel test | `./DevicePanelTest theChannelCaptionSaysWhatTheChannelIs > logs/test-4-green-channel.log 2>&1` | 0 (`PASS`) |
| 7 family, first pass | `ctest -R '^(DevicePanelTest\|MainWindowTest\|InspectorChannelRoutingTest\|InspectorAddInsertCaptureTest)$' --output-on-failure > logs/test-5-family.log 2>&1` | 8 — DevicePanelTest and MainWindowTest **Passed**; the two Inspector tests were **Not Run** (not built in this lane) |
| 8 build the two Inspector tests | `cmake --build build --target InspectorChannelRoutingTest InspectorAddInsertCaptureTest -j4 > logs/build-3-inspector-tests.log 2>&1` | 0 |
| 9 family, all four | same `ctest -R '^(DevicePanelTest\|MainWindowTest\|InspectorChannelRoutingTest\|InspectorAddInsertCaptureTest)$' … > logs/test-6-family.log 2>&1` | 0 (4/4 Passed) |
| 10 GUI harness | `QT_QPA_PLATFORM=offscreen timeout 900 python3 tests/control-devices.py build/zene logs/harness > logs/harness-1-devices.log 2>&1` | 0 (`PASS: device panel control-surface driver (every check held)`) |
| 11 GUI proof (after) | `QT_QPA_PLATFORM=offscreen python3 logs/drive-gui-1201.py build/zene logs/shots > logs/gui-2-driver.log 2>&1` | 0 (six checks held; `shot-inspector-track.png`, `shot-inspector-channel.png`) |
| 4b-1 patch out the product change | `git diff -- src/gui/shell/InspectorPanel.cpp > logs/fix.patch` | 0 (`PATCH_EXIT=0`) |
| 4b-2 reverse it | `git apply -R logs/fix.patch` | 0 (`REVERT_EXIT=0`; `git status --short` leaves only the test file) |
| 4b-3 rebuild without it | `cmake --build build --target zene DevicePanelTest -j4 > logs/build-4-red-after-revert.log 2>&1` | 0 |
| 4b-4 RED again | `./DevicePanelTest theTrackCaptionNamesTheKindInWords > logs/test-7-red-after-revert-track.log 2>&1` and `… theChannelCaptionSaysWhatTheChannelIs > logs/test-8-red-after-revert-channel.log 2>&1` | 1 and 1 (`instrument track - trk-3`, `Mixer channel - ch-3`) |
| 4b-5 GUI proof (before) | `QT_QPA_PLATFORM=offscreen python3 logs/drive-gui-1201.py build/zene logs/shots-before > logs/gui-3-before.log 2>&1` | 0 (`sample track - trk-9`, `Mixer channel - ch-1` in the pictures) |
| 4b-6 restore it | `git apply logs/fix.patch` | 0 (`APPLY_EXIT=0`) |
| 4b-7 rebuild with it | `cmake --build build --target zene DevicePanelTest -j4 > logs/build-5-green-restored.log 2>&1` | 0 |
| 4b-8 GREEN again | `./DevicePanelTest theTrackCaptionNamesTheKindInWords > logs/test-9-green-restored-track.log 2>&1` and `… theChannelCaptionSaysWhatTheChannelIs > logs/test-10-green-restored-channel.log 2>&1` | 0 and 0 (`Totals: 3 passed, 0 failed` each) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1-feature-check.log 2>&1` | 0 — `RESULT: PASS`, 8/8 (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity `no new item in your files`, file-length `no new item in your files`) |
| pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-main-vol-t04-005dcb217181 > logs/submit-1.log 2>&1` | 0 — `RESULT: PASS - submit` (commits on the branch, clean tree, report, tests, gates); the same check after the report's later edits (`logs/submit-2.log`) exited 0 too |

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
   (`git apply -R logs/fix.patch`, `REVERT_EXIT=0`), rebuilt (`build-4-red-after-revert.log`, exit 0):
   `test-7-red-after-revert-track.log` exit **1**, `test-8-red-after-revert-channel.log` exit **1**,
   with `FAIL! … the track caption shows an identifier: instrument track - trk-3` and
   `FAIL! … the channel caption shows an identifier: Mixer channel - ch-3`. Restored
   (`APPLY_EXIT=0`), rebuilt (exit 0): `test-9-…-track.log` exit **0**, `test-10-…-channel.log` exit
   **0**. The first RED run (`test-1`, `test-2`, before any product change existed) failed the same
   way, exit 1 and 1.
2. **Deterministic: no wall-clock timing, sleep or race.** The test injects the selection through
   `ShellSelection::setTrack()` / `setChannel()` — the exact object `ShellSelection::trackClicks()`
   sets on a real press (`include/ShellSelection.h:52-56`) and which `InspectorPanel` follows through
   `changed()` — then calls `rebuild()` and reads the caption label. No timer, no `QTest::qWait`, no
   thread, no file or socket; `QCoreApplication::processEvents()` only lets Qt show the widget the test
   just added (the file's existing Inspector tests do the same).
3. **The fix is at the cause and complete; every caller and sibling checked.** The cause is the two
   expressions that turned an id and a wire key into caption text; both are replaced by the kind in
   words (`:93`, `:360`) and its sibling caption in the same file (`:108`, `:457`). Every other
   `caption()` in the file is a column heading, and every remaining `trackIdOf()` /
   `trackTypeNameOf()` use in the GUI is a command argument or an agent-facing refusal — listed above
   with line numbers, all untouched.
4. **No collateral damage.** No project-file, model, command or undo code changed (`git diff --stat`:
   `InspectorPanel.cpp` +27/−1, `DevicePanelTest.cpp` +91); no limit or check was added, so nothing can
   reject another caller. The strings a saved project holds (`name`, `type`, ids) are untouched, and no
   code path reads the caption, so an old project loads and draws exactly as before; `MainWindowTest`
   (the shell's other Inspector reader, `MainWindowTest.cpp:467-480`) passes unchanged.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed — the verdict is REAL, with the code and the two
   reproductions cited above.

## Other findings (not fixed here)

- `src/gui/shell/InspectorPanel.cpp:260` — the channel name field's **placeholder** is still the raw
  `ch-<n>` (`setPlaceholderText(id)`), so a channel with no name shows a grey identifier in the field.
  It is a placeholder, not a caption, and changing it is a different surface from this finding's.
- `src/gui/shell/DevicePanel.cpp:368` — an insert's card subtitle reads `Insert on ch-3` (the raw
  channel id), the same T04 shape in the Device panel. Not this cluster's finding.
