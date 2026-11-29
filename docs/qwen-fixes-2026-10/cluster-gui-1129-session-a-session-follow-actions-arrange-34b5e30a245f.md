FIXED

# cluster gui-1129-session-a-session-follow-actions-arrange-34b5e30a245f

**Round 2.** Round 1 closed this as FALSE-POSITIVE on the ground that the form must show the registry
description verbatim. That reading was too broad, and the reviewer's objection is right: the *shared
description* and the *id at the foot* are intended (`include/CommandForm.h:70-73`, `tests/src/gui/DevicePanelTest.cpp:674`,
`tests/src/gui/CommandFormTest.cpp:672`), but nothing requires the form to repeat the script's argument keys
and command ids in the words a musician reads. The scene, cell and grid forms now say those instructions in
the launcher's own words; the registry keeps the agent documentation unchanged, and the id stays at the foot.

## The defect, as reproduced

`CommandForm::addHeader` put the registry description straight into the about label
(`src/gui/CommandForm.cpp:101`), and three session descriptions are written for a script:

| form | reached from | description |
| --- | --- | --- |
| `session.set_scene` | launcher scene menu, `Edit Scene...` (`src/gui/SessionGridMenus.cpp:237`) | `src/core/ControlCommandsSession.cpp:426-431`: "`tempo_override` / `timesig_override` … `color` … `follow_actions` replaces the scene's own Follow Action chain ([] clears it); session.scene_follow_set arms it. Reversible through the ProjectJournal (action checkpoint)." |
| `session.set_slot` | cell menu, `Edit Cell...` (`src/gui/SessionGridMenus.cpp:184`) | `src/core/ControlCommandsSession.cpp:482-486`: "… `follow_actions`, the cell's persisted Follow Action chain ([] clears it; session.follow_set arms it) … (action checkpoint on the <session> block)." |
| `session.set_grid` | launcher menu, `Grid Size...` (`src/gui/SessionGridMenus.cpp:309`) | `src/core/ControlCommandsSession.cpp:321-323`: "… Reversible through the ProjectJournal (action checkpoint on the <session> block)." |

The new test fails on exactly those strings before the fix (see the RED run below), which is the T04 hit the
sweep reported.

## The fix

- `include/CommandMetadata.h` — declares `commandDescriptionInWords(id)`: "the registry's own words, except
  for the commands whose description is written in the script's terms … which are said with the names the
  launcher's menus carry. `control.commands_list`, MCP and the help centre keep the registry text."
- `src/gui/CommandMetadata.cpp` — a `descriptionWordings()` table beside the module's existing `nameOverrides()`
  ("the few ids the rules above would name badly"), and `commandDescriptionInWords()`, which returns the
  table's reading or falls back to `commandDescription(id)`.
- `src/gui/CommandForm.cpp:100-103` — the about line uses `commandDescriptionInWords`, so every form gets it.
- `src/gui/CommandPalette.cpp:163` — the palette's detail line (the other surface that shows this text) reads
  the same way.
- `tests/src/gui/CommandFormTest.cpp` — the regression, driving the real menu actions.
- `tests/upstream-modifications.txt` — the inherited test file's entry, with the reason.

The three readings, in full:

- **Edit Scene**: "Name a scene and give it its own tempo, time signature and colour, and its Follow Action
  chain. A field you fill in is written, and a tempo or time signature you give applies to that scene; a field
  you leave alone keeps what it had. Switch the tempo override or the metre override off to keep the stored
  value for later without applying it, and leave the colour blank to clear it. The Follow Actions you give
  replace the scene's own chain, and giving none clears it; Follow Action Chain... in the scene's menu sets
  them, and a chain moves the whole row together when it fires. Undo reverses this in one step."
- **Edit Cell**: "Define one grid cell: a MIDI clip and the pattern it plays, an audio clip and its file, or an
  empty cell; plus how it launches, how it is quantised, how it plays back, and its Follow Action chain. Only
  the fields you fill in are written: a cell that is playing takes its new content at once, and one you empty
  stops. Follow Action Chain... in the cell's menu sets that cell's chain, and Follow Actions there switches it
  on or off. Undo reverses this in one step."
- **Grid Size**: "Resize the Session View grid: a column per song track and a row per scene. Cells keep their
  content and their place, new cells are empty, and a cell that is playing when the grid no longer holds it
  stops. Undo reverses the resize in one step."

