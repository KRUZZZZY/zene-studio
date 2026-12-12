# Train 69 arranger file-length repair

The new-p9-31 last-tick zoom test raised `ArrangerTimelineTestParts1.h` to 504 code lines. Its complete definition was moved unchanged to a fifth included fixture part, registered in `tests/fork-sources.txt`; no test or gate was loosened.

- `bash tests/file-length-gate.sh` before the split: exit 1, `new file over 500 lines: tests/src/gui/ArrangerTimelineTestParts1.h (504)`.
- `ctest -R '^FileLengthGate$' --output-on-failure` from `build/tests` after the split: exit 0, 1/1 passed.
- `bash tests/no-upstream-regression-gate.sh` and `bash tests/evidence-gate.sh`: exit 0 each.
- `CCACHE_DISABLE=1 cmake --build build --target zene ArrangerTimelineTest -j12`: exit 0 (default ccache location is read-only).
- `ctest -R '^(FileLengthGate|ArrangerTimelineTest)$' --output-on-failure` from `build/tests`: exit 0, 2/2 passed.
