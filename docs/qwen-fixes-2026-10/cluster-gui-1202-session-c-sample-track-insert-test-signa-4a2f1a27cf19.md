FIXED

# Cluster gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19 - the Insert Test Signal form read like a note to the developer

Luna's GUI sweep (050/m0-train-60, heuristic T04, severity ugly, chunk-12): a sample track's
**More > Insert Test Signal...** opened its `sample.generate` form, and the explanatory text at the top of the
form carried `Track::createClip`, `SampleClip::setSampleBuffer` and a design-document path.

## Round 2 - the send-back was the proof's artifact paths, not the fix

Round 1 was returned by the submit check for one reason: the manifest's artifacts did not exist. Both were
written as *relative* paths (`shots/insert-test-signal-form.png`, `gates-1.log`) in a folder outside the
worktree, and the check resolves an artifact path against the worktree
(`<wt>/shots/insert-test-signal-form.png`, `<wt>/gates-1.log`: "does not exist"). The fix, the test and the
report were not disputed.

What changed in round 2:

1. The evidence now lives **inside the worktree**, under
   `tests/evidence/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19/`, so a worktree-relative
   path resolves for any reader: `insert-test-signal-form.png`, `gates.log` and `red-failure.log` (the RED
   run's own output). `tests/**` is the path class the no-upstream-regression gate admits unconditionally
   (`tests/no-upstream-regression-gate.sh:95`), and non-source extensions are outside every scope list, so the
   gates stay green (`tests/evidence/.../gates.log`, EXIT=0).
2. The whole proof was **re-run on this tree this session** (logs in
   `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19.r2/logs`):
   the committed product diff reverted -> RED (ctest exit 8, the case exit 1) -> restored -> GREEN
   (ctest exit 0, the case exit 0), family 9/9, gates 8/8, and the form photographed again. The screenshot is
   byte-identical to round 1's (`53d2ab3d…`), because the fix and the picture have not changed.
3. `git status` is clean and the three evidence files are committed with this report.

## Verdict: REAL (reproduced this session, on this branch)

- The form's about line is built at `src/gui/CommandForm.cpp:103` -
  `new QLabel(commandDescriptionInWords(m_call.id), this)` - and `commandDescriptionInWords`
  (`src/gui/CommandMetadata.cpp:383-386`) returns the **registered description** unless the id has an entry in
  `descriptionWordings()` (`src/gui/CommandMetadata.cpp:145-175`). `sample.generate` has none.
- That description was `src/core/ControlCommandsSample.cpp:199-211` at this branch's base, and it read:
  "… routed through the non-destructive clip model: **Track::createClip** makes the clip and
  **SampleClip::setSampleBuffer** hands it the source, so an existing clip's audio is never overwritten
  (decision **design/specs/DECISION-706-DESTRUCTION-MODEL.md**). One journal checkpoint … are
  sample.edit_range (**docs/KNOWN-LIMITATIONS.md**)."
- **RED, this session** (`<logs2>/test-1-red.log`, EXIT=8; the exact ctest line):
  `FAIL!  : DevicePanelTest::theInsertTestSignalFormReadsWithoutImplementationDetail() 'codeInFormHelp(about->text()).isEmpty()' returned FALSE. (the help carries '::': Generate a buffer (kind: tone, white noise, pink noise or silence) into a NEW audio clip on a sample track, routed through the non-destructive clip model: Track::createClip makes the clip and SampleClip::setSampleBuffer hands it the source, … (decision design/specs/DECISION-706-DESTRUCTION-MODEL.md) … sample.edit_range (docs/KNOWN-LIMITATIONS.md).)`
  The test drives the real menu entry (`ShellCommandMenus::populateTrack` -> the "Insert Test Signal..." `QAction`
  -> `trigger()`), so those words are what the form drew.

## Fix (committed with this report)

`src/core/ControlCommandsSample.cpp:199-215` - **the description itself**, in words a musician and an agent both
read, with every fact kept and no C++ scope, header or design-document path:

> Generate a buffer (kind: tone, white noise, pink noise or silence) into a NEW audio clip on a sample track,
> through the non-destructive clip model: a fresh clip is made and the generated audio becomes its source, so an
> existing clip's audio is never overwritten. One undo point is taken before the clip exists, so one Undo (or one
> control.undo from a script) removes the clip and the audio inside it together. length is in ticks and position is
> the clip's start; frequency (Hz) and amplitude (0..1) reach the tone and the noise kinds - silence ignores them.
> In the interface, a sample track's More menu - the track header's and the Inspector's - offers this as Insert
> Test Signal..., which opens this form with that track fixed and position 0, length 192 and kind tone as the
> starting values; confirming creates the clip. Agents reach the same command on the control socket, through MCP
> and from a script; the Sample Editor's range operations are sample.edit_range.

