# Train 69 Link fixture length

The new-p20-59 malformed-beat regression grew ControlLinkCommandsTest.cpp to 534 code lines. Two fixture methods are now out-of-line in a registered part, with their slot declarations and assertions retained.

- `ctest -R '^FileLengthGate$' --output-on-failure` from build/tests before: failed, 534 lines.
- The same command after: passed, 1/1.

- `bash tests/no-upstream-regression-gate.sh`: passed.
- `bash tests/evidence-gate.sh`: passed.
- `cmake --build build --target zene ControlLinkCommandsTest -j12` (private ccache): passed.
- `ctest -R '^(ControlLinkCommandsTest|FileLengthGate)$' --output-on-failure` from build/tests: passed, 2/2.
