# RecordToolsTest train repair

The unarmed recording-time test relied on a recovery directory from the local configuration
that may not exist. It now uses a temporary working directory and checks the reported path.
The tap-table test used nonexistent channel ID 7, which the deleted-channel safeguard correctly
resets to input; it now creates a channel and checks its actual ID, then removes it.

Verification in the repair checkout:

- `cmake -S . -B build`: passed with the train configure guard.
- `CCACHE_DISABLE=1 cmake --build build --target zene RecordToolsTest -j12`: passed before and after the change; the first attempt without that environment failed because ccache's default location was read-only.
- From `build/tests`, `QT_QPA_PLATFORM=offscreen ctest -R '^RecordToolsTest$' --output-on-failure`: before, failed on the nonexistent channel and recovery directory; after, passed (1/1).
- `bash tests/no-upstream-regression-gate.sh`: passed.
- `bash tests/evidence-gate.sh`: passed (14,393 tracked files scanned).
