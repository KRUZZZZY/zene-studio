# Train 87 file length repair on 72b676dc43

Five test files gained 407 lines across the merged branches. The length
gate counted 515 code lines in ArrangeTools, 514 in BrowserCatalogQuery,
574 in HardwareIo, 522 in RecordingPass and 603 in MainWindow.
The train set aside repair-1797435543247806919 because its MIDI hunk
conflicted with the existing MidiReconnect repair. This delta leaves MIDI alone.

ArrangeToolsTest.cpp and HardwareIoTest.cpp include ArrangeToolsTestParts2.h
and HardwareIoTestRouting.h to continue the definitions from Parts1 and
Parts2 respectively. BrowserCatalogQueryTest.cpp, RecordingPassTest.cpp
and MainWindowTest.cpp retain their slot declarations and include the
corresponding TestParts.h for their moved bodies. Both all-sources.txt
and fork-sources.txt register the five headers for coverage by the gates.

## Verification

The guard configured the private build. Before and after the split I ran
the build and both CTest commands below, saving verbose suite output to
build/before.log and build/after.log respectively.

```sh
cmake -S . -B build
CCACHE_DIR="$PWD/build/ccache" cmake --build build --target zene ArrangeToolsTest BrowserCatalogQueryTest HardwareIoTest RecordingPassTest MainWindowTest -j12
(cd build/tests && QT_QPA_PLATFORM=offscreen ctest --no-tests=error -R '^(ArrangeToolsTest|BrowserCatalogQueryTest|HardwareIoTest|RecordingPassTest|MainWindowTest)$' --output-on-failure -V)
(cd build/tests && ctest --no-tests=error -R '^FileLengthGate$' --output-on-failure)
bash tests/file-length-gate.sh --check
```

The manifest recipe initially omitted the five untracked headers.
Marking them for addition made the recipe reproduce exactly.

```sh
git add -N tests/src/core/{ArrangeToolsTestParts2,BrowserCatalogQueryTestParts,HardwareIoTestRouting,RecordingPassTestParts}.h tests/src/gui/MainWindowTestParts.h
git diff HEAD --check
bash tests/fork-sources-gate.sh
bash tests/no-upstream-regression-gate.sh
bash tests/evidence-gate.sh
bash tests/unregistered-tests-gate.sh
bash tests/no-tautology-gate.sh
python3 - <<'PY'
from pathlib import Path
def passes(run):
    return [line.split('PASS   : ',1)[1] for line in Path('build/'+run+'.log').read_text().splitlines() if 'PASS   : ' in line]
before, after = passes('before'), passes('after')
assert before and before == after
print(len(before), 'identical passes in order')
PY
```

Both builds succeeded. All five suites passed before and after with
140 identical Qt Test passes in order. FileLengthGate failed before
and passed after. The standalone check measured 3,176 sources with
zero regressions. All other listed checks passed. No assertions,
exemptions or baselines changed.
