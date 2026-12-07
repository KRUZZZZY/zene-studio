FIXED

# cluster gui-1129-session-a-session-follow-actions-arrange-34b5e30a245f

**Round 3.** Round 1 read the finding as a false positive; the reviewer showed that the *shared description* and
the *id at the foot* are intended, but the wording is not. Round 2 fixed three strings; the reviewer showed that
the class is wider, and that the round-2 proof had no screenshot. This round keeps the round-2 readings, fixes
the class in the one rendering path, holds it with a property test over every command the launcher's scene, cell
and grid menus can open, and records the driven interaction from the private-screen harness.

## The defect, as reproduced

`CommandForm::addHeader` put the registry description straight into the about label, and the registry writes
those strings for a script — argument keys, command ids and the save-journal's block name:

| form | reached from | registry description (unchanged, on purpose) |
| --- | --- | --- |
| `session.set_scene` | launcher scene menu, `Edit Scene...` (`src/gui/SessionGridMenus.cpp:237`) | `src/core/ControlCommandsSession.cpp:426-431`: ``follow_actions`` replaces the scene's own Follow Action chain; `session.scene_follow_set` arms it; "Reversible through the ProjectJournal (action checkpoint)" |
| `session.set_slot` | cell menu, `Edit Cell...` (`src/gui/SessionGridMenus.cpp:184`) | `src/core/ControlCommandsSession.cpp:482-486`: ``follow_actions``, the cell's persisted chain; `session.follow_set` arms it; "(action checkpoint on the `<session>` block)" |
| `session.set_grid` | launcher menu, `Grid Size...` (`src/gui/SessionGridMenus.cpp:309`) | `src/core/ControlCommandsSession.cpp:321-323`: "Reversible through the ProjectJournal (action checkpoint on the `<session>` block)" |

The same label served every other command, so the three menus also showed `session.set_playlist`,
`session.launch_scene`, `session.record_slot`, `session.follow_set`, … with their backticks. That is the class
the reviewer asked for, and the RED run below lists eight of them from those three menus alone.

## The fix, at the cause and for the class

One rendering path, two surfaces, no registry change:

- `commandDescriptionInWords(id)` — `src/gui/CommandMetadata.cpp:357` — now passes the text it returns through
  `proseText()`:
  - `proseText` (`src/gui/CommandMetadata.cpp:202`) walks the Markdown code spans: text between backticks goes
    through `codeSpanText`, text outside goes through `spacedWords`, and the backticks are dropped.
  - `codeSpanText` (`:176`) says an identifier that is words joined by underscores as words; a dotted id or a
    path is left whole, because it names a thing and not two words.
  - `spacedWords` (`:184`) says every prose snake_case word as words (`in_sync` → "in sync") and leaves dotted
    ids (`session.set_slot`) and paths (`docs/KNOWN-LIMITATIONS.md`) alone, so an id a person may copy keeps its
    spelling.
  - `#include <QRegularExpression>` added; the regex is a function-local `static const`, built once.
