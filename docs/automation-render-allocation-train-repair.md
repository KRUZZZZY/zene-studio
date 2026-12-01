# Automation render allocation train repair

The overflow recovery test assumed its first buffer always included an automation tick. A prior case left the transport partway through a tick, so the warm-up could finish before any automation ran. The test now starts partway through a tick and warms for more than one tick's worth of frames, retaining all value, overflow, allocation and recovery assertions.

Files: `tests/src/core/AutomationRenderAllocationTest.cpp` (already registered in `tests/fork-sources.txt`; correct the tick-boundary precondition) and this report (record reproduction and verification).

- `cmake -S . -B build`: passed, using the repair configure guard.
- `CCACHE_DIR="$PWD/build/ccache" CCACHE_TEMPDIR="$PWD/build/ccache" cmake --build build --target zene AutomationRenderAllocationTest -j12`: passed before and after the edit; the local cache avoids the default read-only cache.
- From `build/tests`, `ctest -R '^AutomationRenderAllocationTest$' --output-on-failure`: before edit failed (198 of 200 warm-up values missing); after edit passed (1/1).
- `bash tests/no-upstream-regression-gate.sh`: passed.
- `bash tests/evidence-gate.sh`: passed, 14,466 tracked files scanned and none refused.
