# Train 63 launcher file-length repair

The launcher scrolling change raised `src/gui/SessionGridView.cpp` to 513 code lines. Move its existing menu presentation methods unchanged to `SessionGridMenus.cpp`, which already owns the launcher menu implementation. Both files are already registered in `tests/fork-sources.txt`. The unrelated CommandMetadata violation is fixed by incorporating the previously verified repair `repair-1796366023210854784` unchanged.

- Before: `bash tests/file-length-gate.sh --check` failed, reporting SessionGridView.cpp (513) and CommandMetadata.cpp (516).
- After moving the menu methods alone: the same gate reported only CommandMetadata.cpp (516).
- After incorporating the pending repair: `ctest -R '^FileLengthGate$' --output-on-failure` from `build/tests` passed (1/1).
- `bash tests/no-upstream-regression-gate.sh`: passed (3500 changed paths declared).
- `bash tests/evidence-gate.sh`: passed (14863 files scanned, 0 refused).
