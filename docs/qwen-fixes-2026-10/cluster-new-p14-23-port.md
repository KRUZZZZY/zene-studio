FIXED

# cluster new-p14-23-port - `controller.map` silently ignores a supplied `target` when `track` is present

## The finding

`controller.map` (and `controller.unmap`, which shares its addressing) takes the parameter either as
track + parameter (the automation way) or by the name `controller.surface_state` shows (`target`).
Before the fix, `parameterOf()` branched on the presence of `track` first and never read `target`
on that path, so a request carrying both was answered from the track form alone - even when
`target` named a different parameter, or nothing at all - with a success reply that said nothing
about the dropped argument.

## Verdict: REAL (fixed)

Pre-fix code on this branch (base `c0482f9ec`):

- `src/core/ControlCommandsControllerMap.cpp:57-64` (before): `parameterOf()` returned
  `resolveAutomationParameter(args, ...)` whenever `args.contains("track")`; `target` was only read
  in the `else` path (`:65` old).
- `src/core/ControlCommandsControllerMap.cpp:223-224`: the schema declares `track`, `parameter` and
  `target` all optional, so sending the pair is legal at the schema gate and reached the handler.

Reproduced before the fix (RED, `logs/test-1-red.log`): with a real tripleoscillator parameter
addressed the track way and `target` naming the track volume, the command **succeeded**:
`'!both.ok' returned FALSE` - the instrument parameter got mapped and the volume `target` was dropped.

## The fix

`src/core/ControlCommandsControllerMap.cpp:56-69`: `parameterOf()` refuses, before resolving either
form, a request that carries `target` together with `track` or `parameter` - `InvalidArgs`,
"give either 'target' or 'track' + 'parameter', not both". This is the same exactly-one-form rule
`note.lyrics` (`src/core/ControlCommandsNotePlayback.cpp:114-122`) and `browser.reindex`
(`src/core/ControlCommandsBrowserIndex.cpp:71-90`) already apply to their alternative selectors.
A stray `parameter` beside `target` (no `track`) is refused the same way: it was dropped just as
silently. Everything else is unchanged: track + parameter alone and `target` alone resolve exactly
as before (`:70-84`). The schema and description are untouched (the description already said "or"),
so the `ControlCommandsSnapshot` canary does not move (`logs/snapshot-1.log`, EXIT 0), and no
control command was added.

## Test matrix

| Path | Case | Cover |
|---|---|---|
| normal | track + parameter alone maps, unmaps by the same form | slot control asserts (`ClipJoinRippleTest.cpp:493-499`) |
| normal | `target` alone maps and unmaps | slot control asserts (`:500-503`); pre-existing slot `aMappingIsMadeAndRemovedOverTheSocket` still passes |
| failure | track + parameter + a `target` naming another parameter | `InvalidArgs`, message names both keys, nothing bound, undo depth unchanged (`:470-490`) |
| failure | track + parameter + a `target` that names nothing | `InvalidArgs` (`:481-484`) |
| failure | `controller.unmap` with both forms (same `parameterOf`) | `InvalidArgs` (`:487-489`) |
| exhaustion | none added: the check is constant work on two `contains()` calls; channel/controller bounds untouched | |
| reconfiguration | refusal happens before `previousOf`/`addUndoStep`, so no undo step and no transaction is recorded for a refused call | undo-depth assert (`:490`) |
| audio thread | handler is control-thread only; no render-path file touched | diff is one control-command handler |
| platform | QtCore JSON only; the slot loads the build's tripleoscillator through the same `LMMS_TEST_PLUGIN_DIR` mechanism `AutomationLanesTest`/`ControllerConversionTest` use | `tests/CMakeLists.txt` OR-list entry |

## Regression test

`tests/src/core/ClipJoinRippleTest.cpp:451-504`, slot
`ClipJoinRippleTest::mappingWithBothAddressFormsIsRefused` (beside the existing
`aMappingIsMadeAndRemovedOverTheSocket`, which covers the `target`-only path). It loads a real
tripleoscillator, takes its first automation parameter id from `automation.get_state`, and drives
the real registry (`ControlRegistry::invoke`). Deterministic: fixed JSON arguments, no clock,
sleep, thread or poll; the evidence is the typed error, `controller.surface_state` being empty and
the undo depth being unchanged.

Two interim GREEN attempts failed on test-side assertions, not on the fix, and were corrected
without touching the assertions that discriminate the bug (`:473` `!both.ok`):
`logs/test-2-green.log` EXIT 8 (`:489` surface count 0 after undo - an orphaned connection lingers
in `ControllerConnection::connections()`), and `logs/test-3-green.log` EXIT 8 (undo not unbinding
the instrument parameter - see Other findings). The final slot cleans up with `controller.unmap`
by the track form instead. `logs/build-3-green.log` EXIT 2 was a missing `ControlDeviceSupport.h`
include in the test, fixed before any run.

## Siblings and callers checked

- `parameterOf()` has exactly two callers, `mapControl` (`:185` now) and `unmapControl` (`:207`
  now), both in `src/core/ControlCommandsControllerMap.cpp` - the only two commands that file
  registers. Both are fixed by the one check and both are exercised by the slot.
