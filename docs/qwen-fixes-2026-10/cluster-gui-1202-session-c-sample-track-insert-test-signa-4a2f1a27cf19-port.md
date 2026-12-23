FIXED

# Cluster gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19-port

Port of the accepted fix for Luna's sweep finding (heuristic T04, severity ugly): a sample track's
**More > Insert Test Signal...** opened the `sample.generate` command form, and the explanation at the top of
the form read like a note to the developer: it named `Track::createClip`, `SampleClip::setSampleBuffer` and a
design-document path.

This port branch is based on `050/m0-train-82` (`f52c148cbf`). It carries the functional change, the offline
snapshot entry, the regression test and this prose report from the source branch, adapted to this tree.
The two run-output `.log` evidence files from the source branch are **not** committed here; only their sha256
hashes and summarized results are recorded below. The screenshot `.png` is kept because it is not a refused
evidence type (Gate 11 accepts it; `tests/evidence-gate.sh` reports 0 refused files with the 7 existing
exemptions unchanged - no exemption was added for logs).

## Verdict: REAL (reproduced on this branch this session)

The form's about line is built at `src/gui/CommandForm.cpp:103`
(`new QLabel(commandDescriptionInWords(m_call.id), this)`), and `commandDescriptionInWords`
(`src/gui/CommandMetadata.cpp:383-386`) returns the registered description because `sample.generate` has no
entry in `descriptionWordings()`. The description at `src/core/ControlCommandsSample.cpp:210` (at the base)
read "... routed through the non-destructive clip model: Track::createClip makes the clip and
SampleClip::setSampleBuffer hands it the source ... (decision design/specs/DECISION-706-DESTRUCTION-MODEL.md)
... sample.edit_range (docs/KNOWN-LIMITATIONS.md)."

Reproduced by driving the real menu entry in `DevicePanelTest`: `ShellCommandMenus::populateTrack` -> the
"Insert Test Signal..." `QAction` -> `trigger()` -> the visible `CommandForm` -> `commandFormAbout` label.

## Fix (at the cause)

`src/core/ControlCommandsSample.cpp:205-223` - the registered description itself now says the clip model and
the one-undo promise in words, keeps the menu route, args, defaults and `sample.edit_range`, and carries no
C++ scope, header path or design-document path. The design record stays in the file's own comment for
developers. This repairs every surface at once: the form (`CommandForm.cpp:103`), the command palette detail
(`CommandPalette.cpp:164`), and the agent text (`control.commands_list`, MCP, offline snapshot).

`tools/mcp-zene-control/zene_control/commands_snapshot.json:28954` - the same description in the
`sample.generate` entry, so the offline snapshot agrees with the binary. No id, group, schema, argument,
result shape, reversibility row, journal checkpoint or undo step changed.

## Regression test

`tests/src/gui/DevicePanelTest.cpp`:

- `:219-237` `codeInFormHelp(help)` returns "" when the help has no `::`, `.md`, `design/specs`, `nullptr`
  and still contains `Insert Test Signal...`, `Undo`, `sample.edit_range`, `sample track`.
- `:239-250` `captureFormProof` takes the product's `window.screenshot` (or the offscreen form grab) only
  when `ZENE_GUI_PROOF_DIR` is set; evidence, never an assertion.
- `:1013-1039` `theInsertTestSignalFormReadsWithoutImplementationDetail` builds a sample track, opens the
  real "Insert Test Signal..." action, finds the visible `CommandForm`, checks `commandFormAbout` equals the
  registered description, and checks `codeInFormHelp(...)` is empty. The action runs `CommandRun`
  synchronously; there is no timer, sleep, thread or event-loop wait in this case.

### Test matrix

| Path | Coverage |
|---|---|
| Normal - form from the real menu | `theInsertTestSignalFormReadsWithoutImplementationDetail` |
| Normal - help is still the registered description | same case (`QCOMPARE` to registry description) plus existing `theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip` |
| Agent text keeps route words | `ControlRegistryTest`, `SampleEditorDocsTest`, `ControlCommandsSnapshot` in the family run |
| Failure/refusal | display text only; `CommandForm::accept` refusal path and the one-undo creation path are untouched and still covered by the existing menu-action case |
| Exhaustion | not applicable: no count, bound, allocation or resource touched; generation cap and song-length checks untouched |
| Reconfiguration | not applicable: registration-time text; no project/config/save data read or written |
| Audio thread | none: no render/process/play/mixer code touched; string read at registration and when a GUI form is shown |
| Platform build | Qt 5.15/6 and MSVC neutral: one `QDir`, `qgetenv`, `QStringList`, concatenated `QStringLiteral`; no Qt-6-only API, no POSIX absolute path in the test |

## Commands run on this port branch (this session, after the freshen merge)

