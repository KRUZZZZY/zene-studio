# Train 63 socket diagnostics repair

The socket protocol promises machine-readable refusals on stderr, and names stale
or replaced socket paths there. Qt's default warning sink on this host sends
warnings elsewhere, so the launcher received only the human-readable refusal.
`QT_LOGGING_RULES=*.warning=false` also suppressed the protocol reply. The socket
lifecycle now writes those three diagnostics directly to stderr.

Files: `src/core/ControlServerSocket.cpp` (already registered in
`tests/fork-sources.txt`) implements stderr delivery; `tests/control-socket-stderr.py`
is the new regression and is registered in that manifest; `tests/CMakeLists.txt`
registers it with CTest. `tests/all-sources.txt` restores the pre-existing
manifest's byte-sorted order, without changing its set of entries. This report
records the diagnosis and verification.

Commands and results:

- `cmake -S . -B build`: passed with the repair configure guard.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp cmake --build build --target zene ScriptMemoryBudgetTest -j12`: passed.
- From `build/tests`, `ctest -R '^ControlSocketPathSafety$' --output-on-failure` (as part of the four-test run): failed; six cases reported missing typed refusal or lifecycle messages.
- Before relinking, `python3 tests/control-socket-stderr.py "$PWD/build/zene"`: failed because no JSON refusal appeared on stderr.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp cmake --build build --target zene -j12`: passed.
- `bash tests/no-upstream-regression-gate.sh`: passed; `bash tests/evidence-gate.sh`: passed; `bash tests/fork-sources-gate.sh`: passed after the ordering correction.
- From `build/tests`, `ctest -R '^(ControlSocketStderr|ControlSocketPathSafety)$' --output-on-failure`: passed 2/2 (18.22 seconds).
