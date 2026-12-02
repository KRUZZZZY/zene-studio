# Train 58 MIDI export test length

The new-p21-244 branch adds the missing-pattern export regression to MidiExportTest.cpp,
bringing it to 523 code lines and failing the existing 500-line ratchet. The scoped
POSIX file-size limit fixture is now in FileSizeLimitTestSupport.h, registered in both
source inventories. The tests and the exporter are unchanged.

In this checkout, `ctest -R '^FileLengthGate$' --output-on-failure --no-tests=error`
from build/tests failed before the extraction (523 lines) and passed afterwards (1/1).

- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny cmake --build build --target zene MidiExportTest -j12`: passed.
- From build/tests, `ctest -R '^(MidiExportTest|FileLengthGate)$' --output-on-failure --no-tests=error`: 2/2 passed.
- `bash tests/no-upstream-regression-gate.sh`: passed.
- `bash tests/evidence-gate.sh`: passed.
