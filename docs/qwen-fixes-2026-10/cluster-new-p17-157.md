FALSE-POSITIVE

# cluster new-p17-157 — "A user plugin directory can be classified as trusted"

Finding: `src/core/SafeStart.cpp:574` (`ownPluginDirectories()`), "Every directory in `LMMS_PLUGIN_DIR` is added to the owned plugin directories, so plugins there are excluded from safe-start even when the directory contains user-installed third-party plugins."

The reported behaviour is real and observable, and it is the module's documented contract, not a defect. The path that *is* the user plugin directory — `<working dir>/plugins` — is classified third-party, exactly as the finding asks. No product change is made: the proposed change would make modules THIS BUILD ships count as third-party and would require weakening an existing regression assertion.

## Evidence

| # | Where | What it shows |
|---|---|---|
| 1 | `include/SafeStart.h:99-109` | The contract, in words: third-party means "not a file THIS BUILD ships", and that excludes "a directory a packager pointed the build at (PLUGIN_DIR at compile time, `LMMS_PLUGIN_DIR` in the environment)". The next sentence names `<working dir>/plugins` as the user install path and third-party. |
| 2 | `src/core/SafeStart.cpp:591-601` | Application's own directories (`<app>/plugins`, `<app>/../lib/zene`) plus the compile-time `PLUGIN_DIR`. |
| 3 | `src/core/SafeStart.cpp:603-606` | The environment override, added deliberately as "the packager / developer override". The comment records the design decision, it is not an accident. |
| 4 | `src/core/SafeStart.cpp:573-608` | The whole function: `<working dir>/plugins` is NOT in the list, so a user-installed plugin is third-party. |
| 5 | `src/core/PluginFactory.cpp:93-102` | The factory groups the compile-time `PLUGIN_DIR` (97-99) and `LMMS_PLUGIN_DIR` (100-102) as the two forms of one override, in one block. |
| 6 | `src/core/PluginFactory.cpp:104` | The user install path is added separately: `ConfigManager::inst()->workingDir() + "plugins"`. That is the directory the product treats as user-provided, and the one safe-start skips. |
| 7 | `tests/src/core/SafeStartTest.cpp:708-747` | The existing regression that pins the classification: comment "LMMS_PLUGIN_DIR is how the build tree names one"; `:717` "stands in for the packager's plugin directory"; `:721-727` asserts the env directory is in `ownPluginDirectories()`; `:729-730` asserts a module under it is not third-party; `:731-732` asserts a module outside every own directory is third-party. |
| 8 | `src/core/ControlCommandsSafeStart.cpp:127-138` | `safestart.get_state` reports `own_directories`, so the trust set is part of the inspected state rather than a hidden decision. |
| 9 | `src/core/SafeStart.cpp:610-631`, `:633-638` | The predicate built on the list: component-wise prefix, so `/a/lib` does not own `/a/lib-sibling/x.so`; and `shouldSkipPluginInstance` = safe start + switch + third-party. |
| 10 | `src/core/SafeStart.cpp:487` | The only other consumer, `beginActivePlugin()`: the scan/instantiate marker does not push a "third-party scope" for a file the classification calls own. Consistent with 9. |

Two further points in the finding's wording do not hold:

- "Every directory in `LMMS_PLUGIN_DIR`": the value is passed whole to one search path (`src/core/PluginFactory.cpp:100-102`, `src/core/SafeStart.cpp:605-606`). It is one directory, not a list.
- "user-installed third-party plugins": a user installs into `<working dir>/plugins` (`src/core/PluginFactory.cpp:104`), which is third-party here. Only an operator who deliberately exports `LMMS_PLUGIN_DIR` declares "these are this build's modules" — the same authority that sets `PLUGIN_DIR` at configure time, and the same person who can delete the marker file safe-start reads.

## Why the proposed change is not the fix