Every name in them is one the interface already shows: `Edit Scene...`, `Tempo Override Off`, `Metre Override
Off`, `Follow Action Chain...`, `Edit Cell...`, `Follow Actions`, `Grid Size...` (`src/gui/SessionGridMenus.cpp:173,184,237,259,261,263,309`).
No snake_case key, no dotted id, no backtick, no `<session>` block name is left in the three forms.

**Not changed, on purpose:** the registry descriptions (`src/core/ControlCommandsSession.cpp`), so
`control.commands_list`, the MCP tool text and `tools/mcp-zene-control/zene_control/commands_snapshot.json`
keep the argument keys and the route the agent surface needs — and the snapshot canary does not move. The
"Command ID: …" footer is untouched (theme 4).

## Test matrix

| path | what the regression does |
| --- | --- |
| normal | builds the launcher's scene menu, triggers `Edit Scene...`, finds the form it opened, and reads the `commandFormAbout` label: no `follow_actions`, no `session.scene_follow_set`, no backtick, `Follow Action` present, id footer present |
| sibling entry | same for `Grid Size...` (`session.set_grid`: no `ProjectJournal`, no `<session>`) and the cell form (`session.set_slot`) |
| fallback | `sample.generate`, whose description already reads for a person, still shows the registry text verbatim — the equality `DevicePanelTest` asserts |
| failure / exhaustion / reconfiguration | not applicable: the change is the wording of a label; it holds no state, allocates nothing per period, opens no file |
| audio thread | none of `CommandMetadata`, `CommandForm`, `CommandPalette` runs on the audio thread; no render, play-handle or mixer code is touched |
| platforms | `QHash`, `QString`, `QT_TRANSLATE_NOOP`; no Qt-6-only API, so the Qt 5.15 / MSVC jobs see the same code |

## Commands and exit codes (copied from the logs)

