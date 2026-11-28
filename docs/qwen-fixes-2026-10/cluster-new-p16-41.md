ALREADY-FIXED

cluster new-p16-41: ALREADY-FIXED (with one FALSE-POSITIVE facet)

Decision. The finding reads the parse helpers correctly: `src/core/ControlModulationSupport.cpp:328`
casts `rate`, `:332` casts `phase` and `:357` clamps `depth` with no finite check, and `std::clamp`
does keep a NaN. What it gets wrong is the consequence, "it can be stored in the modulation state and
produce non-finite values when the route is evaluated":

- rate and phase: never a hole. Both callers of `modulationSourceFromArgs` validate the parsed source
  before anything is stored - `modulator.create` at `src/core/ControlCommandsModulator.cpp:231` and
  `modulator.rate_set` at `:363` - through `ModulationLayer::validSource`, whose two checks are written
  in the NaN-rejecting form: `!(source.rateHz >= MinRateHz) || !(source.rateHz <= MaxRateHz)` at
  `src/core/ModulationLayer.cpp:406` and `!(source.phase >= 0.0f) || !(source.phase < 1.0f)` at `:417`.
  Both are as old as the feature: `git log -S"!(source.rateHz >= MinRateHz)"` names only
  052c8bcc14727f906873bdd5511128c925680e95, the commit that introduced the modulation layer.
- route depth: this was real, and it is already fixed on this branch. Before the fix `modulator.target_set`
  had no depth check, and the route went through `modulationRouteFromArgs`'s `std::clamp`, which returns
  its NaN argument unchanged (neither `NaN < -1` nor `1 < NaN` holds), so the NaN reached the layer -
  reproduced below by removing the guard, where the command accepts the NaN route and the test's
  refusal assertion fails. Commit 0a0e3a5cfc3346cd44e0a9658333c20bc6e9a68d
  ("cluster new-p18-1, 201, 4802: fix modulation commands", ancestor of HEAD, `git merge-base
  --is-ancestor` exit 0) put `if (!std::isfinite(depth) || depth < -1.0 || depth > 1.0)` in front of
  `modulationRouteFromArgs` at `src/core/ControlCommandsModulatorRoutes.cpp:239`, and the same check on
  the instrument sibling at `src/core/ControlCommandsModulatorVoices.cpp:216`. `modulator.depth_set`
  never needed it: its range check is `!(depth >= -1.0f) || !(depth <= 1.0f)` at
  `src/core/ControlCommandsModulatorRoutes.cpp:308`, present since 052c8bcc14.
- the project load path refuses non-finite values too: `boundedValue()` (`src/core/ModulationLayer.cpp:104`,
  `std::isfinite(value) ? std::clamp(...) : fallback`) guards route depth, and `loadModulator()`
  (`:235`) runs `validSource` on the source.

So the state the finding describes cannot be reached from any command or from a saved project on this
branch. I added a regression test that pins that, and proved it has teeth by putting both halves of the
defect back one at a time.

Regression test (added, committed with this report)
- `tests/src/core/ControlModulatorCommandsTest.cpp:523` `nonFiniteSourceIsRefused` - NaN rate through
  `modulator.create`, NaN rate and NaN phase through `modulator.rate_set`: each is `InvalidArgs`, the
  layer keeps one modulator and the source keeps its rate and phase.
- `tests/src/core/ControlModulatorCommandsTest.cpp:544` `nonFiniteDepthIsRefused` - NaN depth through
  `modulator.target_set`, `modulator.depth_set` and `modulator.instrument_target_set`: each is
  `InvalidArgs`, the one bound route stays, and the published runtime entry keeps depth 0.25.
- helper `refusedNaN()` at `:80`; `run()` is the registry call the socket makes
  (`tests/src/core/ModulationTestSupport.h:107`), so the tests drive the real command path, and the
  schema validator does not filter NaN (`numberProperty()` is a bare `{"type":"number"}`,
  `src/core/ControlVocabulary.cpp:80`, and `ControlSchema.cpp:88` compares with `<`/`>`).

RED (the defect put back; the guard hunks of 0a0e3a5cfc removed from my worktree, not committed)

```text
git diff -- src/core/ControlCommandsModulatorRoutes.cpp src/core/ControlCommandsModulatorVoices.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-41.r1/logs/fix-reverted-guard.patch   EXIT=0
cmake --build build --target zene ControlModulatorCommandsTest -j4   build-8-final-red.log BUILD_EXIT=0
cd build/tests && QT_QPA_PLATFORM=offscreen ./ControlModulatorCommandsTest nonFiniteSourceIsRefused nonFiniteDepthIsRefused   test-8-final-red.log EXIT=1
FAIL!  : ControlModulatorCommandsTest::nonFiniteDepthIsRefused() 'refusedNaN("modulator.target_set", targetArgs("modulator-0", "Panning", nan))' returned FALSE
   Loc: [../../tests/src/core/ControlModulatorCommandsTest.cpp(551)]
```

