FALSE-POSITIVE

# cluster-new-p23-24 — shipped-script lookup may miss the scripts directory

Finding (`clef_tier new:needs_context`, confidence low): `scriptDirCandidates()` appends
`dataDir() + "scripts/"` without ensuring a trailing separator, while the search-path branch
normalises; "in a build where `ConfigManager::dataDir()` has no trailing slash, `script.list`
reports an empty directory and shipped Lua scripts are unreachable".

## Verdict: the premise cannot occur — `dataDir()` always ends with `/`

The live append is `src/core/ControlCommandsScript.cpp:63` (the finding's historical line 60 is
the function's first line today):

```cpp
candidates.append(ConfigManager::inst()->dataDir() + QStringLiteral("scripts/"));
```

`dataDir()` is a constant, slash-terminated prefix:

| Evidence | What it shows |
| --- | --- |
| `src/core/ConfigManager.cpp:84` — `m_dataDir = "data:/";` | the field is a string literal that ends in `/` |
| `include/ConfigManager.h:85-88` — `const QString & dataDir() const { return m_dataDir; }` | the getter returns the field unchanged (const reference, no rewrite) |
| whole-tree search for `m_dataDir` | exactly one writer (`ConfigManager.cpp:84`); every other hit is a reader: `include/ConfigManager.h:87,189,204,221,292`, `src/core/ConfigManager.cpp:601` |
| `git blame -L84,84 -- src/core/ConfigManager.cpp` | `37d85ef24a` (2020-07-20, "Implement portable mode") — the literal is unchanged on this branch |

So `dataDir() + "scripts/"` is always `"data:/scripts/"`, never `"data:scripts/"`.

The trailing separator is also this class's stated contract, not a coincidence: every *mutable*
directory field is normalised with `ensureTrailingSlash` (`src/core/ConfigManager.cpp:59-66`,
applied at `:248`, `:256`, `:273`, `:308`, `:540`), and `m_dataDir` satisfies the same contract
by construction. Every sibling relies on it the same way — `src/core/ControlCommandsScript.cpp:63`,
`src/core/ControlCommandsAssistant.cpp:104` (`manual/index.html`), `:241` (`whatsnew/notes.json`),
`include/ConfigManager.h:92,102,107,189,204,221`. Normalising again inside `scriptDirCandidates()`
would therefore be a no-op that makes this one call site distrust a getter the rest of the tree
trusts. The search-path branch normalises because its roots are arbitrary (`QDir::searchPaths()`
entries, including `LMMS_DATA_DIR` at `ConfigManager.cpp:89-91` and the development tree at
`ConfigManager.cpp:initDevelopmentWorkingDir()`), which is a different input with a different
guarantee.

## Runtime evidence (this session)

A read-only probe started the built `build/zene` offscreen with `--control-socket` and asked the
live instance for `script.list` (`logs/test-3-script-list-probe.log`, EXIT=0):

```text
ok = True
dir = /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-24/data/scripts
count = 5
names = ['controller-surface.lua', 'create-pattern.lua', 'generative-bass.lua', 'hello.lua', 'midi-router.lua']
candidates[0] = 'data:/scripts/'
candidates[1] = '/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-24/data/scripts/'
candidates[2] = '/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-24/share/zene/scripts/'
```

`candidates[0]` is exactly `dataDir() + "scripts/"` = `"data:/scripts/"`, the directory resolves,
and the shipped scripts are listed — the symptom the finding predicts (empty directory,
unreachable scripts) does not happen. The probe driver
(`logs/script-list-probe.py`) and this log live in the run's log folder, not in the repository.

## Test matrix (procedure step 3)

| Path | Coverage that already exists | State |
| --- | --- | --- |
| normal path — shipped scripts listed | `tests/src/core/ControlAutomationScriptTestParts1.h:374-399` `scriptListShowsTheShippedScripts` (asserts the four shipped `.lua` names, `dir` is a real directory, count matches) | PASS (log `test-2`, `PASS : ...scriptListShowsTheShippedScripts()`) |
| failure path — unreadable script | `Parts1.h:400` `anUnreadableScriptIsListedWithAnEmptyHash` (empty hash, never the zero-byte hash) | PASS |
| exhaustion path — chunked hashing | `tests/src/core/ControlAutomationScriptTestParts2.h:34` `scriptListHashesScriptsLargerThanControlDataLimit`, `:78` `scriptListHashesTheChunkBoundaries` | PASS |
| reconfiguration path — search-path override | `Parts1.h:420-429` replaces the `data` search paths with a temporary tree and back, and asserts the resolved `dir` | PASS |
| audio-thread constraints | `script.list` is a control-thread handler; no process/render code is involved and this job changes no product code | n/a |
| supported platforms | no API added or used; the Qt 5/6 split in this file (`QByteArrayView`, `:36-41`, `:96-100`) is untouched | n/a |

## Commands and EXIT codes (as run; logs in `~/.config/kads/zene/state/runs/new-p23-24.r1/logs/`)

1. Build the area's test target (from `build`, -j4):
   `cmake --build . --target ControlAutomationScriptTest -j4 > logs/build-1-test-target.log 2>&1` → **EXIT=0**
   (`[100%] Built target ControlAutomationScriptTest`)
2. Baseline attempt before the target existed:
   `ctest -R '^ControlAutomationScriptTest$' --output-on-failure > logs/test-1-baseline.log 2>&1` → **EXIT=8**
   (`Unable to find executable .../build/tests/ControlAutomationScriptTest`, "Not Run" — the tiered test dirs were not built yet)
3. Run the test family (from `build/tests`):
   `timeout 280 ctest -R '^ControlAutomationScriptTest$' --output-on-failure > logs/test-2-controlautomationscript.log 2>&1` → **EXIT=8**
   `Totals: 13 passed, 4 failed, 0 skipped`; the four listing tests above PASS. The 4 failures are
   `transformRefusesAnInvertedRangeWithoutCreatingAutomation`, `automationModeSetSucceedsOnABareParameter`,
   `automationRecordModeSetRequiresAClip`, `movingBeforeTheClipOriginReportsATickError`, each failing on
   `!trackId.isEmpty()` / `!tracks.isEmpty()` ("no instrument track with parameters in the fresh song")
   because this build tree has **no plugin modules built** (`ls build/plugins/*/*.so` → 0 files). Pre-existing
   and unrelated; see Other findings.
4. Live `script.list` probe:
   `timeout 260 python3 script-list-probe.py > logs/test-3-script-list-probe.log 2>&1` → **EXIT=0** (output above)
5. Gates:
   `python3 .../qwen/feature_check.py <worktree> > logs/gate-1-feature_check.log 2>&1` → **EXIT=0**
   ```text
     PASS  fork-sources            exit 0
     PASS  all-sources-reproduce   exit 0
     PASS  no-upstream-regression  exit 0
     PASS  check-namespace         exit 0
     PASS  no-tautology            exit 0
     PASS  doc-figures             exit 0
     PASS  complexity              no new item in your files
     PASS  file-length             no new item in your files
   RESULT: PASS
   ```

Procedure step 4b does not apply here and was not run: a false positive has no product change, so
there is no `fix.patch` to reverse and no red/green pair to claim. This commit changes only this
report.

## Self-check

- **Regression test FAILS with the product change reverted, PASSES with it.** Not applicable: there is
  no product change to revert, so there is no honest red/green pair to report. I did not add a test
  that can only pass (that is a test that proves nothing). The behaviour the finding doubts is already
  pinned by four existing tests in the area's file, and I ran them: `scriptListShowsTheShippedScripts`,
  `anUnreadableScriptIsListedWithAnEmptyHash`, `scriptListHashesScriptsLargerThanControlDataLimit`,
  `scriptListHashesTheChunkBoundaries` — all `PASS` in `logs/test-2-controlautomationscript.log`.
- **Test deterministic.** No test was added; the probe is read-only against a fixed config with no
  timing assertion. The existing listing tests replace the `data` search paths with a `QTemporaryDir`
  and restore them (`Parts1.h:423-426`) — no sleeps, no wall clock, no race.
- **Fix at the cause and complete.** No fix. For completeness I checked every caller and sibling of
  `scriptDirCandidates()`: it is declared at `src/core/ControlCommandsScript.cpp:60` and called only at
  `:78` (`resolveScriptDir`) and `:148` (`scriptList`), and the name occurs in no other file. Every other
  `dataDir()` concatenation in the tree (`ControlCommandsScript.cpp:63`, `ControlCommandsAssistant.cpp:104`,
  `:241`, `include/ConfigManager.h:92,102,107,189,204,221`) depends on the same trailing-separator
  contract, which the single writer at `ConfigManager.cpp:84` satisfies for all of them.
- **No collateral damage.** No product, data or test file changes; nothing about project loading, saved
  data or limits changes. Gate table: `RESULT: PASS`, EXIT=0.
- **Verdict evidence.** `ConfigManager.cpp:84` (single writer of `m_dataDir`, literal `"data:/"`),
  `ConfigManager.h:85-88` (const getter, no rewrite), whole-tree search for `m_dataDir` (one writer),
  `git blame -L84,84` (literal unchanged since 2020), plus the live `script.list` probe showing
  `candidates[0] = 'data:/scripts/'` with `count = 5`.
- **Sibling commands in changed command files** (asked only when a `ControlCommands*` file changes):
  no command file changed, so no sibling set applies.

## Other findings

- `ControlAutomationScriptTest` has 4 failing cases in this build tree
  (`transformRefusesAnInvertedRangeWithoutCreatingAutomation`, `automationModeSetSucceedsOnABareParameter`,
  `automationRecordModeSetRequiresAClip`, `movingBeforeTheClipOriginReportsATickError`) because the song has
  no instrument parameter: this tree has no plugin modules built (`build/plugins/*/*.so` → 0 files). Their
  `testHostCanLoadPluginModules()` guard still lets them run instead of skipping, which is why they fail
  rather than skip. Pre-existing, unrelated to this finding, left untouched — not fixed here.
- The first `ctest` call (log `test-1`) reported "Not Run" only because the test target had not been
  built yet in this tree; not a test defect.
