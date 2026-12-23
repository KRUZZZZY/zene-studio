FIXED

The original fixture left its engine and dummy renderer alive after QtTest finished, and wrote the bus flag directly while rendering could read it. The bar recorded SIGSEGV after both role cases passed (`/home/kruzzzzy/.config/kads/zene/state/runs/train/20261222T112614387Z/bar.log:5552`); the reviewer reproduced the same post-totals signature with the fixture repair reversed and `MALLOC_PERTURB_=165` (`testfix-DawProjectMixerRoleImportTest.review.r2/logs/test-reverted-perturb-1.log`). Neither crash has a recovered stack, so the crashing instruction is unknown.

The fixture stops and joins the dummy renderer before changing flags and calls `Engine::destroy()` in cleanup; the exit guard checks both engine and song pointers (`tests/src/core/DawProjectMixerRoleImportTest.cpp:53`). The renderer's stop waits for the dummy thread (`include/AudioDummy.h:108`); engine cleanup joins its workers. Thus the test's direct mutations cannot overlap the renderer, and cleanup finishes before process exit. No product or audio-thread code changed; all original role assertions remain.

With the guard unchanged and `cleanupTestCase` temporarily removed, `cmake --build build --target DawProjectMixerRoleImportTest` exited 0 and `cd build/tests && ctest -R '^DawProjectMixerRoleImportTest$' --no-tests=error --output-on-failure` exited 8 with `Engine still alive at test process exit` after both role cases passed (`build-2.log`, `test-2.log`). Restoring cleanup, rebuilding `zene` and the three DAWproject tests exited 0 (`build-3.log`); the identical focused command exited 0 (`test-3.log`), and the three DAWproject tests passed together (`test-4.log`). Logs and `proof.json` are in `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-DawProjectMixerRoleImportTest.r3/logs`. The negative control changes test fixture code because this is a test-only fix; there are no product files to reverse.

The post-commit `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` exited 0, with all eight gates passing (`feature-1.log`). Full-suite, ThreadSanitizer, and other-platform runs were not performed.

## Other findings

The historical crash's exact instruction and thread remain unverified; no unrelated defects were changed.

## Self-check

The cleanup mutation above proves deterministic red/green without sleeps, clocks, retries, or scheduler assumptions; the guard is registered after initialization and still runs if the entire cleanup slot is removed. The two neighboring DAWproject fixtures already destroy their engines (`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:318`, `tests/src/core/DawProjectDeflateImportTest.cpp:348`) and passed. No command, project format, limit, or product path changed. ALREADY-FIXED/FALSE-POSITIVE does not apply to the observed failure.