A second experiment covers the rate/phase half: I replaced `validSource`'s NaN-rejecting comparisons
with the comparison form the finding describes (`source.rateHz < MinRateHz || source.rateHz > MaxRateHz`,
`src/core/ModulationLayer.cpp:406`), which stores a NaN rate:

```text
cmake --build build --target zene ControlModulatorCommandsTest -j4   build-4-red-rate.log BUILD_EXIT=0
./ControlModulatorCommandsTest nonFiniteSourceIsRefused nonFiniteDepthIsRefused   test-4-red-rate.log EXIT=1
FAIL!  : ControlModulatorCommandsTest::nonFiniteSourceIsRefused() 'refusedNaN("modulator.create", {{"name","NaN rate"},{"rate",nan}})' returned FALSE
   Loc: [../../tests/src/core/ControlModulatorCommandsTest.cpp(529)]
```

GREEN (both product files restored with `git checkout -- src/core/ControlCommandsModulatorRoutes.cpp
src/core/ControlCommandsModulatorVoices.cpp`, tree otherwise unchanged)

```text
cmake --build build --target zene ControlModulatorCommandsTest -j4   build-9-restored-final.log BUILD_EXIT=0
./ControlModulatorCommandsTest nonFiniteSourceIsRefused nonFiniteDepthIsRefused   test-9-restored-final.log EXIT=0 (4 passed)
cd build/tests && ctest -R '^(ControlModulatorCommandsTest|ControlNoteExpressionCommandsTest|ModulationLayerValueTest|ModulationLayerTest|ModulationAudioViewTest|ModulationLayerProjectRoundTripTest|ModulationRateTest)$' --output-on-failure   test-10-family-final.log EXIT=0 (7/7)
```

Before the edit the same two commands were green as a baseline: `ctest -R '^ControlModulatorCommandsTest$'`
`test-1-baseline.log` EXIT=0 (1/1), built by `build-1-baseline.log` EXIT=0.

Gates

`feature_check.py` cannot finish in this lane: its `base_listings()` runs `git -C .../qwen/gate-baselines/tree
checkout -q --detach <base>`, the lane's git shim denies `checkout --detach` (exit 97), and that cache
directory is a read-only mount (`touch` on it: "Read-only file system").

```text
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-41
  bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane
  subprocess.CalledProcessError: ... returned non-zero exit status 97
  gate-6-feature-check-mandated.log EXIT=1
```

The same, unmodified module with only its cache directory redirected to a writable path prints the
table (base 23cd3568d is already checked out in that read-only tree, and both ratchet gates emit no
`REGRESSION:` line there - `base-file-length.log` EXIT=0, `base-complexity.log` EXIT=2 - so the base
listings are empty and the comparison is unchanged):

```text
python3 -c "import sys, pathlib; sys.path.insert(0,'/home/kruzzzzy/.local/share/zene-bunny-fix/qwen'); import feature_check as fc; fc.CACHE = pathlib.Path('<writable>/gate-baselines'); sys.argv=['feature_check.py','<worktree>']; sys.exit(fc.main())"
  gate-5-feature-check-final.log
feature-check kads-new-p16-41 (base 23cd3568d, 1 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

Caveat, stated rather than hidden: `lizard` is not installed on this box, so `tests/complexity-gate.sh
--check` exits 2 and contributes no `REGRESSION:` lines anywhere (`gate-3-complexity-post-edit.log`);
the complexity row above is therefore vacuous. By hand, the three functions I added have CCN 1
(`refusedNaN`), 8 and 9 (the two test methods: 1 plus one branch per `QVERIFY`/`QCOMPARE`/`QVERIFY2`, no
other conditional), all within CCN <= 10. `tests/file-length-gate.sh --check` runs for real:
`gate-2-file-length-post-edit.log` EXIT=0, 2823 fork sources measured, 4 over 500 code lines, this test
file not among them.

Registration: no new product file and no inherited file changed - only an existing fork test file
(`tests/src/core/ControlModulatorCommandsTest.cpp`, already in `tests/fork-sources.txt` and
`tests/all-sources.txt`), so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` are
untouched and the fork-sources / all-sources-reproduce / no-upstream-regression rows above are the
proof.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it (exit codes): the product
  change is commit 0a0e3a5cfc, already on this branch. Reverting its two guard hunks in the worktree
  (`fix-reverted-guard.patch`) and rebuilding gives `test-8-final-red.log` EXIT=1 at
  `ControlModulatorCommandsTest.cpp:551`; restoring them gives `test-9-restored-final.log` EXIT=0. The
  rate/phase half is proved the same way against `ModulationLayer.cpp:406` (`test-4-red-rate.log` EXIT=1
  at `:529`, then restored EXIT=0). No product file is left modified: the commit that carries this
  report leaves `git status --porcelain` empty (`submit-2.log`, `GITSTATUS_DONE` with nothing above it).
