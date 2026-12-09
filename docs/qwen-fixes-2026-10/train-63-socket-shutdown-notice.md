# Train 63 socket shutdown notice

The shutdown path preserves a socket that replaced the listener's own inode, but
its notice used `qWarning`. Qt logging configuration or an installed handler
could suppress or redirect that notice. The existing startup refusal and stale
socket notices already write directly to stderr. The shutdown notice now does
the same and flushes before returning.

The socket ownership case now also runs with `QT_LOGGING_RULES=default.warning=false`,
retaining the original inode and notice assertions in both runs.

Verification in the repair checkout:

- `cmake -S . -B build`: passed using the repair configure guard.
- `git checkout -q --detach 050/m0-train-62`: refused by bunny-guard (exit 97).
  Read-only `git diff 050/m0-train-62 HEAD -- src/core/ControlServerSocket.cpp`
  confirms the shutdown code is unchanged from the base.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR=/home/kruzzzzy/.local/share/zene-bunny-fix/dsh/home/ccache-tmp-r6 cmake --build build --target zene -j12`: passed before and after the fix.
- From `build/tests`, `ctest -R '^ControlSocketPathSafety$' --output-on-failure`:
  failed before the fix (both shutdown notice cases), passed after (1/1 test).
- `bash tests/no-upstream-regression-gate.sh`: passed.
- `bash tests/evidence-gate.sh`: passed.
- `bash tests/file-length-gate.sh`: passed; its automatic baseline refresh was
  restored to the existing committed baseline.

Changed files: `src/core/ControlServerSocket.cpp` makes the shutdown notice
independent of Qt logging; `tests/control-socket-path-safety.py` checks that
behavior; this report records the reproduction and verification.
