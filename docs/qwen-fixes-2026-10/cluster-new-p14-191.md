FIXED

One invalid saved mixer option discards all valid mixer view preferences.
Saved-config loading reused `merge()`'s all-or-nothing validation, so a config
`ui/mixerview` such as `{strip_width:"wide", filter:"bogus", show_pan:false,
meter_scale:"db60"}` reset every mixer view option to its default for the
session.

## Evidence (before the fix, verified in this session)

- `src/gui/MixerViewOptions.cpp:226` (pre-fix) - `options()` assigned the
  loaded object only on full success: `if (merge(saved, &loaded, &error)) { s_options = loaded; }`;
  on failure the statically default `s_options` (`:61`) was kept.
- `src/gui/MixerViewOptions.cpp:301-303` (pre-fix) - `merge()` built `next`,
  then discarded it wholesale on any error (`if (!error->isEmpty()) { return false; }`
  before `*base = next;`).
- `src/gui/MixerViewOptions.cpp:77-78` (pre-fix) - `pick()` recorded the error
  but still returned the bogus value into `next` (an unknown filter would then
  fall through to the "used" branch in `shows()`, `:402`).
- Siblings checked: the only product callers of `mixerviewoptions::merge` are
  `options()` (`MixerViewOptions.cpp:230` post-fix) and the live
  `window.mixer_view` handler (`src/gui/ControlCommandsMixerView.cpp:287`),
  plus the valid-object restore in `tests/src/gui/MixerStripFeaturesTest.cpp:249`.

## Fix

- `pick()` (`src/gui/MixerViewOptions.cpp:77-82`): an enum value not in the
  allowed names now returns `current` (the base value) while still setting
  `*error`; the bogus string never reaches the options.
- `merge()` (`src/gui/MixerViewOptions.cpp:288,306-307`): always assigns the
  sanitized `next` to `*base` and returns `error->isEmpty()`. Valid fields are
  applied, each bad enum keeps its base value, and failure is still reported.
  The live caller at `ControlCommandsMixerView.cpp:287` checks the return and
  returns before `setOptions(next)`, so a live bad command is still refused
  atomically - asserted by both the existing test
  (`tests/src/gui/MixerMeteringTest.cpp:320`, a refused call changes nothing)
  and the new mixed valid+bogus live call in the regression test.
- `options()` (`src/gui/MixerViewOptions.cpp:230-231`): keeps the sanitized
  loaded object unconditionally, so valid saved fields survive a bad enum.
- Header contract updated (`include/MixerViewOptions.h:112-116`).

No realtime-thread code is touched (GUI config state under `ui/mixerview`,
never project data - `include/MixerViewOptions.h:48-50`), no control command
is added, and no undo step is involved. A fully valid saved object merges
exactly as before (`MixerStripFeaturesTest` passes). Note: the next
`setOptions()` rewrite persists the sanitized fallback for a bad enum rather
than an unrecognized future value; that is the accepted trade-off and is
recorded here rather than hidden.

## Regression test

`tests/src/gui/MixerMeteringTest.cpp` - `aSavedMixerViewWithBadEnumsKeepsItsValidFields`
(one slot, deterministic, no sleeps/clock): merges
`{strip_width:"wide", filter:"bogus", show_pan:false, meter_scale:"db60",
meter_falloff:"glacial"}` into a base with `filter="used"`,
`meterFallOff="slow"`; asserts merge returns false with a non-empty error,
width/pan/meter_scale are retained, and both bad enums keep their base values.
It then drives a live `window.mixer_view` with a different valid width plus
`filter:"bogus"` and asserts the call is refused and the live options are
unchanged. RED (pre-fix): `restored.width` stays `"normal"` - the width
assertion fails (exit 8, exactly this one test failed, 43 passed).

GUI evidence: the log-folder driver `gui-screenshot.py` launches this tree's
real `build/zene` with a saved `ui/mixerview` config
`{strip_width:"wide", filter:"bogus", show_pan:false, meter_scale:"db60"}`,
opens the mixer (`window.set_view mix`), adds a real instrument track
(`track.add`, its own channel), and captures `window.screenshot`. All five
driver checks held (exit 0, `gui-harness-5.log`): the answered
`window.mixer_view` state is `strip_width=wide`, `show_pan=false`,
`meter_scale=db60`, `filter=all`, and the screenshot
`logs/gui/mixer-saved-salvage.png` (sha256
`db9699a34770e289adb4ab98ef55f2f7ed05c28ad471f2cb0f5f2f1a8158ae79`, opened and
inspected) shows the wide non-master "Keys" strip with no pan knob and
`Show: All Channels`.

## Commands and exit codes

Log folder (`LOG`): `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-191.r1/logs`.
Builds ran in the worktree; ctest ran from `build/tests`. Every command below
was run unpiped with output redirected to the named numbered log.