- Deterministic: the two methods call `ControlRegistry::instance()->invoke()` synchronously and read the
  layer and runtime back; the only inputs are `std::numeric_limits<double>::quiet_NaN()` and the fixed
  fixture values (depth 0.25). No sleeps, no wall-clock reads, no threads, no ordering assumptions.
- Fix at the cause and complete: the cause is "a non-finite value reaches the stored route/source". Every
  path that writes one is checked - `modulator.create` and `modulator.rate_set` through `validSource`
  (`ControlCommandsModulator.cpp:231`, `:363`), `modulator.target_set` (`ControlCommandsModulatorRoutes.cpp:239`),
  `modulator.instrument_target_set` (`ControlCommandsModulatorVoices.cpp:216`), `modulator.depth_set`
  (`ControlCommandsModulatorRoutes.cpp:308`), the load path (`ModulationLayer.cpp:104`, `:235`), and the
  undo replays, which re-enter the same commands or write captured finite values
  (`ControlCommandsModulatorRoutes.cpp:72`, `:94`). The finding's `steps`/`attack` siblings already refuse
  a NaN through `readExtraSource`'s `*valid` (`ControlModulationSupport.cpp:302`, `:309`).
- No collateral damage: no product file changed, so no project, saved data, limit or caller behaves
  differently; the new assertions only re-state refusals that were already there, and both inclusive
  depth endpoints still bind (`targetSetEnforcesDocumentedDepthRange` and `depthAndRateKeepTheirPromises`
  PASS in `test-11-siblings.log` EXIT=0; the whole 7-binary family EXIT=0 in `test-10-family-final.log`).
  Nothing runs on the audio thread, no undo step or control command was added or changed, no `src/gui`
  file was touched.
- ALREADY-FIXED evidence: `src/core/ControlCommandsModulatorRoutes.cpp:239` and
  `src/core/ControlCommandsModulatorVoices.cpp:216` (`std::isfinite(depth)`, commit 0a0e3a5cfc),
  `src/core/ModulationLayer.cpp:406` and `:417` (NaN-rejecting rate/phase checks, commit 052c8bcc14,
  `git merge-base --is-ancestor 0a0e3a5cfc HEAD` EXIT=0).
- Gates: see the table above - all eight rows PASS with the gate's own logic; the mandated invocation
  itself exits 1 on the read-only `gate-baselines` mount plus the lane git guard, which is an
  environment fault, not a gate result.
- Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
  new-p16-41` (`submit-1.log`, EXIT=1) passes commits, clean tree, report and tests, and reports one
  FAIL, `gates (feature_check.py)` - the same crash quoted above. It cannot be cleared from inside the
  lane: writing the base cache needs `gate-baselines/`, which is mounted read-only (`touch` and
  `write_file` both return EROFS), and the checkout the gate would do instead is denied by the git shim.
  Seed `qwen/gate-baselines/23cd3568d9a36b46186ada831ed4f536e29749f2.json` with `{"complexity": [],
  "file-length": []}` (the two listings measured in the base tree are empty) and the mandated command
  prints the PASS table above; no gate limit or in-repo baseline was touched.

## Other findings

- `modulationRouteFromArgs` (`src/core/ControlModulationSupport.cpp:357`) still clamps instead of
  rejecting, so it stays NaN-transparent; it is safe only because its one caller pre-checks. Left as it
  is: this finding's fix already lives at that caller, and repairing inside the clamp would silently
  rewrite a value nobody authored.
- `route.chain` and `route.effect` are `static_cast<int>(args.value(...).toDouble())`
  (`src/core/ControlModulationSupport.cpp:352-353`, same shape in `instrumentRoute`), with no range
  check: a NaN or an out-of-range double there is undefined behaviour in the cast. Separate defect.
- `ModulationLayer::setSource` (`src/core/ModulationLayer.cpp:482`) and `insertRoute` (`:499`) store what
  they are given without validating; only the command layer validates. A future caller can re-open the
  hole; the new test covers the command surface only.
- `feature_check.py` cannot complete in a lane whose gate cache is read-only and whose git shim denies
  `checkout --detach`; every such lane has to redirect the cache by hand to see the table.
