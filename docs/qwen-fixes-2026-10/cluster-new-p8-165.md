ALREADY-FIXED

# Cluster new-p8-165 — loading a feedback project can add feedback flags that were not saved

Finding (Luna patrol, BUG 3): while `Mixer::loadSettings` loaded a send with `feedback="1"` it switched
feedback mode on, and later unflagged sends were then auto-flagged by `Mixer::createRoute` by load order.

## Verdict: ALREADY-FIXED on this branch

The fix is commit `5cf73dea63` ("fix(mixer): preserve feedback flags while loading (cluster new-p8-165)"),
an ancestor of HEAD (`git merge-base --is-ancestor 5cf73dea63 HEAD` → exit 0).

| Evidence | Where |
|---|---|
| auto-classification is suppressed while a project loads | `src/core/Mixer.cpp:1776-1780` (`shouldAutoFlagFeedbackRoute` returns `!m_loadingSettings && m_feedbackMode && ...`), called from `createRoute` at `src/core/Mixer.cpp:1757` |
| `loadSettings` sets the guard for its whole body (RAII, restored on every exit) and resets the mode so the loaded file alone decides it | `src/core/Mixer.cpp:2946-2947` |
| only the persisted attribute flags a loaded send; this also re-enables feedback mode as before | `src/core/Mixer.cpp:3136-3139` (`feedback` attribute → `setFeedback(true)`, `m_feedbackMode = true`) |
| the guard member | `include/Mixer.h` (`m_loadingSettings`, `shouldAutoFlagFeedbackRoute`) |
| interactive paths are unchanged: outside `loadSettings` the flag is false, so adding a loop-closing send in feedback mode is still flagged | `src/core/Mixer.cpp:1776-1780` |

Regression test already on the branch: `MixerRoutingBackwardCompatTest::loadingOnlyRestoresPersistedFeedbackFlags`
(`tests/src/core/MixerRoutingBackwardCompatTest.cpp:707`, registered in `tests/CMakeLists.txt:661`). It loads A→B
flagged, then C→D and D→C unflagged (D→C closes a loop), and asserts only A→B is flagged and feedback mode is on.
No wall-clock timing; it is deterministic.

## Proof the test catches the bug (this session)

Reversal of the fix: remove `!m_loadingSettings && ` from `shouldAutoFlagFeedbackRoute` (patch saved as
`logs/red-mutation.patch`), then restored with `git apply -R`.

| Step | Command | Result |
|---|---|---|
| GREEN (HEAD) build | `cmake --build build --target MixerRoutingBackwardCompatTest -j4 > logs/build-1.log` | EXIT=0 |
| GREEN (HEAD) test | `cd build/tests && ctest -R MixerRoutingBackwardCompat --output-on-failure > logs/test-1.log` | EXIT=0 |
| RED (fix reversed) build | same build → `logs/build-red.log` | EXIT=0 |
| RED test | same ctest → `logs/test-red.log` | EXIT=8: `FAIL! loadingOnlyRestoresPersistedFeedbackFlags() '!mixer->mixerChannel(4)->m_sends.front()->feedback()' returned FALSE` at test file line 732; 19 passed, 1 failed |
| restored (`git apply -R red-mutation.patch`) build | → `logs/build-green2.log` | EXIT=0 |
| GREEN again test | → `logs/test-green2.log` | EXIT=0 |

`git status --short` was empty after the restore. Gates: `feature_check.py` → `RESULT: PASS`, EXIT=0 (`logs/gates-1.log`;
0 changed product files, so complexity and file-length have no new items).

Audio thread: nothing changes at runtime; the guard is a control-thread bool read in `createRoute`, which already
runs under `requestChangeInModel`.

## Self-check

1. Red/green: reversed fix → ctest EXIT=8 (FAIL at test line 732); fix present → EXIT=0 (table above; logs/test-red.log, logs/test-1.log, logs/test-green2.log).
2. Deterministic: the test loads a fixed XML string through `Mixer::loadSettings`; no timers, sleeps, threads or clocks. Order dependence is the point of the fixture (document order of the sends).
3. Cause and siblings: `shouldAutoFlagFeedbackRoute` has a single caller, `createRoute` (Mixer.cpp:1757), which is the only place that auto-flags; `createSidechainSend` does not use feedback flags. Both the programmatic load path (`loadSettings`) and the interactive path go through that one predicate; the persisted-flag path (Mixer.cpp:3136-3139) is the only flag source while loading.
4. Collateral: files without `feedback` attributes load with no flags, as before (mode off, nothing auto-flagged; with mode off the old code also never auto-flagged). Interactive adds outside `loadSettings` are unchanged since `m_loadingSettings` is false there. One deliberate side effect of the existing fix: `loadSettings` resets `m_feedbackMode` to false before loading, so the loaded file alone decides the mode (Mixer.cpp:2946).
5. ALREADY-FIXED evidence: Mixer.cpp:1776-1780, 2946-2947, 3136-3139 and the passing/failing runs above.

Delegation: Haiku was unavailable (plan limit). DeepSeek ran one green/red/green cycle; its reported logs did not exist
at the paths it named, so I discarded its claims and reran the whole cycle myself (results above come from my own runs).
