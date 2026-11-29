FALSE-POSITIVE

# cluster gui-1129-session-a-session-follow-actions-arrange-34b5e30a245f

**Finding (Luna, UX sweep chunk-03, T04):** the launcher's Grid Size... and scene settings forms "expose raw
command identifiers and implementation keys, including `session.set_grid`, `follow_actions` and
`session.scene_follow_set`, in user-facing instructions". Root cause as filed: "The form shows registry
descriptions verbatim, including follow_actions and session.scene_follow_set in the scene description; its
footer also prints the raw command ID at line 203."

The **observation is accurate** — I found both surfaces and the exact strings — but what it describes is the
command form's documented and test-enforced contract, not a defect. No product change was made.

## The observation, reproduced by reading the code

The two forms the sweep opened are reached from the Clip Launcher:

| menu entry | registered id | where |
| --- | --- | --- |
| `Grid Size...` | `session.set_grid` | `src/gui/SessionGridMenus.cpp:309` |
| `Edit Scene...` | `session.set_scene` | `src/gui/SessionGridMenus.cpp:237` |

Both open the shared `CommandForm` (`runCommand` -> `CommandForm`), whose header label is the registry
description **verbatim** and whose footer is the raw id:

- `src/gui/CommandForm.cpp:100-101` — `// The whole description (UX 80), not its first sentence` then
  `auto* about = new QLabel(commandDescription(m_call.id), this);`
- `src/gui/CommandForm.cpp:202-203` — `// The id stays visible but secondary (theme 4): what a script, the
  socket or MCP would call.` then `QLabel* id = formfield::captionLabel(tr("Command ID: %1").arg(m_call.id), this);`
- `src/core/ControlCommandsSession.cpp:426-431` — the description that is shown, `session.set_scene`'s:
  "…`tempo_override` / `timesig_override` switch an override on or off … `follow_actions` replaces the scene's
  own Follow Action chain ([] clears it); session.scene_follow_set arms it. Reversible through the
  ProjectJournal (action checkpoint)."

So `follow_actions` and `session.scene_follow_set` come from the about line of the `session.set_scene` form,
and `session.set_grid` comes from the footer of the `session.set_grid` form. Exactly what the sweep saw.

## Verdict: FALSE-POSITIVE — this is the contract, in three documents and three tests

1. **The type's own contract** (`include/CommandForm.h:70-73`): "0.5.0 themes 4 and 5: it is titled by the
   command's name with its id secondary at the foot; a command that cannot be undone says so above
   everything; **the whole description is shown**". `include/CommandMetadata.h:37-43` repeats it for the
   module: "the palette and the command forms show a command by a name a musician reads, **with its id
   secondary** … All of it is DERIVED here".
2. **The about line is the registry description — asserted, not incidental**
   (`tests/src/gui/DevicePanelTest.cpp:642-648` comment, `:674` assertion):
   `QCOMPARE(about->text(), ControlRegistry::instance()->command("sample.generate")->description);`
   with "The form's about text is the registry description - the same help an agent reads -".
   `tests/src/core/ControlRegistryTest.cpp:149-155` states the same contract from the core side: "A
   description is what `control.commands_list`, the MCP tool text and the CommandForm's about line all show,
   so this is the one place the route can drift."
3. **The id footer is deliberate and tested**: `tests/src/gui/CommandFormTest.cpp:672` requires the
   `commandFormId` label to contain the id, `tests/src/gui/MasteringReleaseGuiTest.cpp:204` requires
   `mastering.song_add`, and `src/gui/CommandPalette.cpp:389` shows the same "Command ID: %1" line in the
   palette for the same reason (theme 4: read by name, id secondary).
4. **The description text is registry documentation, not a GUI string**: it is authored in core
   (`src/core/ControlCommandsSession.cpp:426`), shipped to agents in
   `tools/mcp-zene-control/zene_control/commands_snapshot.json` (the `session.set_scene` entry carries the
   identical text), and re-used by every human surface — the form, the palette
   (`src/gui/CommandPalette.cpp:163` `entry.detail = command->description`, shown at `:387`), hover help and
   What's This (`include/ContextHelp.h:37-44`: "shows
   the whole description and the command's friendly name … with its id", design theme 21).
5. **It is systemic, not a slip in one dialog**: counted in the shipped snapshot (939 commands), 386
   descriptions name another registered command id and 105 carry backticked argument keys. A command form
   that did not show them would have to stop showing the description.
6. **Ids in operator text are this product's house style, on purpose**: `src/core/ControlCommandsSessionRecordLand.cpp:129-133`
   answers an operator "- End the session (session.stop_all, or session.back_to_arrangement) and land again"
   and `tests/src/gui/SessionTransportBarTest.cpp:129` asserts that notice reaches the launcher panel.

T04 ("raw ids or keys instead of names") is a first-impression heuristic; here the id and the argument keys
are the thing the surface exists to disclose — the command a musician runs, in one text the socket, MCP and
the interface share. The sweep's own false-positive list has no rule for that, but the repository's stated
contract does, and it is the newer, more specific statement.

