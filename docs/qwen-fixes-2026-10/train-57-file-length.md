# Train 57 file-length repair

The verified NoteEditingCommandsTest transport repair increased the existing test to 501 counted code lines. The test's `shape` helper now uses an unbraced single-statement loop, consistent with its existing one-line loops; its operations and assertions are unchanged. The test is already registered in `tests/fork-sources.txt`. This report records the repair and verification.

- `bash tests/file-length-gate.sh --check` before the edit: failed, reporting `tests/src/core/NoteEditingCommandsTest.cpp (501)` as a new file over 500 lines.
- `bash tests/file-length-gate.sh --check` after the edit: passed, no regressions.
- From `build/tests`, `ctest -R '^FileLengthGate$' --no-tests=error --output-on-failure`: 1/1 passed.
- `bash tests/no-upstream-regression-gate.sh`: passed.
- `bash tests/evidence-gate.sh`: passed, 0 refused.
- `cmake -S . -B build`: passed using the repair configure guard.
- `cmake --build build --target zene NoteEditingCommandsTest -j12`: failed because ccache reported `Read-only file system`; retry `CCACHE_DISABLE=1 cmake --build build --target zene NoteEditingCommandsTest -j12` passed.
- From `build/tests`, `ctest -R '^NoteEditingCommandsTest$' --no-tests=error --output-on-failure` aborted in Qt platform initialization in the headless shell (confirmed by `gdb -batch -ex run -ex bt build/tests/NoteEditingCommandsTest`); retry `QT_QPA_PLATFORM=offscreen ctest -R '^NoteEditingCommandsTest$' --no-tests=error --output-on-failure` passed 1/1.
