# Train 63 mastering: file-length repair

The mastering branch extends command descriptions in `src/gui/CommandMetadata.cpp`,
which reached 516 code lines against the unchanged 500-line ratchet. The existing
prose-formatting helpers now live in `src/gui/CommandProseText.cpp`
and `.h`, preserving their contents and callers. `src/gui/CMakeLists.txt` builds
the new source; `tests/fork-sources.txt` and `tests/all-sources.txt` register both
new files for the existing gates.

From `build/tests`, `ctest -R '^FileLengthGate$' --output-on-failure` failed
before the split (516 lines) and passed afterwards (1/1). `bash
tests/evidence-gate.sh` passed.

`bash tests/no-upstream-regression-gate.sh` passed as well.

`CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR="$PWD/build/ccache-tmp" cmake --build build --target zene FileLengthGate -j12` built `zene` successfully, then exited 2 because FileLengthGate is a CTest test, not a build target (`No rule to make target 'FileLengthGate'`). The pinned CTest invocation above ran it successfully.
