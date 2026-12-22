ALREADY-FIXED

Cluster review-f7056046f: ALREADY-FIXED — "Duplicate displayname fallback aliases
another literal key" (`src/core/ParameterAliases.cpp`, `parameteraliases::toJson`).

## Evidence in the current code (read this session)

- `src/core/ParameterAliases.cpp:172` —
  `const QSet<QString> stableKeys(keys.cbegin(), keys.cend());` reserves every
  parameter's stable key before the emit loop starts.
- `src/core/ParameterAliases.cpp:183` —
  `const bool nameIsFree = !stableKeys.contains(name) && !emitted.contains(name);`
  a display name is used as the JSON key only when it is no parameter's stable key
  and no earlier entry emitted it.
- `src/core/ParameterAliases.cpp:184-186` — otherwise the entry is reported under
  its own stable key (`keys.at(i)`), inserted once and recorded in `emitted`.
- `src/core/ParameterAliases.cpp:191` — the trailing orphan loop inserts an
  unreported stored alias only when its key is neither reported nor already
  emitted, so it cannot overwrite a main-loop entry either.
- `src/core/ParameterAliases.cpp:65-74` (`uniqueKey`) plus the `taken` set in
  `listKeys` (`src/core/ParameterAliases.cpp:77-91`) keep the stable keys
  themselves distinct, including a literal port named `gain#2` next to a second
  `gain`.

Why this covers both orders (the point of the finding): a literal display name
equal to some parameter's stable key is never taken as a JSON key, whoever comes
first in the parameter list, because `stableKeys` is built from the whole list
up front. A later duplicate falls back to its own stable key, which no display
name can have taken (every display name that was emitted literally was checked
against `stableKeys`), and stable keys are distinct, so no two entries collide.
The fix that introduced this is commit `e7278bd340` ("a display name equal to
another parameter's stable key overwrote its alias"), already an ancestor of this
branch; the orphan-loop guard at line 191 came with it and was kept by
`739df34a20`.

Siblings checked and unchanged: the reporting consumer
`parameteraliases::toJson` at `src/core/ControlCommandsDeviceParams.cpp:113` and
the stable-key writer `parameteraliases::setAlias` at
`src/core/ControlCommandsDeviceParams.cpp:152`; `keysOf`/`listKeys`/
`adoptLegacyAliases` in the same file. No product code changed in this commit, so
stable `id:` keys, saved-project alias storage, the wire keys, and canonical
lookup are exactly as before. `toJson` allocates, so it stays off the realtime
path per `include/ParameterAliases.h:58`.

## Regression tests

Existing (already on this branch): `DeviceToolsTest::aDisplayNameEqualToAnotherStableKeyDoesNotOverwriteIt`
(`tests/src/core/DeviceToolsTest.cpp:345`, body
`tests/src/core/DeviceToolsTestParts1.h:343`) — literal display name after the
duplicate. Added here, for the other order:
`DeviceToolsTest::aDisplayNameEqualToLaterStableKeyDoesNotOverwriteIt`
(declared `tests/src/core/DeviceToolsTest.cpp:349`, defined
`tests/src/core/DeviceToolsTest.cpp:389`): the first parameter's display name is
set to the third parameter's stable key, the second and third share display name
"Gain", all three get distinct aliases (Alpha/Beta/Gamma), and the report must
contain all three exactly once. The definition lives in `DeviceToolsTest.cpp`,
not `DeviceToolsTestParts1.h`: putting it in the parts header pushed that file
over the 500-code-line file-length ratchet (gate run `feature-check-1.log`,
EXIT=1, "509"), and moving it (the pattern `cluster-new-p22-11.md` used) brought
the gates back to PASS without touching any gate or baseline.

Red/green proof (this commit changes tests only, so "without the fix" is the
pre-`e7278bd340` `toJson` body — display-name tracking only, no stable-key
reservation — restored temporarily from `logs/prefix-revert-final.patch`, then
restored with `git checkout -- src/core/ParameterAliases.cpp`, EXIT=0):

- Red: `./DeviceToolsTest aDisplayNameEqualToLaterStableKeyDoesNotOverwriteIt aDisplayNameEqualToAnotherStableKeyDoesNotOverwriteIt twoParametersWithTheSameDisplayNameBothKeepTheirAlias`
  (from `build/tests`) -> EXIT=2. Both collision tests fail with
  `values size: 2` vs expected 3 (one alias overwritten); the plain
  duplicate-name test passes. Log: `test-targeted-red-final.log`
  (new test at `DeviceToolsTest.cpp(405)`, existing at
  `DeviceToolsTestParts1.h(357)`).
- Green (product code restored, rebuilt): same command -> EXIT=0,
  `Totals: 5 passed, 0 failed`. Log: `test-targeted-green-final.log`.
- Full family: `ctest -R '^DeviceToolsTest$' --output-on-failure` from
  `build/tests` -> EXIT=0 (`test-4-final.log`, 1/1 passed).

## Commands run (log folder
/home/kruzzzzy/.config/kads/zene/state/runs/review-f7056046f.r1/logs)