- The undo/redo inverses never send both forms: `mapArgsOf` (`:159` now) builds `{target, channel,
  controller, ...}` only, and `mapTransaction`'s unmap inverse sends `{target}` only, so the new
  refusal cannot fire on an undo of a legitimate map.
- GUI: `CommandLists::controllerMappings()` sends `controller.unmap` with `{target}` only
  (`src/gui/CommandLists.cpp:258`); the `controller.map` extra opens `CommandForm`, whose
  `collect()` omits blank fields (`src/gui/CommandForm.cpp:282-293`, blank text reads as Undefined
  at `src/gui/CommandFormFields.cpp:548`), so the form never submits an empty `target` beside a
  track form either.
- Every in-tree test caller uses `target` alone (`ClipJoinRippleTest.cpp:429`,
  `UndoHonestyTest.cpp:450,494,503`, `ControllerMappingEditorTest.cpp:134,169`); the family run
  below passes unchanged.
- Sibling commands in `src/core/ControlCommandsController.cpp` (`controller.surface_state`,
  `controller.soft_takeover`, `controller.feedback`) take a single `control` name (and, for
  soft-takeover, a numeric `target` value); they have no track/target addressing pair and are
  unaffected.

## Commands and exit codes (all observed)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-23-port.r2/logs`.
Build commands run in the worktree, ctest from `build/tests`.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build build --target ClipJoinRippleTest tripleoscillator -j4` (RED build) | 0 | `build-1-red.log` |
| 2 | `ctest -R '^ClipJoinRippleTest$' --output-on-failure` (RED) | **8** - `FAIL! ... '!both.ok' returned FALSE` | `test-1-red.log` |
| 3 | `cmake --build build --target ClipJoinRippleTest -j4` (GREEN attempt 1) | 0 | `build-2-green.log` |
| 4 | `ctest -R '^ClipJoinRippleTest$' --output-on-failure` | 8 - test assertion at old `:489` (see above) | `test-2-green.log` |
| 5 | `cmake --build build --target ClipJoinRippleTest -j4` (test include fix) | 2 - missing `ControlDeviceSupport.h` | `build-3-green.log` |
| 6 | `cmake --build build --target ClipJoinRippleTest -j4` | 0 | `build-4-green.log` |
| 7 | `ctest -R '^ClipJoinRippleTest$' --output-on-failure` | 8 - undo-unbind assertion (Other findings) | `test-3-green.log` |
| 8 | `cmake --build build --target ClipJoinRippleTest -j4` | 0 | `build-5-green.log` |
| 9 | `ctest -R '^ClipJoinRippleTest$' --output-on-failure` (GREEN) | 0 | `test-4-green.log` |
| 10 | `cmake --build build --target zene ClipJoinRippleTest UndoHonestyTest ControllerMappingEditorTest -j4` | 0 | `build-6-family.log` |
| 11 | `ctest -R '^(ClipJoinRippleTest\|UndoHonestyTest\|ControllerMappingEditorTest)$' --output-on-failure` | 0 - 3/3 passed | `test-5-family.log` |
| 12 | `git diff -- src/core/ControlCommandsControllerMap.cpp > logs/fix.patch` | 0 (`DIFF_EXIT=0`) | - |
| 13 | `git apply -R logs/fix.patch` | 0 (`APPLY_REVERSE_EXIT=0`) | - |
| 14 | `cmake --build build --target ClipJoinRippleTest -j4` (reverted) | 0 | `build-7-red-proof.log` |
| 15 | `ctest -R '^ClipJoinRippleTest$' --output-on-failure` (reverted) | **8** - `FAIL! '!both.ok' returned FALSE` at `ClipJoinRippleTest.cpp(473)` | `test-6-red-proof.log` |
| 16 | `git apply logs/fix.patch` | 0 (`APPLY_FORWARD_EXIT=0`) | - |
| 17 | `cmake --build build --target ClipJoinRippleTest zene -j4` (restored) | 0 | `build-8-green-proof.log` |
| 18 | `ctest -R '^ClipJoinRippleTest$' --output-on-failure` (restored) | 0 | `test-7-green-proof.log` |
| 19 | `./ClipJoinRippleTest` (direct) | 0 - 20 passed, 0 failed | `test-8-direct.log` |
| 20 | `QT_QPA_PLATFORM=offscreen python3 tests/control-commands-snapshot.py build/zene` | 0 | `snapshot-1.log` |
| 21 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 - all 8 rows PASS | `gates-1.log` |
| 22 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-23-port` (pre-commit, report missing) | 1 - expected FAILs (no commit/report yet) | `submit-1-pre.log` |

## Gate table

