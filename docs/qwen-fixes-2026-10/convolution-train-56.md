# Convolution impulse rate validation

The whole-buffer resampler passes unsupported ratios through at the source rate. The convolution reverb treated any nonempty result as converted and installed a 1 Hz impulse at the engine rate. It now rejects nonempty results whose rate differs from the requested rate, retaining the previous kernel. The intentionally empty short-resample fallback remains unchanged.

The existing regression now first installs a valid impulse, so it also verifies that refusal preserves a previously loaded response and its tail. Both changed source files were already registered in `tests/fork-sources.txt`; this report is registered there as well.

Commands in the repair checkout:

- `cmake -S . -B build`: passed using the repair configure guard.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp cmake --build build --target zene ConvolutionFftwPlanScopeTest -j12`: passed before and after the product fix. The initial build without these environment variables failed because ccache attempted to write to a read-only location.
- From `build/tests`, `ctest -R '^ConvolutionFftwPlanScopeTest$' --output-on-failure`: before the fix, exit 8, `unresamplableImpulseIsRefused` accepted the 1 Hz impulse; after the fix, exit 0, 1/1 test passed.
- `bash tests/no-upstream-regression-gate.sh`: exit 0, PASS. `bash tests/evidence-gate.sh`: exit 0, PASS (the gate scans tracked files; the runner repeats it after committing this report).
