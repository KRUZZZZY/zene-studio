ALREADY-FIXED

new-p15-106: ALREADY-FIXED

## Decision

The finding ("a control socket bind failure leaves the session marked unclean") describes a bug that is already fixed on this branch.

- `src/core/main.cpp:1414-1415` and `:1422-1423` start the crash-reporter and safe-start sessions.
- `src/core/main.cpp:1486-1492`: when `ControlServer::listen()` fails, the branch prints the error, calls `crashreporter::endSession()` (line 1489) and `safestart::endSession()` (line 1490), then returns `EXIT_FAILURE`.
- It was added by commit `a150d9e24c` (cluster 5110/5112, 2026-10-25); `git log -L1486,1492:src/core/main.cpp` shows that commit as the one that introduced those two calls.
- Sibling paths: every `return EXIT_FAILURE` in `main()` after the sessions start (render refusals at `src/core/main.cpp:1513-1536`) also ends both sessions; all other `return EXIT_FAILURE` sites (lines 347-920) are before `beginSession()` at 1415/1423.

## Regression coverage (already on the branch)

`tests/src/core/MainCliStartupTest.cpp:149-170` `failedControlSocketStartupClearsBothSessionMarkers`: binds a `QLocalServer` to the socket name first (deterministic, no timing), launches `zene --control-socket <that name>`, expects exit `EXIT_FAILURE`, `control socket:` on stderr, and neither `zene-session-open.marker` nor `zene-safe-start.marker` left on disk.

## Evidence (this session)

Environment note: this session's `TMPDIR` is a long path, so the test's `QLocalServer` name (`TMPDIR/zene-qwen-5110-<uuid>`) exceeds the 108-byte `sun_path` limit and `listen` fails in the test itself (test-1.log, `Unknown error 25`, MainCliStartupTest.cpp:159). That is a test-environment limit, not a product defect; I ran with `TMPDIR=/tmp/kp106`, a short symlink to the session tmp folder.

| Step | Command | EXIT |
|---|---|---:|
| Build, branch as-is | `cmake --build build --target zene MainCliStartupTest -j4` (build-1.log) | 0 |
| Test with long TMPDIR (env failure at :159, not the product) | `cd build/tests && ctest -R MainCliStartupTest --output-on-failure` (test-1.log) | 8 |
| GREEN, short TMPDIR | `cd build/tests && TMPDIR=/tmp/kp106 ctest -R MainCliStartupTest --output-on-failure` (test-2.log): 1/1 passed | 0 |
| Temporarily remove the two `endSession()` calls (`git diff` saved as revert-fix.patch) | edit `src/core/main.cpp` | - |
| RED build | `cmake --build build --target zene MainCliStartupTest -j4` (build-red.log) | 0 |
| RED test | `cd build/tests && TMPDIR=/tmp/kp106 ctest -R MainCliStartupTest --output-on-failure` (test-red.log): `FAIL! failedControlSocketStartupClearsBothSessionMarkers ... a failed socket listen left the crash session marker armed`, Loc MainCliStartupTest.cpp:166 | 8 |
| Restore | `git checkout -- src/core/main.cpp` (git status clean) | 0 |
| GREEN again, build | `cmake --build build --target zene MainCliStartupTest -j4` (build-green.log) | 0 |
| GREEN again, test | `cd build/tests && TMPDIR=/tmp/kp106 ctest -R MainCliStartupTest --output-on-failure` (test-green.log): 1/1 passed | 0 |

No product change is made by this cluster. No audio-thread, undo or control-command code involved (startup path only). Local TSan not applicable.

## Other findings

None.

## Self-check

- Verdict evidence: code at `src/core/main.cpp:1486-1492`, commit `a150d9e24c`, and a RED run (calls removed) vs GREEN run (as committed) of the existing regression test, logs above.
- Test determinism: socket is bound before the child is launched; no sleeps.
- Siblings: other post-session exits in `main()` already call both `endSession()`s.
- Skips: none added.

Delegation: Haiku ran the green build/test, the red build/test (with my temporary revert) and the final green rebuild/test, and reported exit codes; I read the logs and verified.
