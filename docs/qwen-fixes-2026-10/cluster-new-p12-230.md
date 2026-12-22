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
- Tests: no skips added. The one failing family slot is pre-existing and
  unrelated (missing plugin module in this build tree), cited above.
- Gates: feature_check EXIT=0 (feature-check-2.log).

Answers to the submit check's ASK items:

1. *Regression fails reverted / passes applied (exit codes).* Proved by the
   4b revert cycle on the final patch: `git apply -R logs/fix.patch` EXIT=0,
   rebuild EXIT=0, `./ScriptEngineTest versionHeaderIgnoresStringContents`
   EXIT=1 (4b2-red-1.log: Actual "9.0"), `./ScriptStabilisationTest
   manifestIgnoresStringContents` EXIT=1 (4b2-red-2.log); `git apply
   logs/fix.patch` EXIT=0, rebuild EXIT=0, both slots EXIT=0
   (4b2-green-1.log, 4b2-green-2.log).
2. *Deterministic.* The slots feed pure string literals to
   `parseVersionHeader`/`parseManifest` plus one `runFile` on a
   `QTemporaryDir` file; no wall-clock, sleeps, threads, or races are
   involved, so no seam or injected timestamp was needed.
3. *At the cause, complete.* The only callers are
   `ScriptEngine::runFile` (`src/core/ScriptEngine.cpp:336`) for the version
   header and `ScriptPackages::scan`/`parseManifest` for the manifest; both
   parsers were fixed with the same lexer. A tree-wide search for `--!`
   declaration patterns found no other parser of this family.
4. *No collateral damage.* No new limit was added: the version window stays
   4096 characters, the manifest window stays 4096 bytes with its
   complete-line cut, and header placement outside strings (including after
   code and after padding, pinned by `manifestWindowIsMeasuredInBytes` and
   `testVersionHeader`) is unchanged — the full family passes except the
   pre-existing plugin-module slot. Shipped scripts declare on line 1 and
   still parse (`testHelloScript` et al. pass).
5. *ALREADY-FIXED/FALSE-POSITIVE evidence.* Not applicable: the verdict is
   FIXED (real defect, evidence above).

## Other findings

None.

## Round 2 (reviewer sendback addressed)

The reviewer found three edge cases in the round-1 lexer; the follow-up
commit `fd1de87` ("qa-fix(new-p12-230): finish Lua header scanning") fixes
all three in both parsers, and this round re-verified them from scratch:

1. *A declaration inside a string stopped the scan* — both parsers now use
   `globalMatch` and take the first match outside a string
   (`ScriptApiVersion.cpp:200-205`, `ScriptPackage.cpp:244-255`).
2. *`--x[` mistaken for a long comment* — `levelledBracket`/
   `levelledBracketLevel` now require the opening `[` at the given position
   (`ScriptApiVersion.cpp:89`, `ScriptPackage.cpp:132`).
3. *CR-terminated line comments* — `skipComment`/`skipLuaComment` end a line
   comment at the first `\r` or `\n` (`ScriptApiVersion.cpp:115-118`,
   `ScriptPackage.cpp:157-160`).

Regression coverage for each case was added to both slots
(`versionHeaderIgnoresStringContents`, `manifestIgnoresStringContents`).

Round-2 verification (logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-230.r2/logs/`):
- GREEN at HEAD: build (build-1.log) EXIT=0; both slots EXIT=0
  (green-1.log, green-2.log).
- RED by reverting the full product diff to the pre-fix base
  (`git diff 7c6da9819d HEAD -- <product files> > logs/fix.patch` EXIT=0,
  `git apply -R` EXIT=0, rebuild build-red.log EXIT=0):
  `./ScriptEngineTest versionHeaderIgnoresStringContents` EXIT=1
  (red-1.log, Actual "9.0" vs "0.1" at ScriptEngineTest.cpp:213);
  `./ScriptStabilisationTest manifestIgnoresStringContents` EXIT=1
  (red-2.log, Actual "fake" vs "arp" at ScriptStabilisationTest.cpp:774).
- GREEN re-applied (`git apply` EXIT=0, rebuild build-green.log EXIT=0):
  both slots EXIT=0 (4b-green-1.log, 4b-green-2.log).
- Family: `ctest -R "^(ScriptEngineTest|ScriptStabilisationTest|ScriptImportTest)$"`
  (test-family-1.log) EXIT=0 — 100% passed out of 3 (the pre-existing
  plugin-module slot passed in this run).
- `feature_check.py` (feature-check-1.log) EXIT=0 — all eight gates PASS.

The round-1 notes above are unchanged except where round 2 supersedes them;
the Self-check answers 1–5 still hold, with the round-2 exit codes in this
section. Qt 5 / Windows / macOS builds were not run locally; the changed
code uses only QtCore APIs present in both.
