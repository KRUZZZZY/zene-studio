# Train 77: 4872 file-length repair

The branch's regression coverage grew `tests/src/core/ProjectToolsTest.cpp` to 505 code lines. One existing slot definition moved unchanged into `tests/src/core/ProjectToolsTestParts.h`; its declaration remains in the Qt test fixture, and the helper is registered in both source manifests. All assertions and branch behavior remain intact.

From this checkout:
- `cmake -S . -B build`: passed (train repair configure).
- From `build/tests`, `ctest -R '^FileLengthGate$' --output-on-failure`: before, failed at 505 code lines for `tests/src/core/ProjectToolsTest.cpp`; after, passed (1/1).
- `bash tests/no-upstream-regression-gate.sh && bash tests/evidence-gate.sh`: both passed.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp cmake --build build --target zene ProjectToolsTest -j12`: passed.
- From `build/tests`, `ctest -R '^(FileLengthGate|ProjectToolsTest)$' --output-on-failure`: the gate passed but Qt aborted before the test started without a display; `gdb -batch -ex run -ex bt ./ProjectToolsTest` located the abort in `QGuiApplicationPrivate::createPlatformIntegration`.
- From `build/tests`, `QT_QPA_PLATFORM=offscreen ctest -R '^(FileLengthGate|ProjectToolsTest)$' --output-on-failure`: passed (2/2).