## What a "fix" would require — and why it is not a bug fix

- Rewriting the description strings (`src/core/ControlCommandsSession.cpp:426-431` and its siblings) removes
  the only place an agent is told the argument key and the route; it also moves the
  `ControlCommandsSnapshot` canary (`tools/mcp-zene-control/zene_control/commands_snapshot.json`) for a GUI
  cosmetic, which the job's rules forbid.
- Rendering the description for humans instead of showing it collides with
  `tests/src/gui/DevicePanelTest.cpp:674`, which asserts the about label **equals** the registry description —
  an existing check I may not edit here ("never weaken a test or gate"); and
  `tests/src/gui/CommandPaletteTest.cpp:319-320` pins that the palette detail carries the whole description,
  which any renderer would have to keep.
- Giving the registry a second, plain-language description is a design change (a new field on
  `ControlCommand`, hand-written prose per command, and it changes what the agent surface carries), not the
  smallest correct fix for a heuristic hit.

If the owner wants the plain-language reading, that is a design decision that starts by changing the two
tests above; it is recorded under Other findings.

## Commands run this session (EXIT codes copied from the logs)

| step | command | log | EXIT |
| --- | --- | --- | --- |
| build the three pinning tests | `cmake --build build --target CommandFormTest ControlRegistryTest DevicePanelTest -j4` | `logs/build-pins-1.log` | 0 |
| the contracts above, run on this branch | `cd build/tests && ctest -R '^(CommandFormTest\|DevicePanelTest\|ControlRegistryTest)$' --output-on-failure` | `logs/test-pins-1.log` | 0 (3/3 passed: ControlRegistryTest 0.71 s, DevicePanelTest 1.55 s, CommandFormTest 0.28 s) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `logs/feature-check-2.log` | 0 (PASS 8/8: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length; `feature-check-1.log` is the same run before the report existed) |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-a-session-follow-actions-arrange-34b5e30a245f` | `logs/submit-check-1.log` | 0 — `RESULT: PASS - submit`, five PASS lines, no FAIL; its five ASK items are answered below |

`git status --porcelain` was empty before the report was written; no file under `src/`, `include/` or
`plugins/` was touched by this job, so there is no regression test to reverse: the verdict rests on the
contract the tree already enforces, and those three tests are that enforcement, passing today.

## Other findings (not fixed here)

1. **Literal backticks reach the screen.** `session.set_scene`'s description is Markdown-flavoured
   (`` `follow_actions` ``), and `CommandForm` puts it in a plain `QLabel`, so the backticks are drawn. 105
   registered commands have backticked spans. Cleaning that is a description-formatting decision (strip on
   display, or stop writing backticks in registry prose), separate from this finding.
2. **Plain-language descriptions.** A musician reading "Reversible through the ProjectJournal (action
   checkpoint on the <session> block)" gets nothing; a `plainDescription` on `ControlCommand`, shown by the
   form and What's This, would fix the class of complaint the sweep raised. It is a design change, and it
   would have to revisit `tests/src/gui/DevicePanelTest.cpp:674`.
3. **`session.set_grid`'s description** names the save-block element `<session>`, an implementation key in
   the same class; it is not one of the strings this finding cites.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** No product
  change: this is a FALSE-POSITIVE closure, so there is nothing to revert. `git diff` against
  `34b5e30a24` holds only this report. The behaviour the finding names is enforced by existing tests, and I
  ran them: `logs/test-pins-1.log`, EXIT 0, 3/3 passed — `ControlRegistryTest` (the one-text contract),
  `DevicePanelTest` (about text == registry description), `CommandFormTest` (id footer shows the id).
- **The test is deterministic.** No test was added. The evidence is source text (`file:line` above) plus the
  three existing ctests, which use fake commands and the real registry, no timing or sleeps.
- **The fix is at the cause and complete: every caller and sibling checked.** No fix. For completeness I
  walked every human surface that shows the same text — `CommandForm::addHeader` (`src/gui/CommandForm.cpp:101`),
  the palette detail (`src/gui/CommandPalette.cpp:163` into `:387`), the palette's own id line (`:389`), hover
  help and What's This (`include/ContextHelp.h:37-44`) — and all of them carry the same documented intent, so
  the verdict covers the siblings, not just the two screens the sweep named.
- **No collateral damage.** Nothing changed: no project, save, wire or undo path is touched; old projects load
  exactly as before because the bytes on disk and the registry strings are unchanged.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** `include/CommandForm.h:70-73` and `include/CommandMetadata.h:37-43` (the contract),
  `src/gui/CommandForm.cpp:100-101` and `:202-203` (the intent comments at both surfaces),
  `tests/src/gui/DevicePanelTest.cpp:674`, `tests/src/gui/CommandFormTest.cpp:672`,
  `tests/src/core/ControlRegistryTest.cpp:149-155` (the enforcing tests), `src/core/ControlCommandsSession.cpp:426-431`
  (the text itself), `src/gui/SessionGridMenus.cpp:237,309` (how the sweep reached the two forms).