Making `LMMS_PLUGIN_DIR` untrusted would classify the build tree's own modules as third-party: the build tree reaches them exactly that way (`tests/src/core/SafeStartLoadPathTest.cpp:154-156`: "LMMS_PLUGIN_DIR is the one other way the build's own modules get into the search path"). It would also contradict `tests/src/core/SafeStartTest.cpp:727` ("LMMS_PLUGIN_DIR must be one of the directories treated as this build's own"), so the "fix" could only land by rewriting that existing assertion — a weakened test, which this job forbids. A defect report whose fix requires inverting the documented definition and deleting its regression test is a false positive, not a fix.

## Reproduction seen in this session

The classification test itself was built and run in this tree (a module under `LMMS_PLUGIN_DIR` is not third-party; a module outside every own directory is):

```
cd <worktree>/build/tests && ./SafeStartTest thePredicateOnlySkipsThirdPartyFiles
EXIT=0   (PASS   : SafeStartTest::thePredicateOnlySkipsThirdPartyFiles())
```

## Commands and EXIT codes

| Command (unpiped) | Log | EXIT |
|---|---|---|
| `cmake --build build --target SafeStartTest SafeStartLoadPathTest -j4` (worktree root) | `logs/build-1.log` | 0 |
| `cmake --build build --target SafeStartPromptTest -j4` (worktree root) | `logs/build-2.log` | 0 |
| `ctest -R 'SafeStart' --output-on-failure` (from `build/tests`) | `logs/test-4.log` | 0 |
| `./SafeStartTest thePredicateOnlySkipsThirdPartyFiles` (from `build/tests`) | `logs/test-3.log` | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `logs/gates-1.log` | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-157` | `logs/submit-1.log` | 0 |

`logs/test-1.log` (EXIT=8) and `logs/test-2.log` (EXIT=8) are kept as the record of the first attempts, where `SafeStartTest`, `SafeStartLoadPathTest` and `SafeStartPromptTest` were reported "Not Run"/absent because those test targets had not been built in this tree yet; the two builds above fixed that, and `logs/test-4.log` is the same `ctest -R SafeStart` command green (4/4).

## Self-check

1. **Regression test FAILS with the product change reverted and PASSES with it.** No product change exists, so there is no reverse run: the claim closes on code and contract (items 1-10 above), which is the pre-submit check's claim-only path for FALSE-POSITIVE. The test that enforces the classification, `SafeStartTest::thePredicateOnlySkipsThirdPartyFiles`, passes on the unchanged tree (`logs/test-3.log`, EXIT=0).
2. **The test is deterministic.** It injects the directory through `qputenv("LMMS_PLUGIN_DIR", ...)` around the call (`tests/src/core/SafeStartTest.cpp:721-723`) and restores it (`:749-750`); no timing, sleeps or races.
3. **The fix is at the cause and complete.** There is no fix. Every consumer of the classification was walked: `isThirdPartyPluginFile` (`src/core/SafeStart.cpp:610-631`), `shouldSkipPluginInstance` (`:633-638`), `beginActivePlugin` (`:487`) and the `safestart.get_state` reporter (`src/core/ControlCommandsSafeStart.cpp:127-138`). They agree with the header contract.
4. **No collateral damage.** Nothing in the product or the tests changed; the whole `SafeStart` family is green (`logs/test-4.log`, 4/4, EXIT=0).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** `include/SafeStart.h:99-109` (contract), `src/core/SafeStart.cpp:591-606` (implementation), `src/core/PluginFactory.cpp:93-104` (the product's own split between override and user install path), `tests/src/core/SafeStartTest.cpp:708-747` (the pinned classification).

## Other findings

- `ownPluginDirectories()` does not make the `LMMS_PLUGIN_DIR` value absolute (`src/core/SafeStart.cpp:576-584` applies `QDir::cleanPath`, so a *relative* value stays relative), while `isThirdPartyPluginFile` compares it against a resolved absolute path (`:616-628`). A relative override would therefore classify the build's own modules as third-party — the opposite direction from this finding, and untested. Follow-up, not fixed here (outside this finding, and it needs its own regression test).
- If the owner decides the environment override should be untrusted, that is a contract change: `include/SafeStart.h:99-109`, the assertion at `tests/src/core/SafeStartTest.cpp:727`, and every build-tree/test workflow that reaches its modules through `LMMS_PLUGIN_DIR`. It should be filed as a design change with its own acceptance criteria, not as this bug fix.
