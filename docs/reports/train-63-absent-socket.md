# ControlAbsentSocket shutdown acknowledgement

The GUI SIGINT callback used Qt debug logging for its shutdown acknowledgement.
On this host it was absent from stderr even when debug logging was enabled, so
the test could not verify that the callback ran. The callback now writes the
same line directly to stderr. The no-socket instance explicitly disables Qt
debug messages, while retaining every existing shutdown and socket assertion.

Verification in the private train checkout:

- `git checkout -q --detach 050/m0-train-62` was refused by bunny-guard (exit 97).
  The shutdown handler and test are unchanged between base and train head, but
  an independent base binary was not built.
- `cmake -S . -B build` succeeded via the repair configure guard.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp cmake --build build --target zene -j12` succeeded before and after the change.
- From `build/tests`, `ctest -R '^ControlAbsentSocket$' --output-on-failure` failed before the change: exit 3, marker removed, no crash report, but no shutdown line. After the change it passed once.
- `ctest -R '^ControlAbsentSocket$' --output-on-failure --repeat until-fail:5` passed twice, then failed with SIGSEGV during shutdown, exit -11 and a crash report; an earlier post-fix run also saw this crash. A GDB run with SIGINT delivered after 12 seconds exited 3 and yielded no backtrace. Six further artifact-preserving runs passed. This intermittent shutdown crash remains unresolved.
- `bash tests/no-upstream-regression-gate.sh` and `bash tests/evidence-gate.sh` both passed.
