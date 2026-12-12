FIXED

Cluster new-p17-268: "Applying a template can bind multiple same-named controls to
one model" (src/core/ControlCommandsControllerTemplates.cpp, historically line 241).

## Verdict: REAL (now FIXED)

Evidence on the unmodified code (base be86a89e2):

- `ControllerSurface::resolveTarget()` walked the song tree and returned the
  FIRST `AutomatableModel` whose `fullDisplayName()` matched (old
  `src/core/ControllerSurface.cpp:281-284`), so two live controls sharing a
  display name always resolved to the same first model.
- `ControllerSurface::applyTemplate()` called `bindMidiController()` for every
  binding and counted `++created` per binding (old
  `src/core/ControllerSurface.cpp:182,202`), and `controller.template_apply`
  reported that count as `bound` (`src/core/ControlCommandsControllerTemplates.cpp:246-251`).
- The second bind on the same model replaces the first connection, and
  `AutomatableModel::setControllerConnection()` DISPOSES of the connection it
  replaces (`src/core/AutomatableModel.cpp:730-740`: `previous->disconnect(this);
  delete previous;`). So a template saved from a project with two identically
  named controls reported `bound=2` while only one model (with the second
  binding's channel/controller) ended up bound - exactly the finding.

## Fix (at the cause, in the surface every caller goes through)

- `src/core/ControllerSurface.cpp:309-317` - `resolveTarget()` now returns a
  model only when EXACTLY ONE live model answers to the name; none or several
  (`ambiguous`) resolve to nullptr rather than to the first BFS match.
- `src/core/ControllerSurface.cpp:324-346` - new
  `ControllerSurface::ambiguousTemplateTargets()`: names that occur more than
  once in the template OR are answered by more than one live control, while at
  least one live control answers (names with no match are excluded - those
  stay the documented skip-and-report case). `countTargetMatches()` at
  `src/core/ControllerSurface.cpp:319-322` backs it.
- `src/core/ControllerSurface.cpp:201-217` - `applyTemplate()` refuses an
  ambiguous template whole: binds nothing, returns 0, does not mark the
  project modified. Direct C++ callers get the same refusal as the command.
- `src/core/ControlCommandsControllerTemplates.cpp:256-267` -
  `controller.template_apply` checks ambiguity BEFORE calling applyTemplate
  and returns a typed `Refused` failure naming the ambiguous target(s);
  nothing is bound and no transaction is recorded. Description updated to
  state the refusal (`ControlCommandsControllerTemplates.cpp:218-222` area).
  Result schema unchanged (no new fields, no new commands).
- `src/core/ControlCommandsControllerTemplates.cpp:84-97` -
  `unresolvedTargets()` (shared by template_list and template_apply reporting)
  now also counts ambiguous names as not resolvable, so template_list's
  `resolvable` cannot disagree with what apply will do.
- Sibling caller kept consistent:
  `src/core/ControlCommandsControllerMap.cpp:66-85` - `controller.map` /
  `controller.unmap` by target name: an ambiguous name is now a typed
  `Refused` ("the name ... is ambiguous: N parameters share it"), not
  "no parameter named" and not a first-match bind. The undo helpers
  (`bindByName`/`unbindByName`/`restoreByName`, same file) go through
  `resolveTarget()` and now safely no-op on an ambiguous name instead of
  touching the wrong model. Track+parameter addressing (the other argument
  form) is unchanged.
- Header contract updated in both places together:
  `include/ControllerSurface.h:97-111` (applyTemplate), `:118-135`
  (resolveTarget/countTargetMatches/ambiguousTemplateTargets). All targets
  including the header were rebuilt.

Out of scope deliberately: `saveTemplate()` still saves both bindings (the
finding is about applying); the refusal at apply time is what protects every
already-saved template too. Storing stable model ids instead would be a
format change affecting old template files; detection/refusal was the
finding's first suggested fix and matches the codebase's existing ambiguous
-name precedents (`DuplicateControlNamesAreRefusedNotResolvedToTheFirstBinding`
in the same test file; `resolveTargetName` refusing 2-match identities in
ControlCommandsMidiReconnectShared.h).

## Regression tests (tests/src/core/ControllerSurfaceTest.cpp)

All new slots use only pre-existing public APIs/commands, so they compile and
fail behaviourally on the unfixed code:

- `:705 ApplyingATemplateWithDuplicateTargetNamesIsRefused` - template file
  with two bindings for one name (two live same-named FloatModels) plus an
  unambiguous binding: command must be typed Refused naming the ambiguous
  name, NEITHER duplicate model NOR the other model bound, project stays
  clean, and `surface.applyTemplate()` returns 0 binding nothing;
  `resolveTarget()` on the shared name is nullptr.
- `:765 ApplyingATemplateForANameTwoControlsShareIsRefused` - one saved
  binding, two live same-named controls: Refused, neither bound, clean.
- `:812 DuplicateBindingsForAMissingTargetStillApplyTheRest` - negative
  control: duplicate bindings for a name with NO live control stay the
  documented partial apply (`bound=1, skipped=2`, missing lists the name
  twice, the resolvable binding applies with its controller number).
- `:859 MappingByAnAmbiguousTargetNameIsRefused` - sibling:
  `controller.map` by an ambiguous target name is typed Refused, neither
  model bound.

Deterministic: no timing/sleeps/races. Fixed synthetic FloatModels under the
song (the existing DuplicateControlNames test's construction), a hand-written
template file in a QTemporaryDir store, `noteProjectSaved()` to start from a
clean project, and direct registry invokes - the same seams the neighbouring
template tests use.

## Commands and EXIT codes (logs in .../runs/new-p17-268.r1/logs/)

- RED build: `cmake --build build --target ControllerSurfaceTest -j4`
  (build-red-1.log) EXIT=0
- RED run: `ctest -R ControllerSurfaceTest --output-on-failure` from
  build/tests (test-red-2.log) EXIT=8 - the three refusal slots failed at
  their headline asserts (`'!applied.ok' returned FALSE`,
  `'!mapped.ok' returned FALSE`); the negative-control slot passed.
- GREEN build: same cmake command (build-green-1.log) EXIT=0
- GREEN run: same ctest command (test-green-1.log, re-run test-green-2.log)
  EXIT=8 with Totals "22 passed, 1 failed" - the single failure is the
  PRE-EXISTING `TemplatesSaveListReadAndApply` slot failing at
  `surface.saveTemplate(kTemplate)` because this sandbox uid cannot write
  under `$HOME/Documents` (the default store; `os.access(.../Documents, W_OK)`
  is False and the directory does not exist). That slot's body is untouched
  by this change (the test diff is insertions only), it failed identically
  before the fix (test-red-1.log/test-red-2.log, and a single-function run),
  and the temp-store template tests in the same binary pass. Not a
  regression from this fix; see Other findings.
- 4b proof, RED side: `git diff -- <4 product files> > logs/fix.patch`
  EXIT=0; `git apply -R logs/fix.patch` EXIT=0; rebuild EXIT=0;
  `./ControllerSurfaceTest ApplyingATemplateWithDuplicateTargetNamesIsRefused
  ApplyingATemplateForANameTwoControlsShareIsRefused
  DuplicateBindingsForAMissingTargetStillApplyTheRest
  MappingByAnAmbiguousTargetNameIsRefused` from build/tests
  (test-4b-red.log) EXIT=3 (3 failed, negative control passed).
- 4b proof, GREEN side: `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0;
  same filtered run (test-4b-green.log) EXIT=0 (6 passed inc. init/cleanup).
- Siblings: `cmake --build build --target zene UndoHonestyTest
  ClipJoinRippleTest PresetBindingsTest ControlSuccessPathsTest
  ControlSurfaceReferenceTest MidiLearnTest -j4` (build-siblings-1.log)
  EXIT=0; `ctest -R 'UndoHonestyTest|ClipJoinRippleTest|PresetBindingsTest|
  ControlSuccessPathsTest|ControlSurfaceReferenceTest|MidiLearnTest'`
  (test-siblings-1.log) EXIT=8 - PresetBindingsTest,
  ControlSurfaceReferenceTest, MidiLearnTest, UndoHonestyTest and
  ClipJoinRippleTest PASSED; ControlSuccessPathsTest failed only on
  HOME-write failures in this sandbox (`controller.template_save: could not
  write the template file`, `mkpath(cacheLocation)` FALSE at
  ControlSuccessPathsTest.cpp:514,551) - untouched code paths, same
  environmental cause as above.
- Gates: `python3 .../feature_check.py <worktree>` (feature-check-1.log)
  EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity and file-length all PASS - no new items).

Realtime/undo: no audio-thread code touched (all changes are GUI-thread
command/surface paths; the tree walk already allocated there). Undo: a
refused apply/map records no transaction (failure returned before any
`__transaction`), success paths keep their existing single-step records.
No new control commands added; the template_apply result schema is unchanged.

## Self-check

- ? Regression test FAILS with the product change reverted and PASSES with
  it (exit codes): YES - 4b above: reverted product patch -> filtered run
  EXIT=3 (test-4b-red.log: the three refusal slots fail at
  `!applied.ok`/`!mapped.ok`); patch reapplied -> EXIT=0
  (test-4b-green.log). First RED was also seen via the full ctest family,
  EXIT=8 (test-red-2.log).
- ? Deterministic, no wall-clock/sleeps/races: YES - fixed synthetic models,
  hand-written template file in a QTemporaryDir store, `noteProjectSaved()`
  clean-state seam, direct registry invokes; no timing, threads or hardware.
- ? Fix at the cause and complete; every caller/sibling checked: YES -
  cause fixed in `ControllerSurface::resolveTarget`/`applyTemplate`
  (src/core/ControllerSurface.cpp:201-217,309-346); its only product callers
  are `applyTemplate`, `unresolvedTargets` (template_list/template_apply
  reporting, now ambiguity-aware) and ControlCommandsControllerMap.cpp
  (`parameterOf` now typed-Refused ambiguous; undo helpers no-op safely).
  `findBoundControl` in ControlCommandsController.cpp already refused
  ambiguous bound names and is unchanged/consistent. GUI menu
  (ControllerTemplateMenu) goes through the command and already displays a
  refusal's errorMessage; no src/gui files changed.
- ? No collateral damage: old projects/saved templates load exactly as
  before (template JSON format untouched; a previously saved ambiguous
  template now refuses at apply with a named reason instead of silently
  mis-binding - that is the bug fix). Missing-target templates keep the
  documented partial apply (negative-control slot proves duplicate missing
  names are skipped, not refused). The new check only triggers when a name
  matches >=1 live control AND (duplicated in template OR matched by >1
  control); names matching nothing are never refused. The sole full-family
  failure (`TemplatesSaveListReadAndApply`) and the ControlSuccessPathsTest
  failures are pre-existing sandbox HOME-write failures, identical before
  the fix (evidence above), in code this change does not touch.
- ? Sibling commands in the changed command files, each checked:
  `controller.template_apply` is the fix itself (typed Refused on ambiguity,
  nothing bound). `controller.template_list` shares `unresolvedTargets()`,
  so ambiguous names now count as not resolvable there too - consistent by
  construction. `controller.template_save` is unchanged: it writes
  `currentBindings()` (identity-based, no name resolution on save); a saved
  duplicate-name template is now refused at apply, as noted in Other
  findings. `controller.template_delete` only removes a file and never
  resolves a target - unaffected. `controller.map`/`controller.unmap`
  share `parameterOf()` (ControlCommandsControllerMap.cpp:66-85): an
  ambiguous target name is typed Refused for both, track+parameter
  addressing is untouched, and their undo helpers no-op on ambiguity
  instead of touching the wrong model. `controller.feedback`,
  `controller.soft_takeover` and `controller.surface_state`
  (ControlCommandsController.cpp, unchanged) address already-BOUND controls
  through `findBoundControl`, which already refused ambiguous bound names
  before this change (see
  `DuplicateControlNamesAreRefusedNotResolvedToTheFirstBinding`, still
  passing) and never call `resolveTarget()` - unaffected and consistent.
  `controller.script_start`, `controller.script_state`,
  `controller.script_stop` (ControlCommandsControllerScripts.cpp,
  unchanged) never resolve a target by display name - a full-tree search
  for `resolveTarget` shows its only product callers are
  `ControllerSurface::applyTemplate`, `unresolvedTargets` and
  ControlCommandsControllerMap.cpp, all covered above - unaffected.
- ? ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable - verdict is
  FIXED; the not-real alternatives were ruled out by the cited old code
  (first-match resolveTarget + replace-and-delete setControllerConnection +
  per-binding count), reproduced by the RED runs.

## Other findings (not fixed here)

- `TemplatesSaveListReadAndApply` (and parts of ControlSuccessPathsTest)
  fail in this sandbox because the default template store under
  `$HOME/Documents/Zene Studio/` is not writable/creatable by the test uid;
  newer template tests avoid this with a QTemporaryDir store, this older
  slot does not. Pre-existing, environmental; candidate for a separate
  hermeticity fix.
- `ControllerSurface::saveTemplate()` still saves templates whose bindings
  can never apply (duplicate target names). Applying now refuses them
  honestly; refusing at save time too would be a UX follow-up, not done
  here to keep the change at the cause named in the finding.