| step | command | log | EXIT |
| --- | --- | --- | --- |
| RED build (first look) | `cmake --build build --target CommandFormTest -j4` | `build-red-1.log` | 2 — the test called `populateScene` unqualified; `SessionGridMenus::populateScene` fixed that (my error, not the product's) |
| RED build | `cmake --build build --target CommandFormTest -j4` | `build-red-2.log` | 0 |
| **RED run** | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure` | `test-red-1.log` | **8** — `theSceneFormSaysItsFollowActionsInWords` FAILs on `follow_actions` (CommandFormTest.cpp:821); `theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText` FAILs on `ProjectJournal` (:839) |
| GREEN build | `cmake --build build --target CommandFormTest CommandPaletteTest DevicePanelTest zene -j4` | `build-green-1.log` | 0 |
| GREEN run | `cd build/tests && ctest -R '^(CommandFormTest\|CommandPaletteTest\|DevicePanelTest\|ControlRegistryTest)$' --output-on-failure` | `test-green-1.log` | **0** (4/4: ControlRegistryTest, DevicePanelTest, CommandPaletteTest, CommandFormTest) |
| 4b patch | `git diff -- include/CommandMetadata.h src/gui/CommandMetadata.cpp src/gui/CommandForm.cpp src/gui/CommandPalette.cpp > logs/fix.patch` | `fix.patch` (98 lines) | 0 |
| 4b reverse | `git apply -R logs/fix.patch` | — | 0 |
| 4b build, reverted | `cmake --build build --target CommandFormTest -j4` | `build-4b-reverted.log` | 0 |
| **4b run, reverted** | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure` | `test-4b-reverted.log` | **8** — the same two FAILs (CommandFormTest.cpp:821, :839) |
| 4b restore | `git apply logs/fix.patch` | — | 0 |
| 4b build, restored | `cmake --build build --target CommandFormTest CommandPaletteTest DevicePanelTest zene -j4` | `build-4b-restored.log` | 0 |
| **4b run, restored** | `cd build/tests && ctest -R '^(CommandFormTest\|CommandPaletteTest\|DevicePanelTest\|ControlRegistryTest)$' --output-on-failure` | `test-4b-restored.log` | **0** (4/4) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 — `RESULT: PASS`, 8/8 (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length), 7 changed files |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-a-session-follow-actions-arrange-34b5e30a245f` | `submit-check-1.log` | 0 — `RESULT: PASS - submit`, five PASS lines, no FAIL; its five ASK items are answered in Self-check below |

The test is deterministic: it builds a `QMenu` with the product's own populate function, triggers the `QAction`
the way a click does, and reads label text. No sleeps, no timers, no wall clock, no ordering assumptions — the
"new form" is found as the command form that was not on screen before the action ran.

## GUI harness and screenshot: not available on this box

The manifest asks for a screenshot of the driven interaction for a `src/gui` change. I could not take one, and
I will not claim one:

- The control socket has no verb that opens a context-menu command form. `window.*` carries
  `window.command_palette` (opens the palette, nothing selects an entry), `window.tool_menu`, `window.ask`,
  `window.screenshot` — no click, no menu-item trigger. The forms this finding is about are opened only by
  `QMenu` actions in the launcher (`src/gui/SessionGridMenus.cpp:237,309`).
- The private-screen harness the sweep uses (`…/ux-sweep/gui.py`) could not start the app here:
  `gui.py start build/zene --size 1600x1000` ends in
  `control_socket_harness.Blocked: the instance exited (code -6) before its control socket was usable`.
- Its X server is what fails on this machine; starting it directly segfaults:
  `Fatal server error: (EE) Caught signal 11 (Segmentation fault). Server aborting` (`logs/xvnc-3.log`).

So the driven interaction is proved by the test that triggers the real launcher actions, whose log is above;
the rendered label text is read off the widget the interface shows. No screenshot or recording was captured.

## Other findings (not fixed here)

1. **The same wording elsewhere.** `session.scene_follow_set`, `session.follow_set`, `session.set_playlist` and
   `session.arrangement_record_*` still carry `follow_actions` / `session.…` ids in their descriptions; their
   forms are reachable only through the palette. A `plainDescription` field on `ControlCommand` would let every
   command carry both readings, but that is a design change (and it would move the
   `ControlCommandsSnapshot` canary), so it is recorded, not done.
2. **Literal backticks** in other descriptions still reach the label (`…` renders as a backtick), because the
   registry text is Markdown-flavoured. 105 of 939 descriptions have them.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R logs/fix.patch` EXIT 0, `cmake --build … --target CommandFormTest` EXIT 0,
  `ctest -R '^CommandFormTest$'` **EXIT 8** (`test-4b-reverted.log`: FAIL at CommandFormTest.cpp:821 on
  `follow_actions`, FAIL at :839 on `ProjectJournal`). Restored: `git apply logs/fix.patch` EXIT 0, build EXIT 0,
  `ctest -R '^(CommandFormTest|CommandPaletteTest|DevicePanelTest|ControlRegistryTest)$'` **EXIT 0**, 4/4
  (`test-4b-restored.log`).
- **The test is deterministic.** No wall-clock timing, sleeps or races: it populates the real menu
  (`SessionGridMenus::populateScene/populateGrid`), triggers the `QAction` (`src/gui/CommandRun.cpp:143-145`
  runs `runCommand`, which `show()`s the form non-modally, `:130-134`), takes the form that was not on screen
  before, and compares label text. The only state it injects is the scene's own `name` in the menu input.
- **The fix is at the cause and complete.** The cause was the about line being the raw registry text
  (`src/gui/CommandForm.cpp:101`); it now goes through `commandDescriptionInWords`
  (`src/gui/CommandMetadata.cpp`), which every form shares, and the palette's detail line
  (`src/gui/CommandPalette.cpp:163`) — the only two surfaces that show this text — read the same. The
  siblings are consistent: the cell form (`session.set_slot`) and the grid form (`session.set_grid`) got the
  same treatment, and a command with no override still shows the registry text (asserted against
  `sample.generate`, and `DevicePanelTest`'s exact-equality assertion still passes). The registry strings and
  `commands_snapshot.json` are untouched, so the agent surface and the canary do not move.
- **No collateral damage.** No save, load, schema, wire or undo code is touched; the desk of strings a project
  stores is unchanged, so old projects load and render exactly as before. `DevicePanelTest` (about == registry
  description for `sample.generate`), `CommandPaletteTest` and `ControlRegistryTest` all still pass in the same
  run. Nothing was added to the audio path; no control command was added.
- **Verdict evidence (REAL, not a false positive).** The sweep's observation is the description text at
  `src/core/ControlCommandsSession.cpp:426-431` shown by `src/gui/CommandForm.cpp:101` when
  `src/gui/SessionGridMenus.cpp:237` opens the scene form; the reviewer established that the *footer* and the
  *shared description* are intended but the wording is not, and the regression now holds the wording in words
  while those two stay as they were (`tests/src/gui/CommandFormTest.cpp:800-846`).
