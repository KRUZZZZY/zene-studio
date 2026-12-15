FIXED

# Cluster new-p9-117: the LFO waveform model allowed the `Count` sentinel

One finding, one real defect, one product line changed
(`src/core/EnvelopeAndLfoParameters.cpp:130-131`) and two regression tests in the
existing test file for the area.

## The finding, and why it is REAL

`LfoShape` numbers six waveforms from zero and ends with the `Count` sentinel
(`include/EnvelopeAndLfoParameters.h:118-127`): SineWave 0, TriangleWave 1,
SawWave 2, SquareWave 3, UserDefinedWave 4, RandomWave 5, `Count` 6. The model's
maximum was the number of shapes, not the last shape:

```cpp
// before, src/core/EnvelopeAndLfoParameters.cpp:128
m_lfoWaveModel( static_cast<int>(LfoShape::SineWave), 0, NumLfoShapes, this, tr( "LFO wave shape" ) ),
```

with `constexpr static auto NumLfoShapes = static_cast<std::size_t>(LfoShape::Count);`
(`include/EnvelopeAndLfoParameters.h:336`), i.e. 6.

An `IntModel`'s range is inclusive: `AutomatableModel::fittedValue()` clamps into
`[minValue, maxValue]` (`src/core/AutomatableModel.cpp:637-650`, the clamp at
`:639`) and both the constructor (`:159`) and `setValue()` (`:533`) go through
it. So 6 was a value the model held, not a value it refused. The renderer has no
case for it and draws it as a sine wave:

```cpp
// src/core/EnvelopeAndLfoParameters.cpp:247, 271-274
switch( static_cast<LfoShape>(m_lfoWaveModel.value()) )
{
	...
	case LfoShape::SineWave:
	default:
		shape_sample = Oscillator::sinSample( phase );
```

The GUI graph paints the same fallback (`src/gui/instrument/LfoGraph.cpp:79`,
`:107-113`). Nothing on the button group can produce 6 - it has exactly the six
real shapes in enum order (`src/gui/instrument/EnvelopeAndLfoView.cpp:152-158`,
model bound at `:221`) - so the only ways in are the project file
(`m_lfoWaveModel.loadSettings( _this, "lshp" )`,
`src/core/EnvelopeAndLfoParameters.cpp:467`) and any writer of the model
(automation, a controller): both land on the same clamp. A saved or automated
`Count` therefore selected a wave nobody chose and nothing showed.

## The fix

```cpp
// src/core/EnvelopeAndLfoParameters.cpp:128-131
// The shapes are numbered from zero, so the last waveform is Count - 1.
// Count itself is a sentinel, not a waveform: the model must not accept it.
m_lfoWaveModel( static_cast<int>(LfoShape::SineWave), 0,
		static_cast<int>(NumLfoShapes) - 1, this, tr( "LFO wave shape" ) ),
```

`NumLfoShapes` keeps its meaning (the number of shapes) and its only use is this
maximum. The header is not touched, so no other target needed a rebuild beyond
the ones listed below (`zene` links the changed object).

## Callers and siblings checked

- `NumLfoShapes` has exactly two occurrences in the tree: its definition
  (`include/EnvelopeAndLfoParameters.h:336`) and this maximum. No other call site.
- The value's only readers are the shape switch
  (`src/core/EnvelopeAndLfoParameters.cpp:247`), the graph painter
  (`src/gui/instrument/LfoGraph.cpp:79`) and the user-wave test in the GUI
  (`src/gui/instrument/EnvelopeAndLfoView.cpp:274`); each keeps its `default`
  fallback - after the fix that fallback is unreachable through the model and is
  left alone, so nothing else changes.
- The seven writers of the model: the constructor default, `loadSettings()`
  (`:467`), the two GUI drop paths
  (`src/gui/instrument/EnvelopeAndLfoView.cpp:249`, `:263`, both
  `UserDefinedWave`), the button group (`:221`, indices 0..5), and every
  automation/controller write, which all pass through
  `AutomatableModel::fittedValue()`. No control command for the LFO wave exists
  (`getLfoWaveModel()` is read-only outside the class and its GUI friend), so
  there is no second path into the value that needs the same bound.
- Saved data: no `.mmp`/`.xpf` fixture or preset in the tree stores `lshp="6"`
  (a search for it returns no project or preset file); the fixtures use 0 and 1
  (`tests/emptyproject.mmp:13`, `tests/data/agent-control-fixture.mmp:17`), the
  presets that set it use 4 and below
  (`data/presets/Xpressive/Rubber Bass.xpf`). Shapes 0..5 are unchanged, which
  the new test asserts one by one.

## Test matrix

