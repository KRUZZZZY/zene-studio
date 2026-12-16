FIXED

# new-p8-16 — Built-in document recipes retain mixer state from the default template

## Verdict evidence

REAL. Luna's patrol (reported twice) was right, with one scoping fact measured this session:

- `src/core/ControlCommandsDocuments.cpp:202-258` (`newFromRecipe`): a built-in recipe
  document is built by running `project.new` (the default template), calling `buildRecipe`,
  saving the result to a cache template, and reopening it as a template.
- `src/core/ControlCommandsDocuments.cpp:135-145` (pre-fix `buildRecipe`): only the song's
  tracks were replaced; `addMasterDevices` (line 121-132) appended the recipe's devices to
  mixer channel 0's existing chain. No mixer channel was deleted, no chain cleared.
- `src/core/Song.cpp:1944-1963` (`createNewProject`): `project.new` loads the USER default
  template (`<user template dir>/default.mpt`) when one exists, else the factory template.
- `data/projects/templates/default.mpt`: the factory template carries exactly one
  `mixerchannel` (the Master, `numofeffects="0"`), so with the factory template the recipe
  happens to start clean. With a user-customised default template (extra mixer channels,
  master FX) the extras rode into every built-in document, and the recipe's devices stacked
  on the template's own master chain. The report's "the default template has extra mixer
  channels or master effects" is therefore the user template, which is exactly the case
  `project.save_as_template` creates (`ControlCommandsProjectLifecycle.cpp`).

Fix (`src/core/ControlCommandsDocuments.cpp`, `buildRecipe`): before adding recipe tracks,
reset the mixer to the recipe baseline — delete every channel above the master (reverse
order) and clear the master's effect chain — under the same journalling-off window the track
replacement already used. The recipe's own devices are then appended to an empty chain, so
mastering gets exactly eq/lomm/compressor/analyzer and live gets none. Sibling check: the
only caller of `buildRecipe`/`addMasterDevices` is `newFromRecipe`; the production path
(user template / default `project.new`) is untouched and still keeps the user's mixer, which
the regression test asserts as the control half.

## Regression test

`tests/src/core/ArrangingCatchUpTest.cpp`, slot `builtInRecipesStartFromACleanMixer`
(after the existing `newDocumentsCarryTheirTypesTemplate`): points the working dir at a
temp dir, pollutes the user default template (one extra mixer channel + an amplifier on the
master), saves it as `default.mpt`, then asserts:
- `project.new_document {type: "production"}` keeps the polluted mixer (2 channels, master
  FX present) — the template itself is not changed by the fix;
- `{type: "mastering"}` yields 1 channel and exactly its own devices — unconditionally
  `4 - missing_devices.size()` (round-2 repair: the round-1 slot skipped this check when the
  devices did not load, letting it pass vacuously; the amplifier fixture is now a required
  `QVERIFY2`, never a success-return);
- `{type: "live"}` yields 1 channel and an empty master chain.
The slot removes its user template afterwards so later slots see the factory default.
Supporting build change in `tests/CMakeLists.txt`: `ArrangingCatchUpTest` now depends on
`eq lomm compressor analyzer amplifier` so the recipe devices exist beside the test binary
(the same pattern `MasteringSequenceTest` already uses).

Environment note (measured, not a product defect): in this sandbox `~/.cache` is a
read-only filesystem, so `recipeTemplateWritable` refuses and every recipe-based document
creation fails (this also reddened the pre-existing `MasteringSequenceTest` and
`newDocumentsCarryTheirTypesTemplate` before any fix — see `test-mastering-baseline2.log`).
Round-1 runs set `XDG_CACHE_HOME` to a writable cache under the r1 log folder; round-2 runs
use `build/qa-cache` inside the worktree instead (the supplied proof cache is read-only in
this session). The test itself does not depend on either.

## Commands and EXIT codes