- `cmake --build build --target DeviceToolsTest -j4` -> EXIT=0 (`build-1.log`);
  `ctest -R '^DeviceToolsTest$' --output-on-failure` -> EXIT=0 (`test-1.log`) —
  existing test already green on this branch.
- `cmake --build build --target DeviceToolsTest -j4` -> EXIT=0 (`build-2.log`);
  `ctest -R '^DeviceToolsTest$'` -> EXIT=0 (`test-2.log`); targeted binary run
  -> EXIT=0 (`test-targeted-green.log`).
- `feature_check.py <worktree>` -> EXIT=1 (`feature-check-1.log`, file-length
  only, see above); after moving the definition:
  `cmake --build build --target DeviceToolsTest -j4` -> EXIT=0
  (`build-5-moved.log`), targeted run -> EXIT=0
  (`test-targeted-green-moved.log`).
- Pre-fix logic restored: build -> EXIT=0 (`build-6-red-final.log`), targeted
  run -> EXIT=2 (`test-targeted-red-final.log`); restore
  (`git checkout -- src/core/ParameterAliases.cpp`) -> EXIT=0.
- `cmake --build build --target zene DeviceToolsTest -j4` -> EXIT=0
  (`build-7-green-final.log`); targeted run -> EXIT=0
  (`test-targeted-green-final.log`); `ctest -R '^DeviceToolsTest$'` -> EXIT=0
  (`test-4-final.log`).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-review-f7056046f`
  -> EXIT=0 (`feature-check-2.log`, all rows PASS; baseline run before any edit
  also EXIT=0, `feature-check-baseline.log`).

## Self-check

1. Regression test fails without the fix / passes with it (exit codes): there is
   no product change in this commit because the fix is already in the base
   (`e7278bd340`). Temporarily restoring its pre-fix `toJson` body
   (`logs/prefix-revert-final.patch`) makes both collision tests fail (EXIT=2,
   `test-targeted-red-final.log`); with the shipped code restored and rebuilt
   they pass (EXIT=0, `test-targeted-green-final.log`), and the full
   `DeviceToolsTest` ctest family passes (EXIT=0, `test-4-final.log`).
2. Deterministic: yes — synchronous QtTest fixture (`AliasCollisionEffect`,
   object names gain/gain/gain#2), display names and aliases injected directly;
   no sleeps, wall-clock, threads or races.
3. Complete at the cause: audited `toJson` for both parameter orders, the
   duplicate-display-name fallback, the orphan loop, and `uniqueKey`/`listKeys`
   distinctness (proof sketch above); callers
   `ControlCommandsDeviceParams.cpp:113` (report) and `:152` (`setAlias`, stable
   key) and `adoptLegacyAliases` are untouched and consistent. The new test pins
   the order the existing test did not cover (a partial regression dropping only
   the `stableKeys` reservation passes the old test but fails this one in the
   pre-fix run above).
4. No collateral damage: zero product-code change (only a test definition and
   its declaration); stable keys, saved aliases and wire keys are byte-identical,
   so old projects load as before. No limit or check added.
5. ALREADY-FIXED evidence: `src/core/ParameterAliases.cpp:172` (reserve all
   stable keys), `:183-186` (literal name refused when it is a stable key or
   already emitted; fallback key recorded), `:191` (orphan loop cannot
   overwrite), from commit `e7278bd340`, ancestor of this branch.

## Other findings

None.
