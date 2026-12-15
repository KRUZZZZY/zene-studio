FALSE-POSITIVE

new-p14-431: FALSE-POSITIVE — "Progression panel ignores the resolved octave"

The finding's premise does not exist: `scale.get_state` publishes no octave, so there is no
resolved octave for the panel to ignore. `refresh()` applies the two fields the state has
(`resolved_scale`, `resolved_root`) — `src/gui/ChordProgressionPanel.cpp:167-178` — and the octave
control keeps the engine's own default, 4 (`src/gui/ChordProgressionPanel.cpp:104-108`), which is
the same default `chord.progression_generate` uses (`include/ChordProgression.h:87`: `int octave = 4`)
and the one `chord.progression_list` itself reports as `suggest_octave` when a caller omits
`octave` (`src/core/ControlCommandsChord.cpp:248-253`, observed as 4 on the wire below). Because a
write sends `octave()` — the value the spin box is showing
(`src/gui/ChordProgressionPanel.cpp:309-312`) — the claimed harm ("writing a progression places it
in the wrong octave") cannot follow from opening or refreshing the panel.

## Evidence: the scale context and its state carry a root and a scale name only

* `include/ControlScaleShared.h:68-72` — `struct ScaleContext { int root = 0; QString scale; };`.
  The group's context has no octave member, so nothing can resolve an octave from it.
* `src/core/ControlScaleSupport.cpp:223-237` — `scaleContextState()` inserts exactly `root`,
  `root_name`, `scale`, `degrees`, `pitch_classes`, `mask`, `scale_set`.
* `src/core/ControlCommandsScale.cpp:130-158` — `getState()` (the handler of `scale.get_state`)
  adds `resolved_root`, `resolved_root_name`, `resolved_scale`, `resolved_from_arguments`,
  `pitch_classes`, `mask`, plus the `clip` analysis fields when asked. No octave key anywhere.
* `src/core/ControlCommandsScale.cpp:325-355` — the registration: args are `root`, `scale`, `clip`;
  the result schema is those fields plus `insertContextSchema()`.
* `src/core/ControlCommandsScale.cpp:274-288` — `insertContextSchema()` declares the seven context
  keys and nothing else ("a schema that drifted from the result would be a lie an agent plans
  against").
* `tools/mcp-zene-control/zene_control/commands_snapshot.json:29141-29196` — the generated
  `scale.get_state` `result_schema`, `additionalProperties: false`, with no octave property.
* `src/gui/noteeditor/NoteEditorToolbar.cpp:390-408` — the group's other consumer reads the same
  state for `mask`, `root`, `root_name`, `scale`, `scale_set`; it too has no octave to read.
* The identifier `resolved_octave` does not occur anywhere in the worktree (multi_grep, 0 matches).

## Evidence: the live wire result, from the built `zene` (this session)

`logs/probe-2.log` (EXIT=0) drove the built binary (`0.4.0-alpha.8987+34b5e30`, HEAD `34b5e30a24`)
through its control socket with `tests/control_socket_harness.py`:

* `scale.get_state` with no arguments → keys `degrees, mask, pitch_classes, resolved_from_arguments,
  resolved_root, resolved_root_name, resolved_scale, root, root_name, scale, scale_set`.
* `scale.get_state {scale: "Major", root: 2}` (a resolved key other than C/Major) → the same keys;
  `resolved_root 2`, `resolved_root_name "D"`, `resolved_scale "Major"`.
* The probe's own assertion: "octave-bearing keys in the scale state: NONE".
* `chord.progression_list {scale: "Major", root: 2}` with no `octave` argument →
  `suggest_octave: 4` — the octave the panel starts from is the engine's default, not a stale value.
* `window.progression` → `{"rows": 8, "shown": true}`; the rendered dialog
  (`logs/progression-panel-octave.png`, 520x400) shows Scale Major, Key C, Octave 4 — the same 4 the
  panel writes with.
* `control.quit {save: false}` → the process reached exit 0.

Only the reported behaviour was examined; no product file was changed, so there is no regression
test for this unit by design (procedure step 2: "If it is not real, go to step 6 with the
evidence"). A test could only assert a field that the command does not have.

## Why the wording the patrol read is not a defect in the code

`include/ChordProgressionPanel.h:59` and `docs/CHORD-TRACK.md:238-239` describe the scale, key and
octave selectors as "seeded from `scale.get_state`". The state supplies root and scale name; the
octave has no seed to take and keeps the engine's default of 4, which is also what a headless
caller gets when it omits `octave` (`include/ChordProgression.h:87`,
`src/core/ControlCommandsChord.cpp:248`). Making the panel read an octave from the state would mean
inventing one: a new member on `ScaleContext`, a new result key, a changed `scale.*` result schema
and a moved `ControlCommandsSnapshot` canary — a contract change, not the reported bug fix. That is
out of scope for this cluster and is left alone; the wording is listed under Other findings.

## Commands run, with their exit codes

* Code reads (file:line evidence above), via the session's file tools — no exit code.
* `cd /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-431.r1/logs && QT_QPA_PLATFORM=offscreen python3 probe-octave.py <worktree>/build/zene <worktree>/tests <logs> > probe-2.log 2>&1; echo EXIT=$? >> probe-2.log`
  — EXIT=0 (`logs/probe-2.log`, transcript and screenshot path inside).
* `FEATURE_CHECK_LOG_DIR=…/logs/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$? >> logs/gates-1.log`
  — EXIT=0, `RESULT: PASS`, every row PASS (`logs/gates-1.log`; run on the unmodified base tree,
  0 changed files). `logs/gates-2.log` is the same command rerun on the tree with this report
  committed.
* `sha256sum progression-panel-octave.png probe-2.log gates-1.log > proofs.sha256` — EXIT=0
  (`logs/proofs.sha256`).
* `git status --short` — empty; `git rev-parse HEAD` — `34b5e30a245fd42db92770b54f8079204dad0a45`
  before the report commit.

## Self-check

* "The regression test FAILS with your product change reverted and PASSES with it (exit codes)." —
  Not applicable: the verdict is FALSE-POSITIVE and no product file changed, so there is no product
  change to revert. Evidence for the verdict is the code and the live wire result above; the only
  code path involved (`refresh()` -> `scale.get_state`) has no octave in its reply to assert on.
* "The test is deterministic: no wall-clock timing, sleeps or races." — Not applicable for the same
  reason. The probe that produced the evidence uses the repository's bounded socket harness (no
  sleeps of its own; every wait is the harness's bounded read), and its assertions are on the reply
  keys, not on timing.
* "The fix is at the cause and complete: every caller and sibling of what you changed was checked"
  — Nothing was changed. The callers and siblings of the code the finding names were checked and
  are consistent: the panel's read (`src/gui/ChordProgressionPanel.cpp:173`), the writer
  (`:309-312`), the state handler (`src/core/ControlCommandsScale.cpp:130-158`), the context builder
  (`src/core/ControlScaleSupport.cpp:223-237`), the registered schema
  (`src/core/ControlCommandsScale.cpp:274-288`, `:341-352`) and the note editor's read of the same
  state (`src/gui/noteeditor/NoteEditorToolbar.cpp:390-408`). None of them has or expects an octave.
* "No collateral damage: old projects and saved data still load as before" — No file changed, so no
  project or data behaviour can change. (`<chord-track>` and the panel's note writing are untouched.)
* "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it." — FALSE-POSITIVE, shown by `include/ControlScaleShared.h:68-72`,
  `src/core/ControlScaleSupport.cpp:223-237`, `src/core/ControlCommandsScale.cpp:130-158` and
  `:274-288`, plus the live `scale.get_state` reply in `logs/probe-2.log` (no octave key), against
  the panel's read at `src/gui/ChordProgressionPanel.cpp:167-178`.

## Other findings

* The contract wording "the scale, root and octave are the panel's own choice (seeded from
  `scale.get_state`)" (`include/ChordProgressionPanel.h:59`) and its copy in
  `docs/CHORD-TRACK.md:238-239` overstate what the state supplies: it seeds the scale and the key,
  and the octave is the engine's default of 4. Correcting the sentence is a documentation change and
  would touch a product header for a non-defect, so it is left for a docs lane rather than done here.
* With no scale in the context (`scale_set: false`), the panel falls back to the first scale the
  catalogue offers and root 0 — documented at `src/gui/ChordProgressionPanel.cpp:171-172` and
  observed in the probe (`"scale": ""` -> the dialog shows Major/C). Not a defect; noted so the
  reviewer does not read the probe transcript as a reset.
