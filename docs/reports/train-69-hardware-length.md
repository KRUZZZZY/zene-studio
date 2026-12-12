# Train 69 hardware fixture length

The new-p8-271 maximum channel overflow regression took HardwareIoTestParts2.h to 509 code lines. Its complete fixture method moved to a registered third part; all assertions and the product fix remain.

- `ctest -R '^FileLengthGate$' --output-on-failure` from build/tests before: failed, 509 lines.
- The same command after: passed, 1/1.

- `bash tests/no-upstream-regression-gate.sh`: passed.
- `bash tests/evidence-gate.sh`: passed.
- `cmake --build build --target zene HardwareIoTest -j12` (private ccache): passed.
- `QT_QPA_PLATFORM=offscreen ctest -R '^(HardwareIoTest|FileLengthGate)$' --output-on-failure` from build/tests: passed, 2/2.