Why the description and not a fourth `descriptionWordings()` entry (the tool the sibling fixes gui-1129 and
gui-1201 used):

1. Luna's root cause names the description, and the description is shown on three surfaces at once - the form
   (`CommandForm.cpp:103`), the command palette's detail (`src/gui/CommandPalette.cpp:164`) and, as the agent
   text, `control.commands_list`, MCP and the offline snapshot. Repairing one string repairs all three.
2. Two existing, deliberate checks make `sample.generate` the repo's example of a description that **already**
   reads for a person: `tests/src/gui/CommandFormTest.cpp:1018-1021`
   (`QCOMPARE(aboutOf(&unchanged), sample->description)`) and `tests/src/gui/DevicePanelTest.cpp:923-931`
   (the form's help *is* the registered description, "the same text control.commands_list / MCP hand an agent").
   The wording-map route would have forced both assertions to be rewritten. Fixing the string keeps both true and
   weakens no existing check.
3. `descriptionWordings()` is documented (`src/gui/CommandMetadata.cpp:136-144`) as the home for the *script
   vocabulary* a person never types - an argument key, a dotted command id. C++ symbols and a design-document path
   are not vocabulary, they are notes to the developer; they stay in the file's own comment
   (`src/core/ControlCommandsSample.cpp:24-30`, unchanged) where a developer reads them.
4. Direct precedent in this same file: Q050-343 changed these `sample.*` description strings and regenerated the
   offline snapshot (`docs/qwen-fixes-2026-10/cluster-Q050-343.md:103-105`).

`tools/mcp-zene-control/zene_control/commands_snapshot.json` - the `sample.generate` entry's `description`, so the
copy an agent reads before any instance exists says what the binary says. `snapshot-1.log` (EXIT=0) is the
bridge's own generator against a live `build/zene` from this tree:
`wrote …/commands_snapshot.json: 940 commands, proto 1, version 0.4.0-alpha.10042+30e6778 … surface: 940 id(s)
across 78 group(s), ids_sha256 a6ac71a5655b08cae64aa8e97be19ff273d37395d27dab686e2f91d4f7dc8b4d` - the same
surface the committed file already carried, so no id, group or fingerprint moved. That live capture also carried
**13 entries other lanes changed and never regenerated** (`comp.select_group`, `control.history_jump`, and eleven
`vca.*` ids), so the committed file keeps its provenance and its other entries and takes only this one description
(`git diff --stat`: 1 line). See **Other findings**.

No schema, argument, result shape, reversibility row, journal checkpoint, undo step, save/load path, menu or
defaults value changed; the handler and `Track::createClip`/`SampleClip::setSampleBuffer` are untouched.

## Regression test

`tests/src/gui/DevicePanelTest.cpp:966-992`, `theInsertTestSignalFormReadsWithoutImplementationDetail` - in the
file that already drives this surface (`theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip`, `:904`) and with
the helpers beside it:

- `:172-190` `codeInFormHelp(help)` -> a problem string, "" when the help is clean: it carries no `::`, no `.md`,
  no `design/specs`, no `nullptr`, and it still says `Insert Test Signal...`, `Undo`, `sample.edit_range` and
  `sample track` (the route, the one-undo promise and the range editor are what makes it help).
- `:971-992` the case: builds a sample track, `ShellCommandMenus::populateTrack(&menu, sample)`, takes the real
  `Insert Test Signal...` `QAction`, `entry->trigger()`, finds the visible `CommandForm`, reads
  `commandFormAbout`, `QCOMPARE`s it to the registered description (the contract
  `DevicePanelTest.cpp:923-931` already asserts) and then `QVERIFY2(codeInFormHelp(...).isEmpty())`.
- `:192-203` `captureFormProof` - the product's own `window.screenshot` (and, where the offscreen platform has no
  active window, the form's own `grab()`), only when `ZENE_GUI_PROOF_DIR` names a folder. Evidence, never an
  assertion.

### Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| Normal path - the form the menu opens | `theInsertTestSignalFormReadsWithoutImplementationDetail`: real menu entry -> real `CommandForm`, help in words, route/undo/range editor said, and the help is still the registered description |
| Normal path - the same wording on the other two surfaces | `CommandFormTest::theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText` (`:997`, the form == description contract, unchanged) and `CommandPaletteTest` (`commandDescriptionInWords`, `src/gui/CommandPalette.cpp:164`) - both in the family run |
| The agent text keeps every fact | `ControlRegistryTest::sampleGenerateHelpNamesItsTrackMenuRoute` (`:156`) requires "Insert Test Signal...", "More", "sample track", "control socket", "MCP"; `SampleEditorDocsTest::everyWholeSourceDescriptionNamesItsRealGuiEntryPoint` (`:217`) requires "Insert Test Signal..." and "sample.edit_range"; `ControlCommandsSnapshot` requires the route words in the committed snapshot |
| Failure path | untouched: the form's refusal path (`CommandForm::accept`) is not used by this case and `theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip` still proves one undo removes the clip; the description is display text only |
| Exhaustion | not applicable: no count, bound, allocation or resource. The verb's own 512 MiB generation cap (`ControlCommandsSample.cpp:79`) and the song-length checks are untouched |
| Reconfiguration | not applicable: registration-time text; no config, project or saved data is read or written, no theme, no environment |
| Audio-thread constraints | none: no render, process, play or mixer code touched; the changed string is read when a form is shown, on the GUI thread, and at registration |
| Supported-platform build | Qt 5.15/6 and MSVC neutral: one `QStringLiteral` (concatenated literals, ASCII only), one `QStringList`, one `QDir`, `qgetenv`/`QString::fromLocal8Bit`; no Qt-6-only API, no `windows.h` name, no `std::filesystem` |

## Commands and exit codes (round 1, then round 2 re-proved on this tree)

`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19.r1/logs`.
`<wt>` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19`.
Nothing below was piped; each command wrote its own `EXIT=` line into its log.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build <wt>/build --target DevicePanelTest -- -j4` (test written, no product change) | 0 | `build-1-red.log` |
| 2 | `cd <wt>/build/tests && ctest -R '^DevicePanelTest$' --output-on-failure` (**RED**, no product change) | **8** | `test-1-red.log` |
| 3 | `cmake --build <wt>/build --target zene DevicePanelTest CommandFormTest ControlRegistryTest SampleEditorDocsTest TrackHeaderOwnedDialogTest CommandPaletteTest -- -j4` (with the fix) | 0 | `build-2-green.log` |
| 4 | `cd <wt>/build/tests && ctest -R '^(DevicePanelTest\|CommandFormTest\|ControlRegistryTest\|SampleEditorDocsTest\|TrackHeaderOwnedDialogTest\|CommandPaletteTest\|ControlCommandsSnapshot)$' --output-on-failure` | 0 (7/7) | `test-2-green-family.log` |
| 5 | `python3 <logs>/regen_snapshot.py <wt>` (the bridge's generator against a live `build/zene`) | 0 (940 ids / 78 groups, `ids_sha256 a6ac71a5…`) | `snapshot-1.log` |
| 6 | `git diff -- src/core/ControlCommandsSample.cpp tools/mcp-zene-control/zene_control/commands_snapshot.json > <logs>/fix.patch` | 0 | `4b2-1-patch.log` |
| 7 | `git apply -R <logs>/fix.patch` | 0 | `4b2-2-revert.log` |
| 8 | `cmake --build <wt>/build --target zene DevicePanelTest -- -j4` (reverted) | 0 | `build-6-reverted-final.log` |
| 9 | `cd <wt>/build/tests && ctest -R '^DevicePanelTest$' --output-on-failure` (**RED again**) | **8** | `test-10-red-final.log` |
| 10 | `cd <wt>/build/tests && ./DevicePanelTest theInsertTestSignalFormReadsWithoutImplementationDetail` (**RED again**) | **1** | `test-11-red-case-final.log` |
| 11 | `git apply <logs>/fix.patch` | 0 | `4b2-3-restore.log` |
| 12 | `cmake --build <wt>/build --target zene DevicePanelTest -- -j4` (restored) | 0 | `build-7-restored-final.log` |
| 13 | `cd <wt>/build/tests && ctest -R '^DevicePanelTest$' --output-on-failure` (**GREEN again**) | 0 | `test-12-green-final.log` |
| 14 | `cd <wt>/build/tests && ./DevicePanelTest theInsertTestSignalFormReadsWithoutImplementationDetail` (**GREEN again**) | 0 (`Totals: 3 passed`) | `test-13-green-case-final.log` |
| 15 | `cmake --build <wt>/build --target InstrumentSetupUiTest InspectorChannelRoutingTest -- -j4` | 0 | `build-5-family.log` |
| 16 | `cd <wt>/build/tests && ctest -R '^(DevicePanelTest\|CommandFormTest\|ControlRegistryTest\|SampleEditorDocsTest\|TrackHeaderOwnedDialogTest\|CommandPaletteTest\|ControlCommandsSnapshot\|InstrumentSetupUiTest\|InspectorChannelRoutingTest)$' --output-on-failure` | 0 (9/9) | `test-9-family3.log` |
| 17 | `cd <wt>/build/tests && ZENE_GUI_PROOF_DIR=<logs>/shots ./DevicePanelTest theInsertTestSignalFormReadsWithoutImplementationDetail` | 0 | `test-7-proof-shot.log` |
| 18 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | 0 (8 PASS) | `gates-1.log` |
| 19 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19` | see `submit-1.log` | `submit-1.log` |

Steps 6-14 are the negative control on the **final** tree: the same ctest command on the same binaries with and
without the product diff, so the only variable is the fix; steps 8 and 12 are their builds (EXIT=0 each), so the
red is a test failure and not a build failure. Steps 1-2 are the same RED before the fix existed at all.

### Round 2, re-proved on this tree this session

`<logs2>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19.r2/logs`.
The driver is `<logs2>/run-r2.sh`; each step wrote its own `EXIT=` line, and nothing was piped.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `git diff HEAD~1 HEAD -- src/core/ControlCommandsSample.cpp tools/mcp-zene-control/zene_control/commands_snapshot.json > <logs2>/fix.patch` (the committed product diff; `git diff` alone is empty now) | 0 (`fix.patch`, 53 lines) | `1-patch.log` |
| 2 | `git apply -R <logs2>/fix.patch` | 0 | `2-revert.log` |
| 3 | `cmake --build <wt>/build --target zene DevicePanelTest -- -j4` | 0 | `build-1-reverted.log` |
| 4 | `cd <wt>/build/tests && ctest -R '^DevicePanelTest$' --output-on-failure` (**RED**) | **8** (`0% tests passed, 1 tests failed out of 1`) | `test-1-red.log` |
| 5 | `cd <wt>/build/tests && ./DevicePanelTest theInsertTestSignalFormReadsWithoutImplementationDetail` (**RED**) | **1** (`FAIL! … the help carries '::'`) | `test-2-red-case.log` (copied to `tests/evidence/.../red-failure.log`) |
| 6 | `git apply <logs2>/fix.patch` | 0 | `3-restore.log` |
| 7 | `cmake --build <wt>/build --target zene DevicePanelTest -- -j4` | 0 | `build-2-restored.log` |
| 8 | `cd <wt>/build/tests && ctest -R '^DevicePanelTest$' --output-on-failure` (**GREEN**) | 0 (`100% tests passed out of 1`) | `test-3-green.log` |
| 9 | `cd <wt>/build/tests && ZENE_GUI_PROOF_DIR=<logs2>/shots ./DevicePanelTest theInsertTestSignalFormReadsWithoutImplementationDetail` | 0 (`Totals: 3 passed`) | `test-4-green-case-and-shot.log` |
| 10 | `cd <wt>/build/tests && ctest -R '^(DevicePanelTest\|CommandFormTest\|ControlRegistryTest\|SampleEditorDocsTest\|TrackHeaderOwnedDialogTest\|CommandPaletteTest\|ControlCommandsSnapshot\|InstrumentSetupUiTest\|InspectorChannelRoutingTest)$' --output-on-failure` | 0 (9/9) | `test-5-family.log` |
| 11 | `FEATURE_CHECK_LOG_DIR=<logs2>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | 0 (8 PASS) | `gates-1.log` (copied to `tests/evidence/.../gates.log`) |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19` | see `submit-1.log` | `submit-1.log` |

Gates (`gates-1.log`): `fork-sources 0`, `all-sources-reproduce 0`, `no-upstream-regression 0`,
`check-namespace 0`, `no-tautology 0`, `doc-figures 0`, `complexity no new item in your files`,
`file-length no new item in your files`, `RESULT: PASS`.

## GUI evidence for the changed entry point

No change under `src/gui`: the product change is the description in `src/core`, which the form renders. The form
is opened by a person's menu click only (no socket command opens another command's form, and adding one for a bug
fix is forbidden), so the picture comes from the test that drives the real `QAction`, with the product's own
`window.screenshot` first and the form's `grab()` where the offscreen platform reports no active window
(`test-7-proof-shot.log`, EXIT=0: `window.screenshot of the form: false`, `the form's own grab instead: …`):

- `tests/evidence/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19/insert-test-signal-form.png`,
  sha256 `53d2ab3d1fcf508d086078f185e7d33139f32296e5b094e0807c75fbccb92b92` - the form one `trigger()` on the
  real **Insert Test Signal...** entry leaves on screen: the new copy, "Insert Test Signal...", "Undo",
  `sample.edit_range`, and no `::` and no path anywhere in it.
- `tests/evidence/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19/gates.log`, sha256
  - the eight-gate table (RESULT: PASS) of the run on this final tree, the evidence files included.  The r2 folder also holds `gates-2.log`, that same run.
- `tests/evidence/gui-1202-session-c-sample-track-insert-test-signa-4a2f1a27cf19/red-failure.log`, sha256
  `386da4df67b40a9c922e60c895d0b3351c94b9f3dc0dd366c5985c8883c81aab` - the RED run's own output, with the
  old description in the failure text.

## Self-check (answers to submit_check's ASK items)

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Steps 6-14:
  `git apply -R <logs>/fix.patch` EXIT=0, rebuild EXIT=0 (`build-6-reverted-final.log`),
  `ctest -R '^DevicePanelTest$'` **EXIT=8** (`test-10-red-final.log`: `0% tests passed, 1 tests failed out of 1`)
  and the single case **EXIT=1** (`test-11-red-case-final.log`: `FAIL! … the help carries '::': … Track::createClip
  … SampleClip::setSampleBuffer …`). Restored: `git apply <logs>/fix.patch` EXIT=0, rebuild EXIT=0
  (`build-7-restored-final.log`), same ctest **EXIT=0** (`100% tests passed out of 1`), same case **EXIT=0**
  (`Totals: 3 passed, 0 failed`). Step 2 is the same RED before the fix existed, and the round-2 table
  (`1-patch.log` EXIT=0, `2-revert.log` EXIT=0, `build-1-reverted.log` EXIT=0, `test-1-red.log` **EXIT=8**,
  `test-2-red-case.log` **EXIT=1**, `3-restore.log` EXIT=0, `build-2-restored.log` EXIT=0, `test-3-green.log`
  EXIT=0, `test-4-green-case-and-shot.log` EXIT=0) re-ran the whole cycle on the committed tree this session.
- **The test is deterministic.** No clock, sleep, timer, thread or event-loop wait: the only inputs are literals
  and the menu builder's own defaults, and the seam is the `QAction` the shipped menu carries -
  `entry->trigger()` runs `CommandRun` synchronously, which constructs and `show()`s the `CommandForm` inside the
  call, and the form is read straight after. The picture is behind `ZENE_GUI_PROOF_DIR` and is not an assertion.
  (The file's other cases use `QTimer` for their modal dialogs; this case does not use one.)
- **The fix is at the cause and complete.** The cause is the string a person and an agent both read. Every path
  into it was checked: the form (`src/gui/CommandForm.cpp:103`), the command palette's detail
  (`src/gui/CommandPalette.cpp:164`), and the agent surfaces (`commandDescription`, `src/gui/CommandMetadata.cpp:377`,
  read by `control.commands_list`, MCP and the offline snapshot, which was regenerated in step 5). The menu entry
  (`src/gui/shell/ShellCommandMenus.cpp:297-298`) still offers the same id with position 0, length 192 and kind
  tone; the header's and the Inspector's menus go through the same `populateTrack`. Siblings - the ten `sample.*`
  ids: `sample.generate` is the one reported and fixed; `sample.crop`, `sample.edit_range`, `sample.make_unique`,
  `sample.spectrogram` and `sample.split_stereo` carry no `::` and no `.md` (checked in the committed snapshot this
  session), so they are consistent as they are; `sample.amplify`, `sample.normalize`, `sample.reverse` and
  `sample.fade` still carry `SampleClip::setSampleBuffer` and a `.md` path in their own descriptions
  (`src/core/ControlCommandsSampleEdit.cpp:161-172, 213-222, 287-295, 329-340`) - the same class on a **different
  entry point** (a sample clip's Process menu), which the sweep did not report and which this fix therefore leaves
  for its own row; see **Other findings**.
- **No collateral damage.** Nothing but displayed and agent-read text changed: no project file, config key, save or
  load path, schema, argument, result, reversibility row, journal checkpoint or undo step. No limit or check was
  added, so no other caller can be rejected by this. The surface the snapshot test compares is byte-identical
  (`ids_sha256 a6ac71a5655b08cae64aa8e97be19ff273d37395d27dab686e2f91d4f7dc8b4d`, 940 ids / 78 groups), and
  `ControlCommandsSnapshot`, `ControlRegistryTest`, `SampleEditorDocsTest`, `CommandFormTest`,
  `TrackHeaderOwnedDialogTest`, `CommandPaletteTest`, `InstrumentSetupUiTest` and `InspectorChannelRoutingTest` all
  pass (steps 4 and 16). The old descriptions' route words are still there, which is what those checks pin.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED and step 2 is the
  reproduction on this branch.
- **Realtime, undo and commands.** Nothing new on the audio thread: no render, process, play, mixer or handle code
  is touched, and the changed string is read when a form is shown on the GUI thread and once at registration. Undo
  is unchanged - the description only *says* the one step the handler already takes, and
  `theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip` still proves one `control.undo` removes the clip. No
  control command was added, removed or renamed; the canary's fingerprinted surface is unchanged.
- **Registration and gates.** `src/core/ControlCommandsSample.cpp` is a fork-new product source and was
  already named in `tests/fork-sources.txt:1948`, so no manifest line was added or moved. The snapshot is JSON
  under `tools/`, and that gate keeps non-code files out of every scope by extension
  (`tests/fork-sources-gate.sh:32-34`: "Non-code files under tools/ (*.md, *.sample, .gitignore, transcripts)
  stay outside every scope by extension"), so it needs no entry either. `feature_check.py` passes all eight
  gates, `fork-sources` included (step 18, EXIT=0).

## Other findings

- **The four whole-source bakers still speak implementation detail on their own forms.** `sample.amplify`
  (`src/core/ControlCommandsSampleEdit.cpp:161-172`), `sample.normalize` (`:213-222`), `sample.reverse`
  (`:287-295`) and `sample.fade` (`:329-340`) name `SampleClip::setSampleBuffer` and `docs/KNOWN-LIMITATIONS.md`,
  and those forms open from a sample clip's **Process** menu. Same class as this row, different entry point: not
  fixed here so that the row that reports it keeps its own diff (and so this lane does not collide with the lane
  that owns that file).
- **The reversibility text does the same.** `src/core/ControlReversibilityTableSample.cpp:52` says
  "Track::createClip - it never overwrites a source an existing clip plays …"; that text is shown in
  `control.transactions` / the undo history, not on this form.
- **The form still prints `COMMAND ID: sample.generate` at the foot** (visible in the picture). That is the
  documented default of a menu-offered form (`include/CommandForm.h`), and gui-1129/gui-1201 turned it off only
  for the entries they reported. The sweep's row names the explanatory text, so this was left as it is.
- **The committed offline snapshot carries 13 entries other lanes changed and never regenerated.**
  `comp.select_group`, `control.history_jump` and eleven `vca.*` ids differ between the committed file and a live
  capture of this build (step 5's diff). Regenerating the whole file would have swept their text into this bug fix;
  only `sample.generate`, the entry this row is about, was updated, and the rest is left to the lanes that own them
  (the merge train can regenerate the file in one go).
