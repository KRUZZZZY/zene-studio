# ControlRenderSurround train repair

`usageError` sent command-line errors through Qt logging, which can route or
filter them away from stderr. Write the same formatted diagnostic directly to
stderr, including the help hint. The existing surround test checks both invalid
channel refusals; it also checks invalid channels with Qt critical logging
disabled, requiring a nonzero exit and the message on stderr.

- `cmake -S . -B build`: exit 0 (repair configure guard supplied train flags).
- `git checkout -q --detach 050/m0-train-62`: exit 97, refused by the Bunny
  checkout guard. The base's `usageError` has the same Qt logging implementation;
  the base was not built or tested in this checkout.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny cmake --build build --target zene -j12`: exit 0 before fix.
  The first attempt without `CCACHE_DIR` failed because the default cache was read-only.
- From `build/tests`, `ctest -R '^ControlRenderSurround$' --output-on-failure`:
  exit 8 before fix, with the two original CLI messages absent and the new
  filtered-logging case reporting exit 1, empty stderr.
- After fix, `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny cmake --build build --target zene -j12`: exit 0.
- From `build/tests`, `ctest -R '^ControlRenderSurround$' --output-on-failure`: exit 0, 1/1 passed.
- `bash tests/no-upstream-regression-gate.sh`: exit 0.
- `bash tests/evidence-gate.sh`: exit 0.