| Path | Case | Where |
| --- | --- | --- |
| normal | every real shape 0..5 loads and stays | `theSentinelShapeIsNotKeptInTheModel` (first loop) |
| failure | the `Count` sentinel is refused by the model's range | `theLfoWaveModelRangeEndsAtTheLastShape` |
| failure | a saved `lshp=6` does not stay in the model | `theSentinelShapeIsNotKeptInTheModel` |
| exhaustion | the range ends exactly at the last shape (`maxValue() == RandomWave`) | `theLfoWaveModelRangeEndsAtTheLastShape` |
| reconfiguration | a model loaded shape after shape keeps reporting the loaded shape (0..5 loop, then the sentinel) | `theSentinelShapeIsNotKeptInTheModel` |
| audio thread | no render path is touched: the change is a model range in the constructor, and the two tests only set/read the model on the test thread; `fillLfoLevel()`/`lfoShapeSample()` still run in the other 15 tests of the file, all green | `EnvelopeAndLfoParametersTest` |
| platform | no new API: `IntModel`, `static_cast`, `QCOMPARE`/`QVERIFY2` only, so Qt 5.15/MSVC see the same code | whole diff |

The tests are deterministic: no sleeps, no threads, no clock. They inject
values through `loadSettings()` (the project-file path the finding names) and
read the model's declared range.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-117.r1/logs`.
Every command below was run in the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-117`;
`ctest` was run in `build/tests`.

RED (test in place, product unchanged):

- `cmake --build build --target EnvelopeAndLfoParametersTest -j4 > LOGS/01-build-red.log 2>&1` EXIT=**0**
- `ctest -R '^EnvelopeAndLfoParametersTest$' --output-on-failure > LOGS/02-test-red.log 2>&1` EXIT=**8** -
  `FAIL! theLfoWaveModelRangeEndsAtTheLastShape 'wave.maxValue() == lastShape' returned FALSE`;
  `FAIL! theSentinelShapeIsNotKeptInTheModel 'parameters.getLfoWaveModel().value() != sentinel' returned FALSE`;
  `Totals: 15 passed, 2 failed, 0 skipped`

GREEN (fix in place):

- `cmake --build build --target EnvelopeAndLfoParametersTest zene -j4 > LOGS/03-build-green.log 2>&1` EXIT=**0**
- `ctest -R '^EnvelopeAndLfoParametersTest$' --output-on-failure > LOGS/04-test-green.log 2>&1` EXIT=**0**

Test family:

- `cmake --build build --target LfoGraphTest ModulationLayerTest EnvelopeGraphTest -j4 > LOGS/05-build-family.log 2>&1` EXIT=**0**
- `ctest -R 'Lfo|Envelope' --output-on-failure > LOGS/06-test-family.log 2>&1` EXIT=**8** - five of the eight
  matched tests had no executable in this tree yet (`LfoControllerUserWaveTest`, `ClipGainEnvelopeTest`,
  `SamplerEnvelopeTest`, `SfzFlexEnvelopeZeroStageTest`, `DelayLfoAutomationTest` were `Not Run`, not failing);
  the three that ran passed. Their binaries were then built.
- `cmake --build build --target LfoControllerUserWaveTest ClipGainEnvelopeTest SamplerEnvelopeTest SfzFlexEnvelopeZeroStageTest DelayLfoAutomationTest -j4 > LOGS/07-build-family2.log 2>&1` EXIT=**0**
- `ctest -R 'Lfo|Envelope' --output-on-failure > LOGS/08-test-family-all.log 2>&1` EXIT=**0** -
  `100% tests passed out of 8`: EnvelopeAndLfoParametersTest, LfoGraphTest, EnvelopeGraphTest,
  LfoControllerUserWaveTest, ClipGainEnvelopeTest, SamplerEnvelopeTest, SfzFlexEnvelopeZeroStageTest,
  DelayLfoAutomationTest.

Step 4b, run as one script so every exit code is recorded unpiped
(`LOGS/proof-4b.sh` -> `LOGS/14-proof-4b.log`):

```
diff_exit=0                 # git diff -- src/core/EnvelopeAndLfoParameters.cpp > LOGS/fix.patch
revert_exit=0               # git apply -R LOGS/fix.patch
reverted_build_exit=0       # cmake --build build --target EnvelopeAndLfoParametersTest -j4 > LOGS/15-build-reverted.log
reverted_test_exit=8        # ctest -R '^EnvelopeAndLfoParametersTest$' > LOGS/16-test-reverted.log
restore_exit=0              # git apply LOGS/fix.patch
restored_build_exit=0       # cmake --build build --target EnvelopeAndLfoParametersTest zene -j4 > LOGS/17-build-restored.log
restored_test_exit=0        # ctest -R '^EnvelopeAndLfoParametersTest$' > LOGS/18-test-restored.log
```

`LOGS/16-test-reverted.log` shows both new tests failing (exit 8, `Totals: 15
passed, 2 failed`); `LOGS/18-test-restored.log` shows the same test passing
(exit 0). The test therefore fails without the product change and passes with it.
The earlier cycle through the same steps is `LOGS/09-build-reverted.log` (EXIT=0),
`LOGS/10-test-reverted.log` (EXIT=8), `LOGS/11-build-restored.log` (EXIT=0),
`LOGS/12-test-restored.log` (EXIT=0).

Gates:

- `FEATURE_CHECK_LOG_DIR=LOGS/gate python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/13-gate.log 2>&1` EXIT=**0** - `RESULT: PASS`, every row PASS
  (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`,
  `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item in your files").

Registration: the product file is an inherited file and is listed in
`tests/upstream-modifications.txt`; this change adds one line for cluster
new-p9-117 with its reason, at the end of the file, which still ends with a
newline. The test file is a fork file already listed in `tests/fork-sources.txt`
(`tests/src/core/EnvelopeAndLfoParametersTest.cpp`, line 2908).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Yes, both ways. `git apply -R LOGS/fix.patch` EXIT=0, rebuild EXIT=0,
  `ctest` EXIT=**8** with exactly the two new tests failing
  (`LOGS/14-proof-4b.log`, `LOGS/16-test-reverted.log`); `git apply LOGS/fix.patch`
  EXIT=0, rebuild EXIT=0, `ctest` EXIT=**0** (`LOGS/18-test-restored.log`). The
  same cycle run once before that is in `LOGS/09`-`12`.
- **Deterministic.** No wall-clock timing, sleep, thread or race. The tests build
  one `EnvelopeAndLfoParameters` on the test thread, drive the value through
  `loadSettings()` with the literal `lshp` attribute (the project-file path the
  finding names), and compare `minValue()`, `maxValue()` and `value()` - the
  clamp itself is the injected value rather than a clock or a schedule.
- **At the cause and complete.** The cause is the model maximum, and that is what
  changed (`src/core/EnvelopeAndLfoParameters.cpp:130-131`). Every caller and
  sibling was listed above: one definition of `NumLfoShapes` (single use), three
  readers (all keep their fallback), and every writer funnels through
  `AutomatableModel::fittedValue()`. No control command, no GUI code, no header
  changed, so no sibling command and no second path into the value exists.
- **No collateral damage.** Old projects load exactly as before for every real
  shape: the test loads 0..5 and compares each one, and no project or preset in
  the tree stores 6. The bound is the model's existing range, replaced, not an
  extra check, so no other caller is newly rejected: 5 (RandomWave) is still
  accepted and is what an out-of-range write now lands on. The one behaviour
  that changes is the invalid value 6, which used to render as a sine wave and
  now clamps to the last real shape; no shipped writer produces it (the save
  path writes the model value, the GUI writes 0..5).
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED, and
  the code above (`:128` before, `AutomatableModel.cpp:639`,
  `EnvelopeAndLfoParameters.cpp:271-274`) is the evidence that it was real.
- **Realtime.** Nothing added runs on the audio thread: the diff is a constant
  in a constructor's initialiser list. No allocation, free, lock, wait, I/O or
  signal was added anywhere, and `lfoShapeSample()`/`fillLfoLevel()` are
  unchanged. The 15 pre-existing tests of the file, several of which drive
  `fillLevel()` on a render-shaped path, all pass.
- **Undo and commands.** No command was added or changed
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json` untouched), and
  the fix does not touch undo: a value set through the model is still one model
  change, exactly as before.
- **Qt 5.15 / MSVC / macOS portability.** The diff is a `static_cast<int>` and a
  subtraction on an existing constant; the tests use `QCOMPARE`/`QVERIFY2` and
  the file's existing helpers. No Qt-6-only API, no windows.h name, no
  `std::filesystem`.
- **Completeness through the real paths.** Project load: `lshp=6` clamps
  (`theSentinelShapeIsNotKeptInTheModel`). Save round trip: the model now holds
  only 0..5, so `saveSettings` writes a real shape. Automation/controller: the
  same `fittedValue()` clamp. GUI: the button group offers exactly 0..5, and the
  graph reads the clamped model. The edge cases tried are the sentinel itself,
  every real shape (no over-rejection) and a load after another load (the
  reconfiguration case in the loop).

## Other findings

- `src/core/EnvelopeAndLfoParameters.cpp:247` reads `m_lfoWaveModel.value()` from
  `lfoShapeSample()`, which `tests/rt-safety-scope.txt` lists as an audio-thread
  function, instead of reading a value from the published `AudioState` snapshot.
  That is a pre-existing data read on the render path, unrelated to this finding,
  and is not changed here.
