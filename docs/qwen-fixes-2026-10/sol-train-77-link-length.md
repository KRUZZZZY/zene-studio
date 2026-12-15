# Train 77: new-p17-86 file-length repair

The branch's regression coverage grew `tests/src/core/ControlLinkCommandsTest.cpp` to 512 code lines. One existing slot definition moved unchanged into `tests/src/core/ControlLinkCommandsTestParts.h`; its declaration remains in the Qt test fixture, and the helper is registered in both source manifests. All assertions and branch behavior remain intact.

From this checkout:
- `cmake -S . -B build`: passed (train repair configure).
- From `build/tests`, `ctest -R '^FileLengthGate$' --output-on-failure`: before, failed at 512 code lines for `tests/src/core/ControlLinkCommandsTest.cpp`; after, passed (1/1).
- `bash tests/no-upstream-regression-gate.sh && bash tests/evidence-gate.sh`: both passed.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp cmake --build build --target zene ControlLinkCommandsTest -j12`: passed.
- From `build/tests`, `ctest -R '^(FileLengthGate|ControlLinkCommandsTest)$' --output-on-failure`: passed (2/2).
