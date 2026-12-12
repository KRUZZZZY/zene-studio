FIXED

cluster new-p23-50-port: FIXED

Decision: REAL. `modulationRouteFromArgs` read the rack address with unchecked narrowing casts
(pre-fix `src/core/ControlModulationSupport.cpp:354-355`, now `:374-375`):
`route.chain = static_cast<int>(args.value("chain").toDouble())` and the same for `effect`.
Three defects in those two lines, each seen in this session's RED run (`test-9-red.log`, EXIT=4):

- a fraction truncates silently: `chainIndexFrom(0.5)` returned 0, so a fractional index binds
  chain 0, an address nobody authored;
- a whole double past the int range is undefined behaviour in the cast: `INT_MAX + 1` read back
  as -2147483648 on this x86-64 build;
- nothing at the surface distinguished the index errors: `chain = -1` was refused only as
  "'Gain' does not resolve to a parameter: chain -1 is not a chain index", and the declared
  schema for `chain`/`effect` was the unbounded `integerProperty()` (`ControlVocabulary.cpp:85`),
  so a value like `1e300` passed `ControlSchema`'s whole-number check
  (`src/core/ControlSchema.cpp:50-53`, `floor(v) == v` holds for `1e300`) and reached the cast.
  The same defect was noted as a separate finding in
  `docs/qwen-fixes-2026-10/cluster-new-p16-41.md:215-217`.

## The fix (smallest change at the cause, mirroring the rack siblings)

