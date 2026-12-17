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
  "no parameter named" and not a first-match bind. Track+parameter
  addressing (the other argument form) is unchanged at the command entry.
  (Round 2 sendback: the undo helpers originally re-resolved by that
  display name alone, which the unique-only resolver answers nullptr for
  a shared name - silent no-op undo/redo on mappings that had been
  addressed unambiguously. Fixed in the Round 2 section below.)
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
- Round 2 slots (same file):
  `:983 UndoingAMapByTrackAndParameterWithASharedNameRestoresOnlyThatParameter`
  - two same-named instrument tracks; `controller.map` then `controller.unmap`
  addressed by track + parameter; undo/redo of each verified on the actual
  binding state of BOTH parameters (only the addressed one ever bound, cc 41).
  `:912 UndoingAMapByNameWorksAfterADuplicateNameAppears` and
  `:945 UndoingAnUnmapByNameWorksAfterADuplicateNameAppears` - mapping made
  by name while unique, a same-named control appears afterwards; undo/redo
  still reach the originally mapped model (actual binding state asserted).

Deterministic: no timing/sleeps/races. Fixed synthetic FloatModels under the
song (the existing DuplicateControlNames test's construction), a hand-written
template file in a QTemporaryDir store, `noteProjectSaved()` to start from a
clean project, and direct registry invokes - the same seams the neighbouring
template tests use.

## Round 2 (reviewer sendback): preserve the undo/redo target of controller.map/unmap

Sendback: a successful `controller.map`/`controller.unmap` addressed by track +
parameter recorded its undo/redo using only the display name
(`ControlCommandsControllerMap.cpp` captured `model->fullDisplayName()`), and
round 1's unique-only `resolveTarget()` (`ControllerSurface.cpp:315` area)
answers nullptr for a shared name, so the undo helpers silently did nothing.

Fix (only `src/core/ControlCommandsControllerMap.cpp` changed in round 2):
- `:124-130` - new `UndoTarget{name, track, parameter, QPointer<AutomatableModel>}`:
  identity + optional automation slot + name.
- `:134-152` - `captureUndoTarget()`: caller's track+parameter when the call
  used it, else the slot `addressableParameterForModel()` derives for the model;
  always the QPointer identity and the display name.
- `:159-178` - `resolveUndoTarget()`: live QPointer model first (exact identity),
  then the track+parameter slot via `resolveAutomationParameter()` (survives a
  rebuilt model in the same slot), then the unique-only name resolution.
- `:180-188,220-227` - `bindTarget`/`unbindTarget`/`restoreTarget` replace the
  name-only helpers in both `mapControl` and `unmapControl` undo/redo lambdas.
  Recorded inverse args also address by track+parameter when preserved
  (`:231-262 addressArgsOf/mapArgsOf/unmapArgsOf`), so the transaction record
  describes the same unambiguous inverse. Public replies unchanged.

Regression coverage: the three Round 2 slots above assert ACTUAL mapping state
through undo and redo (a no-op undo that answers ok fails them). The track +
parameter slot loads the build's tripleoscillator on two same-named tracks
(`tests/CMakeLists.txt`: ControllerSurfaceTest added to the existing
LMMS_TEST_PLUGIN_DIR list, mirroring AutomationLanesTest; the slot was placed
in ControllerSurfaceTest.cpp because UndoHonestyTest.cpp crossing the
500-line gate was the alternative - an earlier copy of this slot in
UndoHonestyTest.cpp was RED there first, logs test-red-undo-1.log EXIT=1,
then moved unchanged in substance).

Commands round 2 (logs in .../runs/new-p17-268.r2/logs/, HOME was an isolated
writable directory under the r2 tmp dir for every test run):
- RED (round-1 product): build EXIT=0 (build-red-1.log); UndoHonestyTest slot
  EXIT=1 (test-red-undo-1.log, "undoing the map left the mapping on the
  addressed parameter"); ControllerSurfaceTest name slots EXIT=2
  (test-red-surface-1.log).
- GREEN: build EXIT=0 (build-green-1.log); UndoHonestyTest slot EXIT=0
  (test-green-undo-1.log); ControllerSurfaceTest slots EXIT=0
  (test-green-surface-1.log).
- 4b (final locations, only ControlCommandsControllerMap.cpp reverted):
  `git diff -- src/core/ControlCommandsControllerMap.cpp > logs/fix.patch &&
  git apply -R logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-4b2-red.log);
  filtered run of the 3 round-2 slots + 4 round-1 slots EXIT=3
  (test-4b2-red.log: exactly the 3 undo slots FAIL, round-1 template slots
  PASS); `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0
  (build-4b2-green.log); same filtered run EXIT=0 (test-4b2-green.log).
- Families/environment: `ctest -R 'ControllerSurfaceTest|UndoHonestyTest|
  ClipJoinRippleTest|PresetBindingsTest|ControlSurfaceReferenceTest'`
  EXIT=0 with isolated HOME (test-family-3.log) - including the previously
  environment-failing TemplatesSaveListReadAndApply, confirming that failure
  was the unwritable default HOME in round-1 runs. `zene` rebuilt EXIT=0
  (build-4b2-green.log target list).
- Gates: feature_check EXIT=0 RESULT PASS (feature-check-2.log). (An earlier
  EXIT=1, feature-check-1.log, was the UndoHonestyTest placement crossing the
  file-length gate; resolved by the move above, not by editing any gate.)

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
  EXIT=8 (test-red-2.log). Round 2 likewise: r2 logs/fix.patch reverted ->
  EXIT=3 (test-4b2-red.log, exactly the 3 new undo slots fail); reapplied ->
  EXIT=0 (test-4b2-green.log).
- ? Deterministic, no wall-clock/sleeps/races: YES - fixed synthetic models,
  hand-written template file in a QTemporaryDir store, `noteProjectSaved()`
  clean-state seam, direct registry invokes; no timing, threads or hardware.
- ? Fix at the cause and complete; every caller/sibling checked: YES -
  cause fixed in `ControllerSurface::resolveTarget`/`applyTemplate`
  (src/core/ControllerSurface.cpp:201-217,309-346); its only product callers
  are `applyTemplate`, `unresolvedTargets` (template_list/template_apply
  reporting, now ambiguity-aware) and ControlCommandsControllerMap.cpp
  (`parameterOf` now typed-Refused ambiguous; round 2: its undo/redo helpers
  resolve a preserved `UndoTarget` - live model identity, then track +
  parameter slot, then unique name - instead of the shared display name).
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
  ambiguous target NAME is typed Refused for both, track+parameter
  addressing is untouched at entry, and (round 2) both commands capture an
  `UndoTarget` (ControlCommandsControllerMap.cpp:124-178) so undo/redo reach
  the addressed parameter by identity/slot even when its display name is
  shared - the three round-2 slots assert the actual binding state through
  undo and redo for track+parameter and by-name origins. `controller.feedback`,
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