`<L>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19-port.r3/logs`.
`<wt>` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19-port`.

The product change is already committed in `ee54b22b14`; `fix.patch` was regenerated from that port
commit (`ee54b22b14^..ee54b22b14`), and `git apply --check -R` exited 0, so the reverting patch targets
the current tree exactly.

| # | Command | Exit | Result / note |
|---|---|---|---|
| 1 | `git diff ee54b22b14^ ee54b22b14 -- src/core/ControlCommandsSample.cpp tools/mcp-zene-control/zene_control/commands_snapshot.json > <L>/fix.patch` then `git apply --check -R <L>/fix.patch` | 0 / 0 | product diff captured; reverse apply cleanly checked (`<L>/fix.patch`) |
| 2 | `git apply -R <L>/fix.patch` | 0 | product change reverted, test kept (`<L>/20-apply-reverse.log`) |
| 3 | `cmake --build <wt>/build --target zene DevicePanelTest -- -j4` | 0 | reverted build (`<L>/21-build-red.log`) |
| 4 | `cd <wt>/build/tests && ctest -R '^DevicePanelTest$' --output-on-failure` | **8** | **RED**: `0% tests passed, 1 tests failed out of 1` (`<L>/22-test-red.log`) |
| 5 | `cd <wt>/build/tests && ./DevicePanelTest theInsertTestSignalFormReadsWithoutImplementationDetail` | **1** | **RED** assertion: `FAIL! ... 'codeInFormHelp(about->text()).isEmpty()' returned FALSE. (the help carries '::': ... Track::createClip ... SampleClip::setSampleBuffer ...)` (`<L>/23-test-red-case.log`) |
| 6 | `git apply <L>/fix.patch` | 0 | product fix restored (`<L>/24-apply-restore.log`) |
| 7 | `cmake --build <wt>/build --target zene DevicePanelTest CommandFormTest ControlRegistryTest SampleEditorDocsTest TrackHeaderOwnedDialogTest CommandPaletteTest InstrumentSetupUiTest InspectorChannelRoutingTest -- -j4` | 0 | green build (`<L>/25-build-green.log`) |
| 8 | `cd <wt>/build/tests && ctest -R '^DevicePanelTest$' --output-on-failure` | 0 | **GREEN**: 1/1 passed (`<L>/26-test-green.log`) |
| 9 | `ZENE_GUI_PROOF_DIR=<wt>/tests/evidence/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19 ./DevicePanelTest theInsertTestSignalFormReadsWithoutImplementationDetail` | 0 | `Totals: 3 passed, 0 failed`; `window.screenshot` returned `ok=false` so the case used the form's own `grab()` fallback; the PNG was regenerated byte-identical (`sha256 53d2ab3d...c92b92`) (`<L>/27-test-green-case-and-shot.log`) |
| 10 | `cd <wt>/build/tests && ctest -R '^(DevicePanelTest\|CommandFormTest\|ControlRegistryTest\|SampleEditorDocsTest\|TrackHeaderOwnedDialogTest\|CommandPaletteTest\|ControlCommandsSnapshot\|InstrumentSetupUiTest\|InspectorChannelRoutingTest)$' --output-on-failure` | 0 | 9/9 passed (`<L>/28-test-family.log`) |
| 11 | `FEATURE_CHECK_LOG_DIR=<L>/feature-check-r3 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | 0 | 8 PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity (no new item), file-length (no new item); `RESULT: PASS` (`<L>/29-gates.log`) |
| 12 | `bash tests/evidence-gate.sh` | 0 | `15788 file(s) scanned, 0 refused`, 7 exemptions (unchanged); only the allowed `.png` is committed under `tests/evidence/gui-1202-...`; no log evidence committed (`<L>/31-evidence-gate.log`) |
| 13 | `bash tests/run-all-gates.sh --no-mutation` | **1** | **environment-guard failure, not a code failure**: gate 1 `build FAILED (exit 97) — bunny-guard: build a named target: cmake --build build --target <zene|SomeTest> (full builds are the parent's job)`; gate 11 standalone evidence part passes (`15788 scanned, 0 refused`) but its self-test 9 fails; gate 13 refuses `git config`/`git submodule add`; gate 14 cannot create its scratch worktree; gate 15 refuses `git config`/`git add -A`; gates 3, 4, 6, 7, 9, 10, 12 PASS; gates 2 and 5 SKIP by invocation (`<L>/30-all-gates.log`) |
| 14 | `sha256sum <wt>/tests/evidence/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19/insert-test-signal-form.png` | 0 | `53d2ab3d1fcf508d086078f185e7d33139f32296e5b094e0807c75fbccb92b92`; opened this session and checked it shows the new copy, `Insert Test Signal...`, `Undo`, `sample.edit_range`, and no `::` or document path |

## Evidence from the source branch (hashes only; logs not committed here)