| Step | Command | EXIT |
| --- | --- | ---: |
| Build RED (test only) | `cmake --build build --target MixerMeteringTest -j4 > LOG/build-01-red.log 2>&1` | 0 |
| Test RED | `ctest -R '^MixerMeteringTest$' --output-on-failure > LOG/test-01-red.log 2>&1` | 8 |
| Build GREEN | `cmake --build build --target MixerMeteringTest MixerStripFeaturesTest zene -j4 > LOG/build-02-green.log 2>&1` | 0 |
| Test GREEN | `ctest -R '^MixerMeteringTest$' --output-on-failure > LOG/test-02-green.log 2>&1` | 0 |
| Sibling saved-restore | `ctest -R '^MixerStripFeaturesTest$' --output-on-failure > LOG/test-02b-stripfeatures.log 2>&1` | 0 |
| Save patch | `git diff -- src/gui/MixerViewOptions.cpp include/MixerViewOptions.h > LOG/fix.patch` | 0 |
| Reverse patch | `git apply -R LOG/fix.patch` | 0 |
| Build (reversed) | `cmake --build build --target MixerMeteringTest -j4 > LOG/build-03-reverse.log 2>&1` | 0 |
| Test (reversed, must FAIL) | `ctest -R '^MixerMeteringTest$' --output-on-failure > LOG/test-03-reverse.log 2>&1` | 8 |
| Re-apply patch | `git apply LOG/fix.patch` | 0 |
| Build (forward) | `cmake --build build --target MixerMeteringTest MixerStripFeaturesTest MixerModesTest zene -j4 > LOG/build-04-forward.log 2>&1` | 0 |
| Test (forward, family) | `ctest -R '^(MixerMeteringTest\|MixerStripFeaturesTest\|MixerModesTest)$' --output-on-failure > LOG/test-04-forward.log 2>&1` | 0 |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 LOG/gui-screenshot.py <worktree> LOG/gui > LOG/gui-harness-5.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-01.log 2>&1` | 0 |

Gates result (gates-01.log): RESULT PASS - fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures PASS;
complexity and file-length PASS with no new item in these files. Registration:
`src/gui/MixerViewOptions.cpp` and `include/MixerViewOptions.h` are already
registered in `tests/fork-sources.txt` (fork-new files, absent from the
upstream tree - verified with `git ls-tree` on the upstream base, exit 0,
empty), and no new product file was added, so no list entry changes were
needed; the gate above confirms it.

Files committed: `src/gui/MixerViewOptions.cpp`, `include/MixerViewOptions.h`,
`tests/src/gui/MixerMeteringTest.cpp`, this report.

## Self-check

- **The regression test FAILS without the fix and PASSES with it.** Without:
  `ctest -R '^MixerMeteringTest$'` exit 8 (`test-01-red.log` and, after
  `git apply -R LOG/fix.patch`, `test-03-reverse.log` - the one failure is
  `aSavedMixerViewWithBadEnumsKeepsItsValidFields`). With: exit 0
  (`test-02-green.log`, `test-04-forward.log` including MixerStripFeaturesTest
  and MixerModesTest).
- **The test is deterministic.** One synchronous `merge()` call on a literal
  `QJsonObject` and stack `Options`, plus one synchronous refused live call;
  no sleeps, wall-clock, threads or races. The existing live-atomic sibling
  (`theBallisticsAreKeptWithTheViewOptions`, refused `meter_falloff` changes
  nothing) still passes in the same binary.
- **The fix is at the cause and complete.** Cause: the all-or-nothing discard
  in `merge()` (`MixerViewOptions.cpp:301-303` pre-fix) plus `options()`
  requiring full success (`:226` pre-fix), with `pick()` leaking the bogus
  value (`:78` pre-fix). All callers of `merge()` were audited (above): the
  saved-load path now keeps the sanitized result, the live path still refuses
  atomically because its caller discards on false, and the valid-object test
  path is unchanged. `pick()` returning `current` also closes the
  unknown-filter-falls-through-to-"used" hole in `shows()`.
- **No collateral damage.** Fully valid saved configs merge identically
  (MixerStripFeaturesTest exit 0; the GUI driver answers the salvaged valid
  fields). No format change: `toJson` keys are untouched; a bad enum now
  persists as its base value on the next save instead of discarding every
  other field (noted above). No limit or check was added.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the bug was reproduced on
  this branch before the fix (RED exit 8) and the same test is green after.
- **Realtime / undo / commands:** no audio-thread code, allocation, lock or
  log is added (pure GUI config parsing); no control command added or changed
  (canary untouched); options are interface state, never journalled, so undo
  is unaffected. Local TSan does not run on this box; the change is a pure
  function over stack values with no new shared state, so no race is
  introduced.

## Other findings

- None. The `pick()` bogus-value leak and the all-or-nothing saved load were
  the whole defect; the bool fields in `merge()` already fall back to the
  base value via `toBool(default)` and needed no change.
