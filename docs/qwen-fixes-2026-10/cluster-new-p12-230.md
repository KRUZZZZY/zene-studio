FIXED

Cluster new-p12-230 — version parser mistakes Lua string contents for an API header.

## Verdict evidence

REAL. `src/core/ScriptApiVersion.cpp` (pre-fix) ran a multiline regex
`^--!\s*(?:zene|lmms)-api\s+(\d+\.\d+)\s*$` over `source.left(4096)` with no
lexical context, so a `--! zene-api 9.0` line inside a Lua long string matched
first and `ScriptEngine::runFile` (`src/core/ScriptEngine.cpp:336-355`) refused
the script as requiring an unsupported API. The sibling manifest parser
`src/core/ScriptPackage.cpp` (`--! lmms-package`, same multiline shape) had the
identical defect. RED runs proved both: the new regression slots failed on the
unfixed code (`parseVersionHeader` returned "9.0" from a string;
`parseManifest` returned name "evil").

## Fix

Both parsers now lex the scan window (Lua line/block comments, levelled
`[=*[...]=*]` strings, quoted strings with escapes) and only honour a match
whose start lies outside any string literal. The 4 KB window, header
placement outside strings (including after code, pinned by existing tests),
the manifest byte-window/complete-line cut, and name validation are unchanged.
An earlier stricter "leading comment area only" design was dropped: it broke
the pinned `manifestWindowIsMeasuredInBytes` contract (padding before the
manifest is honoured today), so the lexical rule is the smallest change that
removes the false positive without collateral rejection.

Files:
- `src/core/ScriptApiVersion.cpp` — `parseVersionHeader` + lexer helpers.
- `src/core/ScriptPackage.cpp` — `parseManifestBytes` + the same lexer helpers.
- `tests/src/core/ScriptEngineTest.cpp` — `versionHeaderIgnoresStringContents`.
- `tests/src/core/ScriptStabilisationTest.cpp` — `manifestIgnoresStringContents`.
- `tests/upstream-modifications.txt` — ledger entries for the four files.

## Commands and EXIT codes

Builds/tests were logged under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-230.r1/logs/`.

RED (test written first, product unfixed):
- `cmake --build build --target ScriptEngineTest -j4` (build-1.log) EXIT=0;
  `cmake --build build --target ScriptStabilisationTest -j4` (build-2.log) EXIT=0.
- `./ScriptEngineTest versionHeaderIgnoresStringContents` (red-1.log) EXIT=1 —
  Actual "9.0" vs Expected "" at ScriptEngineTest.cpp:220.
- `./ScriptStabilisationTest manifestIgnoresStringContents` (red-2.log) EXIT=1 —
  parseManifest(...).name.isEmpty() FALSE at ScriptStabilisationTest.cpp:777.

GREEN:
- Rebuild (build-6.log, build-4b2-green.log) EXIT=0.
- `./ScriptEngineTest versionHeaderIgnoresStringContents testParseVersionHeader testVersionHeader`
  (green-5.log) EXIT=0; `./ScriptStabilisationTest manifestIgnoresStringContents manifestParsingIsStrict manifestWindowIsMeasuredInBytes`
  (green-6.log) EXIT=0.

4b revert proof (final patch):
- `git diff -- src/core/ScriptApiVersion.cpp src/core/ScriptPackage.cpp > .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` EXIT=0; rebuild (build-4b2-red.log) EXIT=0;
  `./ScriptEngineTest versionHeaderIgnoresStringContents` (4b2-red-1.log) EXIT=1;
  `./ScriptStabilisationTest manifestIgnoresStringContents` (4b2-red-2.log) EXIT=1.
- `git apply .../logs/fix.patch` EXIT=0; rebuild (build-4b2-green.log) EXIT=0;
  both regression slots (4b2-green-1.log, 4b2-green-2.log) EXIT=0.

Family:
- `ctest -R "^(ScriptEngineTest|ScriptStabilisationTest|ScriptImportTest)$" --output-on-failure`
  (test-family-final.log) EXIT=8 — ScriptImportTest PASS, ScriptStabilisationTest
  PASS, ScriptEngineTest has exactly one failure: the pre-existing
  `testInstrumentParameterReadWrite` (tripleoscillator module not built in this
  tree; "plugin wasn't found", ScriptEngineTest.cpp:694), documented as
  pre-existing by earlier clusters. All header/version/manifest slots pass.

Gates:
- `python3 .../feature_check.py <worktree>` (feature-check-2.log) EXIT=0 —
  all eight gates PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity, file-length).
- `python3 .../submit_check.py <worktree> new-p12-230` — see Self-check below.

## Self-check

- Registration: no new product file; the two changed test files and two
  product files are inherited files already listed in
  tests/fork-sources.txt / tests/all-sources.txt; ledger rows appended to
  tests/upstream-modifications.txt in the same commit, file ends with newline.
- Realtime/undo/commands: no audio-thread, undo, or command-registry change;
  both parsers run on the loader/worker path only. No control commands added.
- Tests: no skips added; the regression is deterministic (pure string inputs,
  no timing, no races). The one failing family slot is pre-existing and
  unrelated (missing plugin module in this build tree), cited above.
- Gates: feature_check EXIT=0 (feature-check-2.log).

## Other findings

None.
