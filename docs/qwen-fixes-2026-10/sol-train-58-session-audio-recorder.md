# Train 58 session audio recorder

The new-p15-192 zero-span change treated an unusable positive-duration rate as a
known zero target and discarded recorded frames. Frame conversion now reports
whether a target is representable independently of its numeric value. True zero
spans and positive spans that round to zero remain known and empty; a positive
span with an unusable rate keeps the recorded frames. The added test covers both
zero cases, and the existing invalid-rate test covers the original regression.

- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny cmake --build build --target zene SessionAudioRecorderTest -j12`: passed before and after the change.
- From build/tests, `ctest -R '^SessionAudioRecorderTest$' --output-on-failure --no-tests=error`: failed before (`anUnusableFramesPerTickNamesNoTakeLength`, null take), passed after (1/1).
- `bash tests/no-upstream-regression-gate.sh` and `bash tests/evidence-gate.sh`: passed.
- From build/tests, `ctest -R '^FileLengthGate$' --output-on-failure --no-tests=error`: passed (1/1).
