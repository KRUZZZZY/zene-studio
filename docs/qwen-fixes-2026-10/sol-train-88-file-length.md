# Train 88 file length repair

At `0ac685b38ce136d6e99af9095ad8c99002f192dc`, `bash tests/file-length-gate.sh --check` failed with three regressions.

- The additive selection fix (new-p8-39) took `src/core/ControlCommandsNoteShape.cpp` to 501 code lines. Remove the unused ClipLinks and Engine includes. The selection algorithm stays intact.
- The clone settings test (new-p20-69) took `tests/src/core/ClipSerialisationTest.cpp` to 553. Keep the three MIDI step slots in place and define them in `ClipSerialisationTestSteps.h`.
- The articulation and arpeggio cases (new-p14-401 and new-p22-43) took `tests/src/core/NotePlaybackTestParts2.h` to 568. Move the four articulation definitions to `NotePlaybackTestArticulations.h` included by `NotePlaybackTest.cpp`.

Both companion headers are registered in `tests/all-sources.txt` and `tests/fork-sources.txt` so the same gates measure them. All seven bodies match the originals after accounting for indentation and class qualification.

## Verification

- `cmake -S . -B build` passed through the repair guard.
- `bash tests/file-length-gate.sh --check` passed after the split with 3,190 sources and no regressions.
- `bash tests/fork-sources-gate.sh`, `bash tests/no-upstream-regression-gate.sh` and `bash tests/evidence-gate.sh` passed.
- `cmake --build build --target zene NotePlaybackTest ClipSerialisationTest NoteShapeValidationTest NoteEditingCommandsTest -j12` hit a read-only default cache. `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny cmake --build build --target zene NotePlaybackTest ClipSerialisationTest NoteShapeValidationTest NoteEditingCommandsTest -j12` passed.
- From `build/tests`, `ctest -R '^(FileLengthGate|NotePlaybackTest|ClipSerialisationTest|NoteShapeValidationTest|NoteEditingCommandsTest)$' --output-on-failure --no-tests=error` passed the gate and clip suite. The three GUI executables aborted at startup. Running `gdb -batch -ex run -ex bt ./$t` for each of NotePlaybackTest, NoteEditingCommandsTest and NoteShapeValidationTest showed Qt failing in `QGuiApplicationPrivate::createPlatformIntegration`.
- From the same directory, `QT_QPA_PLATFORM=offscreen ctest -R '^(FileLengthGate|NotePlaybackTest|ClipSerialisationTest|NoteShapeValidationTest|NoteEditingCommandsTest)$' --output-on-failure --no-tests=error` passed all five checks.
