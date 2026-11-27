FIXED

# Cluster 5241 - newlines in project paths corrupt recovery identity

## Verdict: REAL
`formatRecoveryIdentity` wrote the project path raw (`project=<path>`) and `parseRecoveryIdentity` split the text on `\n` and `trimmed()` every line (`src/core/ProjectRecovery.cpp`, `splitIdentityField`, `parseRecoveryIdentity`). A path with a newline was cut at the newline; a path with leading/trailing whitespace was trimmed. The recovery then named a different path, so `decideRecovery` returned `OtherProject` (`namesAnotherProject`) and withheld it.

## Fix
- `src/core/ProjectRecovery.cpp`: the path is written as `projectPct=<percent-encoded UTF-8>` (`/` kept readable). The parser decodes `projectPct`.
- Old sidecars (raw `project=`) are still read exactly as before; the `version=1` header is unchanged. A build older than this one reading a new sidecar sees no `project=` and treats the recovery as having no source project (offered as upstream would), no crash.
- No header change, no new command, nothing on the audio thread.

## Regression tests (tests/src/core/ProjectRecoveryTest.cpp)
- `aPathWithLineBreaksOrEdgeWhitespaceSurvivesTheRoundTrip` (rows: newline, newline + key-like text, CR LF, edge spaces, `%`, non-ASCII)
- `aSidecarWrittenByAnOlderBuildStillParses` (legacy raw path, compat)
- `aProjectWhosePathHasANewlineIsNotTakenForAnotherProject` (real files: write sidecar, read, `decideRecovery` must Offer)

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5241.r1/logs)
| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build --target ProjectRecoveryTest -j4` | 0 | build-1-red.log |
| RED | `cd build/tests && ctest -R '^ProjectRecoveryTest$' --output-on-failure` | 8 (5 failed: 4 round-trip rows, 1 real-file test) | test-1-red.log |
| GREEN build (first attempt, my compile error: static call of member `toPercentEncoding`) | `cmake --build build --target zene ProjectRecoveryTest -j4` | 2 | build-2-green.log |
| GREEN build | same | 0 | build-2b-green.log |
| Family build | `cmake --build build --target zene ProjectRecoveryTest DataFileContainerRecoveryTest ProjectRevisionRestoreStagingTest ProjectRestoreMissingTargetTest RecordingRecoveryMenuTest -j4` | 0 | build-5-family.log |
| GREEN family | `ctest -R 'ProjectRecovery\|DataFileContainerRecovery\|ProjectRevisionRestoreStaging\|ProjectRestoreMissingTarget\|RecordingRecovery'` | 0 (6/6) | test-5-family-green.log |
| 4b revert | `git diff -- src/core/ProjectRecovery.cpp include/ProjectRecovery.h > fix.patch && git apply -R fix.patch` | 0 | fix.patch |
| 4b reverted build | `cmake --build build --target zene ProjectRecoveryTest -j4` | 0 | build-3-reverted.log |
| 4b reverted test | `ctest -R '^ProjectRecoveryTest$'` | 8 (same 5 failures) | test-3-reverted-red.log |
| 4b reapply | `git apply fix.patch` | 0 | |
| reapplied build | same build | 0 | build-4-reapplied.log |
| reapplied test | `ctest -R '^ProjectRecoveryTest$'` | 0 | test-4-reapplied-green.log |
| Gates | `feature_check.py <worktree>` | 0, RESULT: PASS | gates-1.log |

Races: none involved (pure string functions); TSan not run locally.

## Other findings
None.

Delegation: Haiku ran the RED build/test, and the GREEN/revert/reapply build-and-test sequences (4 starts, one failed early on my own compile error and one stopped on unbuilt sibling targets); I checked its exit codes against the logs' summaries and the diff myself.
