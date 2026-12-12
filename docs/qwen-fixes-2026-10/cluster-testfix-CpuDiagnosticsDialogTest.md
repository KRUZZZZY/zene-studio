# CPU diagnostics test render isolation

The Dummy audio device and the test both rendered periods. Its direct callback could
consume the test's one-shot delay during a period whose starting tick was captured
before the test moved the transport. The test now stops and joins the device before
setting the position and rendering; its existing UI and command assertions are intact.
The other manual-render case in this fixture already stops the device.

- `cmake -S . -B build`: configured successfully with the repair guard.
- `CCACHE_DIR="$PWD/build/ccache" CCACHE_TEMPDIR="$PWD/build/ccache-tmp" cmake --build build --target zene CpuDiagnosticsDialogTest -j12`: passed before and after the edit.
- From `build/tests`, `ctest -R '^CpuDiagnosticsDialogTest$' --output-on-failure --repeat until-fail:30`: before the edit, failed on run 4 with tick 0 instead of 240; after the edit, all 30 runs passed.
- `bash tests/no-upstream-regression-gate.sh`: passed.
- `bash tests/evidence-gate.sh`: passed.
