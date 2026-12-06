# Engine render benchmark transport repair

The benchmark assumed Stop rewound the song, but the default stop behaviour keeps its position. Explicitly seek to tick zero before the automated measurement so the existing peak comparison measures the start of the ramp. The changed test is registered in `tests/all-sources.txt`; this report records the reason for both changed files.

- `cmake -S . -B build` — passed (repair configure guard).
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp cmake --build build --target zene EngineRenderBenchmarkTest -j12` — passed before and after the edit. The initial attempt without those cache variables failed with `ccache: error: Read-only file system`.
- From `build/tests`, `ctest -R '^EngineRenderBenchmarkTest$' --output-on-failure` — before: failed, automated peak 0.911604 versus plain peak 1.48345; after: 1/1 passed.
- `bash tests/no-upstream-regression-gate.sh` — passed.
- `bash tests/evidence-gate.sh` — passed (14473 tracked files, 0 refused).