- `src/core/ControlModulationSupport.cpp:60` `rackIndexFromDouble(double)`: returns -1 - the
  value no valid chain/effect index can be - unless the number is finite, whole
  (`std::floor(number) == number`) and inside the int range; only then is the cast performed.
  Same guard shape as `chainArg` (`src/core/ControlCommandsRack.cpp:67-80`) and `intArg`
  (`src/core/ControlCommandsRackMacros.cpp:75-88`). Used for both fields at `:374-375`.
  An absent argument still reads through `toDouble()` as 0, its documented default (the
  `chain` argument is not in `modulator.target_set`'s required list), so no existing caller
  that omits it changes behaviour.
- `include/ControlModulationSupport.h:67-69`: the declaration now states that contract;
  no signature changed.
- `src/core/ControlCommandsModulatorRoutes.cpp:153-158`: `chain`/`effect` in `routeSchema(true)`
  are `integerProperty(std::numeric_limits<int>::lowest(), std::numeric_limits<int>::max())`,
  the bound `rack.macro_target_add` declares (`src/core/ControlCommandsRackMacros.cpp:260-263`),
  so an out-of-int double is refused by the schema validator before the handler
  (`src/core/ControlRegistry.cpp:255`).
- `src/core/ControlCommandsModulatorRoutes.cpp:192-196` (`refusedRoute`): a negative chain or
  effect - including the -1 sentinel above - is refused at the bind as `InvalidArgs`
  "'chain' and 'effect' must be non-negative indices", instead of falling through to the
  resolver's parameter message.

Callers and siblings checked: `modulationRouteFromArgs` has exactly one product caller, the
`modulator.target_set` handler above (`src/core/ControlCommandsModulatorRoutes.cpp:261`;
grep for the name finds no other call site). The instrument sibling
`instrumentRoute` (`src/core/ControlCommandsModulatorVoices.cpp:187-196`) parses no chain/effect
at all (`channel = -1`, addressed by track), so there is nothing to range-check there.
In-int-but-absent indices (e.g. `INT_MAX`, or a chain past the rack) still pass through the
parse unchanged and are refused by the existing resolver bounds at
`src/core/RackMacros.cpp:48-83` (`effectOfTarget`). The GUI caller
(`src/gui/ModulatorPanel.cpp:464-466`) passes `chain` 0 and an in-range `effect` int and is
unaffected. Note the checked read is deliberately not `QJsonValue::toInt(-1)`: Qt documents
`toInt` returning the default only for a non-double or a non-whole value
(https://doc.qt.io/qt-6/qjsonvalue.html#toInt), so a whole `1e300` would still be narrowed
inside Qt.

## Regression tests (`tests/src/core/ControlModulatorCommandsTest.cpp`)

- `:646` `fractionalOrNonFiniteIndicesReadAsMinusOne` - direct function: valid chain preserved,
  `0.5`/`1.5` fractions, a NaN chain and an infinite effect all read as -1.
- `:658` `indicesPastTheIntRangeReadAsMinusOne` - `INT_MAX + 1` and `-1e300` read as -1; both
  int endpoints pass through unchanged.
- `:673` `negativeAndHugeIndicesAreRefusedAtBind` - through the registry: `chain = -1` is
  `InvalidArgs` with the non-negative message, `effect = 1e300` is `InvalidArgs` with the
  schema maximum, no route is stored, and a valid bind still works afterwards.
- `:699` `targetSetIndicesAreSchemaBoundedToInt` - the declared `minimum`/`maximum` of both
  arguments are exactly the int range (the same assertion shape as
  `RackMacrosTest::integerIndexArgumentsAreBoundedToInt`).

## RED / GREEN and the 4b reversal proof (all commands run this session, unpiped)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-50-port.r2/logs`.
Numbered logs 1-8 in that folder predate this session and are not claimed here.

```text
RED (test written first, product untouched):
cmake --build build --target ControlModulatorCommandsTest -j4     build-9-red.log        EXIT=0
QT_QPA_PLATFORM=offscreen ./ControlModulatorCommandsTest <4 new>  test-9-red.log         EXIT=4
  FAIL fractionalOrNonFiniteIndicesReadAsMinusOne: chainIndexFrom(0.5) actual 0, expected -1 (:649)
  FAIL indicesPastTheIntRangeReadAsMinusOne: chainIndexFrom(aboveInt) actual -2147483648, expected -1 (:661)
  FAIL negativeAndHugeIndicesAreRefusedAtBind: message was "...chain -1 is not a chain index" (:681)
  FAIL targetSetIndicesAreSchemaBoundedToInt: minimum actual 0, expected -2147483648 (:709)

GREEN:
cmake --build build --target zene ControlModulatorCommandsTest -j4  build-10-green.log  EXIT=0
QT_QPA_PLATFORM=offscreen ./ControlModulatorCommandsTest <4 new>     test-10-green.log   EXIT=0 (6 passed)

4b - product patch reversed, rebuilt, rerun, restored, rebuilt, rerun:
git diff -- include/ControlModulationSupport.h src/core/ControlModulationSupport.cpp \
  src/core/ControlCommandsModulatorRoutes.cpp > .../logs/fix.patch   DIFF_EXIT=0
git apply -R .../logs/fix.patch                                      REVERSE_EXIT=0
cmake --build build --target zene ControlModulatorCommandsTest ControlSuccessPathsTest -j4
                                                                        build-12-red4b.log   EXIT=0
QT_QPA_PLATFORM=offscreen ./ControlModulatorCommandsTest <4 new>     test-12-red4b.log  EXIT=4 (same 4 FAILs)
git apply .../logs/fix.patch                                         EXIT=0
cmake --build build --target zene ControlModulatorCommandsTest -j4  build-13-green4b.log EXIT=0
QT_QPA_PLATFORM=offscreen ./ControlModulatorCommandsTest <4 new>     test-14-green4b.log  EXIT=0 (6 passed)
```

Family: `ctest -R '^(ControlModulatorCommandsTest|ControlNoteExpressionCommandsTest|ModulationLayerValueTest|ModulationLayerTest|ModulationAudioViewTest|ModulationLayerProjectRoundTripTest|ModulationRateTest|RackMacrosTest)$'`
from `build/tests` - `test-15-family.log` EXIT=0, 8/8 passed. The wider first family run
(`test-12-family.log`, EXIT=8) included `ControlSuccessPathsTest`, which fails 3 cases on
unrelated filesystem writes (`controller.template_save` under
`~/Documents/Zene Studio/presets/controller-templates/`, `QDir().mkpath` failures); its
modulator case `modulatorTargetRemove` passed there and in the reversed tree
(`test-13-red-successpaths.log`, EXIT=1 with the same `controllerFeedbackTakeoverAndTemplates`
failure and no product change), so that failure is pre-existing on this branch and untouched
by this fix.

## Gates

```text
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   gates-9.log EXIT=0
feature-check kads-new-p23-50-port (base be86a89e2, 4 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Registration: no new product file and no inherited file changed - the three product files are
already in `tests/fork-sources.txt` (`include/ControlModulationSupport.h:1166`,
`src/core/ControlCommandsModulatorRoutes.cpp:1877`, `src/core/ControlModulationSupport.cpp:2041`)
and the test file in `tests/all-sources.txt:2994`; the gate rows above are the proof, and the
registration lists are untouched.

## Self-check

- **? The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** Yes, twice over: first RED before any product edit (`test-9-red.log` EXIT=4, four
  FAILs at `ControlModulatorCommandsTest.cpp:649,661,681,709`), GREEN after the fix
  (`test-10-green.log` EXIT=0), and again the mandated 4b reversal (reverse `EXIT=0`, rebuild
  EXIT=0, rerun `test-12-red4b.log` EXIT=4 with the same four FAILs; restore `EXIT=0`, rebuild
  EXIT=0, rerun `test-14-green4b.log` EXIT=0).
- **? The test is deterministic: no wall-clock timing, sleeps or races.** Yes. The methods call
  `modulationRouteFromArgs` directly and drive `modulator.target_set` synchronously through
  `ControlRegistry::invoke` (`modtest::run`, `tests/src/core/ModulationTestSupport.h:107`) on
  the shared rack fixture. Injected values only: `0.5`, `1.5`, `quiet_NaN()`, `infinity()`,
  `1e300`, `-1e300`, `INT_MAX + 1.0` as double, the int endpoints, `-1`, and `kDrivenChain`.
  No sleeps, timers, threads or ordering assumptions beyond the suite's own `init()`.
- **? The fix is at the cause and complete: every caller and sibling of what you changed was
  checked and stays consistent.** The cause is the unchecked narrowing cast in
  `modulationRouteFromArgs`; the checked read is fixed there (`rackIndexFromDouble`,
  `ControlModulationSupport.cpp:60`, used `:374-375`), its one caller is the `target_set`
  handler, which now also gets the bounded schema (`ControlCommandsModulatorRoutes.cpp:153-158`)
  and the bind-time negative check (`:192-196`) matching the rack siblings
  (`ControlCommandsRackMacros.cpp:75-88,260-263,290-295`; `ControlCommandsRack.cpp:67-80`).
  The instrument sibling parses no chain/effect (`ControlCommandsModulatorVoices.cpp:187-196`);
  in-range-but-absent indices keep the existing resolver refusal
  (`src/core/RackMacros.cpp:48-83`); the GUI caller passes in-range ints
  (`src/gui/ModulatorPanel.cpp:464-466`). No command id was added or removed, so the
  `ControlCommandsSnapshot` canary (which compares id sets) is unmoved, and no undo step,
  audio-thread code or persistence format changed.
- **? No collateral damage: old projects and saved data still load as before, and any limit or
  check you added does not hit other callers that legitimately exceed it.** No load/save path
  changed: project files store chain/effect as ints already written by the engine, and the
  loader (`ModulationLayer::readRoute`) is untouched. The new bounds are the int range itself -
  the widest values the fields can legitimately hold - and both int endpoints pass the parse
  unchanged (asserted at `:658`); an omitted `chain` still defaults to 0. The only behaviour
  changes are refusals where the old code truncated a fraction, narrowed past the int range
  (UB), or reported a negative index through the parameter message. The 8-test family passes
  (`test-15-family.log` EXIT=0), including `ModulationLayerProjectRoundTripTest`.
- **? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** Not applicable - the verdict is FIXED (REAL). The evidence is the
  RED output above: on the unmodified tree the fraction read as chain 0 and `INT_MAX + 1` read
  as -2147483648 (`test-9-red.log`).
- **? Sibling commands in the command files you changed - confirm each is consistent with your
  fix (or say why it is not affected).** The only command file changed is
  `src/core/ControlCommandsModulatorRoutes.cpp`, plus the shared parse in
  `src/core/ControlModulationSupport.cpp`. Per command: `modulator.target_set` is the fixed
  command. `modulator.depth_set` and `modulator.per_sample_set` take a route `target` index read
  with `toInt(-1)` and bounds-checked against the route count (NotFound), and no chain/effect
  argument - not affected. `modulator.target_remove` takes the same `target` index the same way;
  the chain/effect it captures come from an already-bound stored route and its replayed inverse
  re-enters `target_set`, whose new checks accept those in-range ints - not affected.
  `modulator.create`, `modulator.rate_set` and `modulator.get_state` handle the modulator/source
  only (no route address). `modulator.remove` addresses a modulator by id only.
  `modulator.instrument_target_set` is track-addressed (`instrumentRoute`,
  `src/core/ControlCommandsModulatorVoices.cpp:187-196`) and parses no chain/effect - not
  affected. `modulator.voice_set` writes `per_voice`/`trigger` (a trk-<n> id) only.
  `modulator.formula_set` writes a formula string and `modulator.trigger_set` a trk-<n> track id
  (`src/core/ControlCommandsModulatorTools.cpp:168-179`) - neither takes a chain/effect index.

## Other findings

- `ControlSuccessPathsTest` fails 3 cases on this branch independent of this change
  (`controller.template_save` cannot write under `~/Documents/Zene Studio/presets/...` and two
  `QDir().mkpath` failures; `test-12-family.log` EXIT=8, reproduced unchanged with the fix
  reversed in `test-13-red-successpaths.log`). Left untouched: unrelated to chain/effect.
- `modulationRouteFromArgs` still clamps `depth` (`src/core/ControlModulationSupport.cpp` after
  the chain/effect reads); safe only because its one caller pre-checks the depth range
  (`src/core/ControlCommandsModulatorRoutes.cpp:254-260`, cluster new-p16-41). Left as
  is, out of scope for this finding.
- Several other command files still narrow `args...toDouble()` to int without a range check
  (e.g. `src/core/ControlCommandsClipEdits.cpp:272`, `src/core/ControlCommandsTransport.cpp:283`);
  same defect class, different commands - not fixed here.