`feature_check.py` exit 0 (`logs/gates-1.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS,
complexity "no new item in your files", file-length "no new item in your files" - RESULT: PASS.

## Files changed

- `src/core/ControlCommandsControllerMap.cpp` - the both-forms refusal in `parameterOf()`.
- `tests/src/core/ClipJoinRippleTest.cpp` - regression slot, `ControlDeviceSupport.h` /
  `ControlAutomationSupport.h` includes, guarded `qputenv("LMMS_PLUGIN_DIR", ...)` in
  `initTestCase`; no existing assertion removed or changed.
- `tests/CMakeLists.txt` - `ClipJoinRippleTest` joins the `LMMS_TEST_PLUGIN_DIR` OR-list.
- `tests/upstream-modifications.txt` - registration lines for the two test files above.
- `docs/qwen-fixes-2026-10/cluster-new-p14-23-port.md` - this report.

## Other findings (not fixed here)

1. Undoing a track-form `controller.map` on a tripleoscillator instrument parameter did not
   unbind it in this harness: with the fix applied, `control.undo` reported ok but
   `parameterModel->controllerConnection()` was still non-null (`logs/test-3-green.log:26-27`).
   The fix does not touch the undo path (`addUndoStep`/`bindByName`/`restoreByName` unchanged);
   whether this also reproduces without the fix was not verified, and the cause (name resolution
   in `unbindByName` vs. the surface list) was not investigated. Recorded for a follow-up; the
   regression slot therefore cleans up with `controller.unmap` by track form, which works.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git diff -- src/core/ControlCommandsControllerMap.cpp > logs/fix.patch` (EXIT 0),
  `git apply -R` (EXIT 0), rebuild EXIT 0 (`build-7-red-proof.log`), `ctest -R
  '^ClipJoinRippleTest$'` -> **EXIT 8**, `FAIL! '!both.ok' returned FALSE` at
  `ClipJoinRippleTest.cpp(473)` (`test-6-red-proof.log`). Restored: `git apply` (EXIT 0), rebuild
  EXIT 0 (`build-8-green-proof.log`), same ctest -> **EXIT 0** (`test-7-green-proof.log`); direct
  run EXIT 0, 20 passed (`test-8-direct.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It drives the real
  registry with fixed `QJsonObject` arguments on a schema-cleared song; the only external input is
  the built tripleoscillator module (`LMMS_TEST_PLUGIN_DIR`, the mechanism
  `AutomationLanesTest`/`ControllerConversionTest` already use). No seam or injected timestamp is
  needed because nothing time-based is asserted: evidence is the typed error kind/message,
  `controller.surface_state` emptiness and the undo depth.
- **The fix is at the cause and complete: every caller and sibling checked.** The cause is the
  `track`-first branch in `parameterOf()` (`ControlCommandsControllerMap.cpp:60-84` now); the
  check sits there, before any resolution, so both callers (`mapControl`, `unmapControl` - the
  file's only two commands) and the stray-`parameter` sibling form are covered. Undo inverses
  (`mapArgsOf`/`mapTransaction`) send `target` alone and keep working; the GUI form omits blank
  fields and its unmap action sends `target` alone; all in-tree test callers send `target` alone
  and pass (`test-5-family.log`, 3/3). Sibling `controller.*` commands take no track/target pair.
- **No collateral damage: old projects and saved data still load as before; the added check does
  not hit legitimate callers.** No serializer, schema or description changed (snapshot check
  EXIT 0, `snapshot-1.log`); a refused call binds nothing, records no undo step and sets no
  modified flag (asserted in the slot). No in-tree caller sends both forms (checked above,
  including the GUI form's blank-field omission), so the refusal cannot fire on a legitimate
  caller; a hypothetical both-forms caller previously got a silently half-ignored request, which
  is exactly the defect. `feature_check.py` EXIT 0 (`gates-1.log`).
- **ALREADY-FIXED / FALSE-POSITIVE does not apply.** Verdict is FIXED; pre-fix code is quoted in
  "Verdict: REAL" above and the RED runs are the reproduction.
- **Realtime and undo.** The change is in a control-thread command handler; nothing on the audio
  thread was touched (no allocation/lock/log added to any render path). A refused call adds no
  undo step; a successful map/unmap still records exactly one action step as before.
- **Commands snapshot.** No command added, removed or redescribed; `ids_sha256` unmoved
  (`snapshot-1.log` EXIT 0).
- **Sibling commands named by the submit check.** `controller.map` / `controller.unmap` are the
  only commands registered in the changed file (`registerControllerMapCommands`,
  `ControlCommandsControllerMap.cpp:232` now) and both go through the fixed `parameterOf()`.
  `controller.surface_state` takes no arguments (`ControlCommandsController.cpp:291`);
  `controller.soft_takeover` takes a single `control` name plus a numeric `target` takeover
  point (`ControlCommandsController.cpp:403-407`) - no track form exists there to conflict;
  `controller.feedback` likewise takes only `control`/`enabled`
  (`ControlCommandsController.cpp:503-515`). `controller.script_start` / `script_state` /
  `script_stop` take a script `name`/`path`/ports (`src/core/ControlCommandsControllerScripts.cpp:117-130`).
  `controller.template_save` / `template_list` / `template_apply` / `template_delete` take a
  template `name` (`ControlCommandsControllerTemplates.cpp:326-332` registers the four; apply
  resolves stored binding names internally, `ControlCommandsControllerTemplates.cpp:88`). None
  of these reads a `track` + `target` pair, so none is affected by or inconsistent with the fix.