- `gates.log` - sha256 `6e723ac13db5ba9e27a57189e5f8a55dcdd20b8b41b746c81dc23bf678ab7ff6`; summarized result:
  the 8-gate table (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`,
  `no-tautology`, `doc-figures` all exit 0; complexity and file-length "no new item in your files"),
  `RESULT: PASS`, `EXIT=0`.
- `red-failure.log` - sha256 `386da4df67b40a9c922e60c895d0b3351c94b9f3dc0dd366c5985c8883c81aab`; summarized result:
  the RED run's own output, `Totals: 2 passed, 1 failed, 0 skipped`, with
  `FAIL! : DevicePanelTest::theInsertTestSignalFormReadsWithoutImplementationDetail() ... the help carries '::'`
  quoting the old description with `Track::createClip` and `SampleClip::setSampleBuffer`.
- Screenshot kept in the ported tree:
  `tests/evidence/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19/insert-test-signal-form.png`,
  sha256 `53d2ab3d1fcf508d086078f185e7d33139f32296e5b094e0807c75fbccb92b92` (regenerated on this port branch,
  byte-identical to the source branch). Verified this session by opening the image: it shows the new copy,
  "Insert Test Signal...", "Undo", `sample.edit_range`, and no `::` or document path.

## Self-check (answers to submit_check's ASK items)

- **Regression test FAILS reverted and PASSES restored.** Rows 1-10 above: `git apply --check -R` EXIT=0,
  `git apply -R` EXIT=0, rebuild EXIT=0, `ctest -R '^DevicePanelTest$'` **EXIT=8** and the single case
  **EXIT=1** with the old description; `git apply` EXIT=0, rebuild EXIT=0, same ctest **EXIT=0**, same case
  **EXIT=0** (`Totals: 3 passed`).
- **Deterministic.** No clock, sleep, timer, thread or event-loop wait in the new case. The seam is the real
  `QAction` the shipped menu carries; `entry->trigger()` runs `CommandRun` synchronously, constructing and
  showing the `CommandForm` inside the call. The screenshot path is behind `ZENE_GUI_PROOF_DIR` and is not an
  assertion.
- **Fix is at the cause and complete.** The changed string is the single source for the form, palette and
  agent text; the snapshot entry was updated to match. Siblings - the `sample.*` commands: `sample.generate`
  fixed here; `sample.crop`, `sample.edit_range`, `sample.make_unique`, `sample.spectrogram`,
  `sample.split_stereo` carry no `::` and no `.md` in the snapshot; `sample.amplify`, `sample.normalize`,
  `sample.reverse`, `sample.fade` still carry `SampleClip::setSampleBuffer` and a `.md` path in
  `src/core/ControlCommandsSampleEdit.cpp`, the same class on a different entry point (a clip's Process menu)
  that the sweep did not report; left for its own row (see Other findings).
- **No collateral damage.** Only display/agent text changed: no project file, config key, save/load path,
  schema, argument, result, reversibility row, journal checkpoint or undo step changed. No limit or check was
  added. The snapshot surface is unchanged and the 9-test family including `ControlCommandsSnapshot` passes.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - verdict is FIXED and the RED run above
  reproduces the defect on this branch.
- **Realtime, undo and commands.** No audio-thread code touched; the string is read at registration and in a
  GUI form. Undo is unchanged (the existing `theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip` still
  verifies one `control.undo` removes the clip). No command was added, removed or renamed.
- **Registration and gates.** `src/core/ControlCommandsSample.cpp` is already in `tests/fork-sources.txt`;
  the snapshot JSON under `tools/` and files under `tests/` are allowed by the existing gates. No exemption
  was added to `tests/evidence-gate-exempt.txt`; no `.log` file is committed. `feature_check.py` passes all
  eight gates (row 11) and `tests/evidence-gate.sh` passes (row 12).

## Other findings

- `sample.amplify`, `sample.normalize`, `sample.reverse` and `sample.fade`
  (`src/core/ControlCommandsSampleEdit.cpp:161-172, 213-222, 287-295, 329-340`) still name
  `SampleClip::setSampleBuffer` and `docs/KNOWN-LIMITATIONS.md` on their own Process-menu forms; same class,
  different entry point, not fixed here.
- `src/core/ControlReversibilityTableSample.cpp:52` still says "Track::createClip - it never overwrites a
  source an existing clip plays ..." in `control.transactions`/undo history text; not on this form.
- `bash tests/run-all-gates.sh --no-mutation` was attempted again after the freshen merge (row 13, `<L>/30-all-gates.log`, EXIT=1): in this bunny lane Gate 1's full build is refused by the harness guard (`build FAILED (exit 97) — bunny-guard: build a named target: cmake --build build --target <zene|SomeTest>`), Gate 11's own evidence scan passes (`15788 file(s) scanned, 0 refused`, 7 unchanged exemptions) while its self-test 9 fails, and Gates 13, 14 and 15 use nested git setup (`git config`, `git add -A`, `git submodule add`, scratch worktree) that the lane guard refuses; those are environment limitations, not code failures. The required `feature_check.py` gates (8/8 PASS, row 11) and standalone `tests/evidence-gate.sh` (0 refused, row 12) pass.