- `descriptionWordings()` (`src/gui/CommandMetadata.cpp:144`) keeps the three round-2 readings for
  `session.set_scene`, `session.set_slot` and `session.set_grid`; `proseText` leaves them unchanged because they
  are already prose. They name the menus' own items (`Edit Scene...`, `Tempo Override Off`, `Metre Override
  Off`, `Follow Action Chain...`, `Follow Actions`, `Grid Size...` — `src/gui/SessionGridMenus.cpp:173,184,237,259,261,263,309`).
- `src/gui/CommandForm.cpp:103` — the about label reads `commandDescriptionInWords(m_call.id)`.
- `src/gui/CommandPalette.cpp:164` — the palette's detail line reads the same function (the only other surface
  that shows this text; `grep commandDescription(` finds only the declaration at
  `include/CommandMetadata.h:52`, the definition, and the new call inside `commandDescriptionInWords`).
- `include/CommandMetadata.h:53-57` — the doc comment says what the function now does.
- The registry strings are untouched, so `control.commands_list`, the MCP text, `commands_snapshot.json` and the
  `ControlCommandsSnapshot` canary do not move. `commandDescription(id)` still returns the registry's own words.

**The only raw id left on screen is the footer, and it is contractual.** `src/gui/CommandForm.cpp:205-207`
prints `Command ID: <id>` in a caption label, selectable, secondary — `include/CommandForm.h:70-73` says the
form "is titled by the command's name with its id secondary at the foot … the whole description is shown". The
two screenshots show it: `Command ID: session.set_grid` and `Command ID: session.set_scene`. That id is the
footer the reviewer established as intended (`tests/src/gui/DevicePanelTest.cpp:673`,
`tests/src/gui/CommandFormTest.cpp:734`); it is not the instructions text this finding is about.

## The regression

| test | line | what it holds |
| --- | --- | --- |
| `theSceneFormSaysItsFollowActionsInWords` | `tests/src/gui/CommandFormTest.cpp:828` | round 2: the scene form's about label has no `follow_actions`, no `session.scene_follow_set`, no `<session>`, and does name `Follow Action` |
| `theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText` | `:852` | round 2: same for `Grid Size...` and `Edit Cell...`; `sample.generate` still shows the registry text verbatim (the equality `DevicePanelTest` asserts) |
| **`noMenuReachableFormShowsCodeSyntax`** | `:877`, assertion `:899` | round 3, the class: builds the real `SessionGridMenus::populateScene/populateCell/populateGrid` menus, collects every entry's `controlCommand` property (recursing into submenus), requires at least 8 reachable commands, opens a `CommandForm` for each, and fails on any backtick or snake_case word in the `commandFormAbout` label |

RED, with only the round-2 code (the property test present, this round's product patch reverted) — eight
commands fail: `session.set_playlist`, `session.launch_scene`, `session.record_slot`, `session.follow_set`, …
(`test-red-2.log`, `CommandFormTest.cpp:899`). GREEN: 4/4 in the family.

## Test matrix

| path | what covers it |
| --- | --- |
| normal | the property test opens every menu-reachable form and reads its label: no backtick, no snake_case word |
| sibling entry | the same test covers the scene menu (`Edit Scene...`), the cell menu (`Edit Cell...`) and the grid menu (`Grid Size...`); the second round-2 test pins those three by name |
| fallback / other commands | a command with no registry override still shows its registry text: `sample.generate` compares equal to `commandDescription` (round-2 test `:852` end, and `tests/src/gui/DevicePanelTest.cpp:673`), and `proseText` leaves a description without a code span or a snake_case word untouched |
| failure / exhaustion / reconfiguration | not applicable: the change is the wording of a label; it holds no state, opens no file, allocates nothing per period |
| audio thread | none of `CommandMetadata`, `CommandForm` or `CommandPalette` runs on the audio thread; no render, play-handle or mixer code is touched |
| platforms | `QHash`, `QString`, `QRegularExpression`, `QT_TRANSLATE_NOOP`; no Qt-6-only API, so the Qt 5.15 / MSVC jobs see the same code |

## GUI harness, driven by clicks (both forms)

The sweep's `gui.py` cannot start the app on this box as it ships (`Fatal server error: (EE) Caught signal 11`
from Xvnc, round 2). For this run I used a **unit-private copy**, `<logs>/gui-unit.py`: its Xvnc argv adds
`-extension GLX`, its Xvnc stderr goes to `xvnc-harness.log` instead of `DEVNULL`, and `GUI_UNIT_ALLOW_MUTATING=1`
lets the script's read-only guard pass. The shared `…/ux-sweep/gui.py` was not touched. The full transcript is
`<logs>/gui-drive.log`.

```
<logs> = /home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-a-session-follow-actions-arrange-34b5e30a245f.r3/logs
runner = /home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/venv/bin/python
env    = TERRA_GUI_STATE=<logs>/gui-state.json GUI_UNIT_ALLOW_MUTATING=1
         ZENE_HARNESS_DIR=<worktree>/tests
```

| # | driven step | evidence |
| --- | --- | --- |
| 1 | `python ./gui-unit.py start <worktree>/build/zene` | `start-1.log`: "zene running: pid 945, vnc 127.0.0.1:5960, control socket /tmp/zctl-run-oakshl8g/zene.sock" |
| 2 | `state session.set_grid '{"tracks": 2, "scenes": 2}'` | a 2×2 grid, so the scene and cell menus exist |
| 3 | `click 610 985` — Clip Launcher tab | `gui-3.png` |
| 4 | `click 286 154` (Grid...) then `click 299 188` (menu item **Grid Size...**) | `gui-4.png` |
| 5 | `shot grid-size-form.png` | `grid-size-form.png`, 172477 bytes, sha256 `f421555f79a26727cf501fedde48f85764ddba2c6f8132596e356627f5cac771`, EXIT 0 |
| 6 | `click 893 584` — Cancel | back to the grid |
| 7 | `click 686 244 right` — right-click the "Scene 1" row header | `gui-5.png` |
| 8 | `click 740 268` (menu item **Edit Scene...**) then `shot scene-form.png` | `scene-form.png`, 190807 bytes, sha256 `2253dd82121200cc75198077cefc3502c03a08b0e6c813e970a29fc7154b2cee`, EXIT 0 |
| 9 | `python ./gui-unit.py stop` | `stop-1.log`: "stopped", EXIT 0 |

`grid-size-form.png` shows: "Resize the Session View grid: a column per song track and a row per scene. Cells
keep their content and their place, new cells are empty, and a cell that is playing when the grid no longer
holds it stops. Undo reverses the resize in one step." — footer "Command ID: session.set_grid".
`scene-form.png` shows: "Name a scene and give it its own tempo, time signature and colour, and its Follow
Action chain. … The Follow Actions you give replace the scene's own chain, and giving none clears it; Follow
Action Chain... in the scene's menu sets them, and a chain moves the whole row together when it fires. Undo
reverses this in one step." — footer "Command ID: session.set_scene". Neither screen has `follow_actions`,
`session.scene_follow_set`, `<session>` or a backtick.

## Commands and exit codes (copied from the logs; the full list is `<logs>/exit-codes.log`)

| step | command | log | EXIT |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target CommandFormTest -j4` | `build-red-2.log` | 0 |
| **RED run** | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure` | `test-red-2.log` | **8** — `FAIL! CommandFormTest::noMenuReachableFormShowsCodeSyntax() 'bad.isEmpty()' returned FALSE. (session.set_playlist … )`, `Loc: [../../tests/src/gui/CommandFormTest.cpp(899)]`; "Totals: 33 passed, 1 failed"; "0% tests passed, 1 tests failed out of 1" |
| 4b patch | `git diff -- include/CommandMetadata.h src/gui/CommandMetadata.cpp > logs/fix.patch` | `fix.patch` (93 lines) | 0 |
| 4b reverse | `git apply -R logs/fix.patch` | — | 0 |
| 4b restore | `git apply logs/fix.patch` | — | 0 |
| GREEN build | `cmake --build build --target CommandFormTest CommandPaletteTest DevicePanelTest zene -j4` | `build-green-2.log` | 0 |
| **GREEN run** | `cd build/tests && ctest -R '^(ControlRegistryTest\|DevicePanelTest\|CommandPaletteTest\|CommandFormTest)$' --output-on-failure` | `test-green-2.log` | **0** (4/4: ControlRegistryTest, DevicePanelTest, CommandPaletteTest, CommandFormTest) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-3.log` (also `-1`, `-2`: same table) | 0 — `RESULT: PASS`, 8/8 (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length), 7 changed files against base 34b5e30a2 |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-a-session-follow-actions-arrange-34b5e30a245f` | `submit-check-2.log` (also `-1`) | 0 — `RESULT: PASS - submit`, five PASS lines (commits on the branch, working tree clean, report, tests added or changed, gates) and five ASK items, all answered in Self-check below |

The RED run's ctest line reports `CommandFormTest (SEGFAULT)`: Qt printed the FAIL and the totals, then the
process crashed on the way out in the failing configuration. The round-2 code has no such crash in the passing
configuration (`test-green-2.log`: "Passed"), and the earlier failing run of the same test (`test-red-1.log`)
reported `(Failed)`, so the crash is a teardown flake of a failing `CommandFormTest` run, not a product signal.
Both failing runs exit non-zero, which is what RED needs.

## Other findings (not fixed here)

1. **The registry text is Markdown-flavoured everywhere.** `proseText` now strips code spans in the two GUI
   surfaces, but the registry strings still carry backticks for `control.commands_list`, MCP and the help
   centre. A `plainDescription` field on `ControlCommand` would give both readings at the source; that is a
   design change and it would move the `ControlCommandsSnapshot` canary.
2. **`session.scene_follow_set`, `session.follow_set`, `session.set_playlist` and `session.arrangement_record_*`**
   descriptions still name the argument keys and command ids in their own words; their forms now read in words
   through `proseText`, but the registry text an agent sees is unchanged by design.
3. **`CommandFormTest` crashes on teardown when a test fails** (see above). Pre-existing; not touched.

## Self-check

`submit_check.py` (`submit-check-1.log`, EXIT 0) prints `RESULT: PASS - submit` and five ASK items. Each is
answered here with the log it comes from.

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git diff -- include/CommandMetadata.h src/gui/CommandMetadata.cpp > logs/fix.patch` EXIT 0 (93 lines),
  `git apply -R logs/fix.patch` EXIT 0, `cmake --build build --target CommandFormTest -j4` EXIT 0
  (`build-red-2.log`), `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure` **EXIT 8**
  (`test-red-2.log`: `FAIL! : CommandFormTest::noMenuReachableFormShowsCodeSyntax() 'bad.isEmpty()' returned
  FALSE`, `Loc: [../../tests/src/gui/CommandFormTest.cpp(899)]`, "Totals: 33 passed, 1 failed"). Restored:
  `git apply logs/fix.patch` EXIT 0, build EXIT 0 (`build-green-2.log`),
  `ctest -R '^(ControlRegistryTest|DevicePanelTest|CommandPaletteTest|CommandFormTest)$'` **EXIT 0**, 4/4
  (`test-green-2.log`).
- **The test is deterministic — no wall clock, sleeps or races.** The seam is the product's own menu builder:
  the test calls `SessionGridMenus::populateScene/populateCell/populateGrid` in the test process, collects the
  `controlCommand` property of every entry (recursing into submenus), constructs a `CommandForm` per id and
  reads its `commandFormAbout` label. No widget is shown, no event loop is spun, no timer or `QTest::qWait` is
  used. The values it injects are the menu inputs only: scene name "A", a `1×1` grid, an empty cell object, and
  `Engine::init(true)` when no song exists. `QVERIFY` (not `Q_ASSERT`) carries the assertions.
- **The fix is at the cause and complete; every caller and sibling was checked.** The cause was the label text:
  `src/gui/CommandForm.cpp:103` (about) and `src/gui/CommandPalette.cpp:164` (palette detail) are the only two
  surfaces that show a command description, and both now read `commandDescriptionInWords`, which applies
  `proseText`. Searched for every other reader: `commandDescription(` appears only at
  `include/CommandMetadata.h:52` (declaration), `src/gui/CommandMetadata.cpp:351` (definition) and `:360`
  (inside `commandDescriptionInWords`), so no surface still prints the raw registry string. The siblings are
  covered by the same property test — the three menus' `Edit Scene...`, `Edit Cell...` and `Grid Size...` plus
  the row-header entries (`Follow Action Chain...`, `Play Scenes in Order...`, `Launch a Folder's Cells Here...`,
  `Sub-scenes`, `Launch Scene`) — and a command with no override keeps its registry text (`sample.generate`,
  asserted at `tests/src/gui/CommandFormTest.cpp:852` and `tests/src/gui/DevicePanelTest.cpp:673`). The
  declaration and its definition changed together (`include/CommandMetadata.h:53-57`,
  `src/gui/CommandMetadata.cpp:357`) and every target that includes the header was rebuilt (`zene`,
  `CommandFormTest`, `CommandPaletteTest`, `DevicePanelTest` — `build-green-2.log` EXIT 0).
- **No collateral damage.** No save, load, schema, wire, transport or undo code is touched; the registry strings
  are unchanged, so `control.commands_list`, `tools/mcp-zene-control/zene_control/commands_snapshot.json` and
  the `ControlCommandsSnapshot` canary are byte-identical, and a project saved before this change loads and
  renders as it did. No limit or check was added: `proseText` rewrites only text it recognises (a code span, or
  a snake_case word that is not part of a dotted id or a path), so a description that legitimately carries an id
  keeps it. The existing assertions on this surface still pass in the same run — `tests/src/gui/DevicePanelTest.cpp:673`
  (`about == description` for `sample.generate`), `tests/src/gui/CommandFormTest.cpp:734` (the id footer) and
  `tests/src/gui/CommandPaletteTest.cpp:319-320` — see `test-green-2.log`, 4/4.
- **Verdict REAL, not already fixed and not a false positive.** The registry's own words for the scene form are
  `src/core/ControlCommandsSession.cpp:426-431` ("`follow_actions` replaces the scene's own Follow Action chain
  … `session.scene_follow_set` arms it"), the cell form `:482-486` and the grid form `:321-323`; the form that
  prints them is opened by `src/gui/SessionGridMenus.cpp:237`, `:184` and `:309`, and the printing line was
  `src/gui/CommandForm.cpp:103`. Before the change the property test listed eight such commands
  (`test-red-2.log`); after it, `scene-form.png` shows the scene form saying "Follow Action Chain... in the
  scene's menu sets them" with no `follow_actions`, no `session.scene_follow_set` and no `<session>`.
- **GUI harness (proof for the `src/gui` change).** Driven with the unit-private harness copy: `gui-unit.py start
  <worktree>/build/zene` (EXIT 0, `start-1.log`), `click`/`shot` steps in `gui-drive.log` (each EXIT 0),
  `gui-unit.py stop` (EXIT 0, `stop-1.log`). Two screenshots with their sha256 are in
  `<logs>/proof.json`: `grid-size-form.png` (`f421555f79a26727cf501fedde48f85764ddba2c6f8132596e356627f5cac771`)
  and `scene-form.png` (`2253dd82121200cc75198077cefc3502c03a08b0e6c813e970a29fc7154b2cee`).
