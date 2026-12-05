# Train 62 file length: 3145

The branch added regression cases to ExportWavDitherTest.cpp (524) and exceeded the 500-code-line ratchet. Move those cases into a registered companion header included after the fixture; the Qt slots and all assertions remain intact.

- `bash tests/file-length-gate.sh --check` before: FAIL, new file over 500 lines.
- `bash tests/file-length-gate.sh --check` after: PASS, no regressions.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny cmake --build build --target zene ExportWavDitherTest -j12`: passed.
- From `build/tests`, `ctest -R '^(FileLengthGate|ExportWavDitherTest)$' --output-on-failure`: 2/2 passed.
- `bash tests/no-upstream-regression-gate.sh` and `bash tests/evidence-gate.sh`: both passed.