Builds (log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-16.r1/logs/`):
- `cmake --build build --target ArrangingCatchUpTest -j4` → build-1.log EXIT:2 (first
  compile errors in the new test: `QCOMPARE` in a bool helper, `isEmpty()` on a vector —
  fixed), build-2.log EXIT:0.
- `cmake --build build --target zene amplifier eq lomm compressor analyzer -j4` →
  build-plugins.log EXIT:0 (the default template needs its instrument/effect modules).
- `cmake --build build --target ArrangingCatchUpTest tripleoscillator kicker lb302 -j4` →
  build-3.log EXIT:0.

RED (before the fix, writable cache):
- `XDG_CACHE_HOME=.../logs/cache ctest -R ArrangingCatchUpTest --output-on-failure` from
  `build/tests` → test-red-xdg.log EXIT:8 —
  `FAIL! : ArrangingCatchUpTest::builtInRecipesStartFromACleanMixer() ... Actual
  (Engine::mixer()->numChannels()): 2 Expected (mix_ch_t{1}): 1`; the pre-existing
  `newDocumentsCarryTheirTypesTemplate` passed in the same run.

GREEN (with the fix):
- `cmake --build build --target ArrangingCatchUpTest zene -j4` → build-green1.log EXIT:0.
- `XDG_CACHE_HOME=.../logs/cache ctest -R ArrangingCatchUpTest --output-on-failure` →
  test-green-1.log EXIT:0 (100% passed).
- Siblings: `XDG_CACHE_HOME=.../logs/cache ctest -R 'MasteringSequenceTest|ArrangingSpacer'
  --output-on-failure` → test-siblings3.log EXIT:0 (both passed; the spacer binary had to
  be built first, build-spacer.log EXIT:0).

Red/green proof (procedure 4b), patch = `git diff -- src/core/ControlCommandsDocuments.cpp`:
- `git diff -- src/core/ControlCommandsDocuments.cpp > .../logs/fix.patch && git apply -R
  .../logs/fix.patch` EXIT:0; rebuild EXIT:0 (build-red-proof.log); test → test-red-proof.log
  EXIT:8 with the same `numChannels(): 2 vs 1` failure.
- `git apply .../logs/fix.patch` EXIT:0; rebuild EXIT:0 (build-green-proof.log); test →
  test-green-proof.log EXIT:0 (100% passed).

Round-2 repair (test-proves-nothing): the round-1 slot returned success when the amplifier
probe failed (`if (!withPlugins) { QVERIFY(true); return; }`) and only checked the mastering
chain when it loaded. Both are gone: the amplifier is now a required `QVERIFY2` and the
mastering chain count is checked unconditionally against `4 - missing_devices.size()`.
Re-proof in r2 (logs under `new-p8-16.r2/logs/`): patch regenerated as
`git diff 8e48d6bd35 HEAD -- src/core/ControlCommandsDocuments.cpp` (the round-1 fix is
already committed, so a working-tree diff is empty); `git apply -R` + rebuild EXIT:0
(build-red-proof.log), test EXIT:8 (`numChannels(): 2 vs 1`, test-red-proof.log); `git apply`
+ rebuild EXIT:0 (build-green-proof.log), test EXIT:0 (test-green-proof.log). Siblings
`MasteringSequenceTest|ArrangingSpacerReferenceTest` → test-siblings.log EXIT:0. The
`analyzer` device was unavailable in these runs ("Plugin not found"), so the mastering chain
was checked at 3 devices (4 − 1 missing) — the residual risk is only that a fully-equipped
build takes the 4-device path, which the same arithmetic covers.

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-16`
  → feature-check.log EXIT:0, RESULT: PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity,
  file-length all PASS).

## Self-check

- Tester seam / determinism: the test drives the real registered commands
  (`project.new_document`), writes a real user default template in a temp working dir, and
  asserts on live mixer state. No sleeps, no wall-clock, no races. The amplifier fixture is
  required (`QVERIFY2`), and the mastering chain is checked unconditionally against the
  result's own `missing_devices` count — there is no success-return path left (round-2
  repair). Evidence: r2 test-red-proof.log / test-green-proof.log.
- Audio thread: the fix runs inside `buildRecipe` on the control thread during document
  creation; `Mixer::deleteChannel` and `EffectChain::clear` are the same model-change-
  guarded operations `Song::clearProject`/`Mixer::clear` use. Nothing per-period changed.
- Undo: `buildRecipe` already ran with journalling off and the document is reopened as a
  template (empty undo history); no control command added, so the snapshot canary is
  untouched. Evidence: ControlCommandsDocuments.cpp buildRecipe diff above.
- Collateral: production documents keep the user default template's mixer (asserted in the
  test's control half); old projects/templates load exactly as before; `project.new` /
  `Song::createNewProject` unchanged.
- Registration: no new product file; `ControlCommandsDocuments.cpp` was already in
  `tests/fork-sources.txt` (line 1814). The feature gate's fork-sources/all-sources checks
  PASS (feature-check.log).
- Unverified: full-suite ctest was not run (only the affected family and its two sibling
  suites); local TSan does not run on this box, so thread-safety follows from reusing the
  existing guarded mixer/chain operations.

## Other findings

- In this sandbox `~/.cache` is read-only, which makes every recipe-based
  `project.new_document` fail with "the <type> template could not be written" — pre-existing
  behaviour of the writability probe (`recipeTemplateWritable`), not changed here; it also
  reddens `MasteringSequenceTest` without a writable `XDG_CACHE_HOME`. Worth the queue's
  attention only if the train's environment has the same mount.
