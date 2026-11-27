FIXED

new-p16-159: PatchWiring JSON parsing has no edge-count limit

## Verdict: REAL, fixed at the parse boundary

`PatchWiring::fromJson` appended every entry of the caller's array to a `std::vector<PatchEdge>`
with no bound: `src/core/PatchWiring.cpp:228` (`parsed.addEdge(edge);`) inside the loop at
`src/core/PatchWiring.cpp:207`, and the builder itself is unbounded
(`include/PatchWiring.h:145`, `void addEdge(...) { m_edges.push_back(edge); }`). The only caller is
the `patcher.set_wiring` handler: `src/core/ControlCommandsPatcherEdit.cpp:307` reads
`args.value("edges")` and `src/core/ControlCommandsPatcherEdit.cpp:322` hands it to `fromJson`.
Nothing between the wire and the vector bounds the array: the socket caps the request *line*
(`include/ControlServer.h:83`, `MaxRequestLineBytes = 1024 * 1024`) and `arrayProperty()` only checks
that the value is an array, so one request could turn its whole array into a second copy on the
control thread and `control::validateWiring` then walked that copy edge by edge
(`src/core/ControlCommandsPatcherEdit.cpp:271-302`). The same function is reachable from the GUI
canvas (`src/gui/PatcherCanvas.cpp:259` sends the wiring through this command) and from an inverse
transaction replayed by `control.undo` (`ControlCommandsPatcherEdit.cpp:414`).

The header states three bounds on the type's behaviour but no maximum edge count, so the finding's
premise held on this branch. Both the vector copy and the validation walk are now bounded.

## The fix

* `include/PatchWiring.h:137` - `static constexpr int MaxEdges = 4096;`, with the bound's contract in
  its doc comment: it is enforced in `fromJson` and deliberately NOT in `addEdge()` or `linear()`,
  because `linear()` derives a chain's own wiring from its effect list and a bound there would
  silently truncate that derivation instead of refusing a request.
* `include/PatchWiring.h:168` - `fromJson`'s contract now names the refusal.
* `src/core/PatchWiring.cpp:197` - `if (array.size() > MaxEdges)` refuses BEFORE the loop, so a
  refusal costs the array that already exists rather than the copy it would have made, and the
  destination wiring is untouched (the existing "parse into a local first" rule).

4096 is the fork's own shape for a per-request array cap (`src/core/ControlCommandsClipControllers.cpp:46`,
`MaxPoints = 4096`) and is far above any chain a chain graph can hold: the node set is one input node
plus one node per effect, one input port each, so a wiring has at most one edge per effect. Nothing
internal is capped: `linear(effectCount)` still builds a wiring for any chain, and a wiring built by it
is unaffected - only an array handed in by a caller is measured.

`docs/PATCHER-GRAPH.md` §4 now lists the cap beside the other typed refusals. No command id, schema or
description changed, so `commands_snapshot.json` is untouched.

## Regression test

`tests/src/core/PatcherCommandsTest.cpp`, slot `anEdgesArrayIsRefusedBeyondTheDocumentedLimit()`
(the existing test file for the `patcher.*` group). It asserts, in order:

1. AT the limit (4096 edges) `PatchWiring::fromJson` succeeds and the wiring has 4096 edges - the cap
   must not reject a merely large wiring.
2. One edge past it the parse is refused, the error names the limit, and the destination still holds
   the 4096-edge wiring it had (no truncation, no half-built wiring).
3. The same array through `patcher.set_wiring` is `invalid_args`, the message names the limit, and
   `patcher.get_state` is byte-identical afterwards (nothing written).

The limit is a pinned literal in the test rather than `PatchWiring::MaxEdges`, so the RED run (this
tree with the product patch reversed) still compiles and fails on behaviour instead of on a missing
symbol.

Test matrix, as run: **normal path** - 4096 edges parse, and the other 15 slots of the file (small
wirings, the derived wiring, the render) are unchanged; **failure** - 4097 refused with the limit
named, destination untouched; **exhaustion** - the command path refuses 4097 typed `invalid_args`
with the state unchanged (a full `readState()` comparison); **reconfiguration** - the authored wiring
still survives `EffectChain::rebuildRoutingGraph()` (`theAuthoredWiringSurvivesADerivedRebuild`), and
the canvas sibling still drives the same command (`PatcherCanvasTest`); **audio thread** - no
audio-path code is touched: `PatchWiring.cpp` is data and parsing only, the parser runs in the control
command handler, and the file's zero-allocation slot (`aPatchedBlockAllocatesNothing`) still passes;
**platforms** - standard C++20 and Qt JSON in shared core, the size is formatted through `qlonglong`
so Qt 5's `int`-returning `QJsonArray::size()` stays portable, no platform API and no `windows.h`
name. `PatchWiring.h` was changed, so both `zene` and `PatcherCommandsTest` were rebuilt.

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-159.r1/logs/`. Builds and tests run
from the worktree; `ctest` runs from `build/tests`.

| Step | Command | EXIT | Result |
| --- | --- | --- | --- |
| Build, no fix (test present) | `cmake --build build --target PatcherCommandsTest -j4 > logs/build-1-red.log 2>&1` | 0 | Built |
| RED | `ctest -R '^PatcherCommandsTest$' --output-on-failure > logs/test-1-red.log 2>&1` | 8 | `FAIL! : PatcherCommandsTest::anEdgesArrayIsRefusedBeyondTheDocumentedLimit() '!PatchWiring::fromJson(overLimit, &parsed, &error)' returned FALSE. Loc: [PatcherCommandsTest.cpp(575)]`; 15 passed, 1 failed |
| Fix applied, build | `cmake --build build --target zene PatcherCommandsTest -j4 > logs/build-2-green.log 2>&1` | 0 | Built |
| GREEN | `ctest -R '^PatcherCommandsTest$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 | 1/1 test passed |
| GREEN, slot named | `ctest -R '^PatcherCommandsTest$' -V > logs/test-3-verbose.log 2>&1` | 0 | `PASS : PatcherCommandsTest::anEdgesArrayIsRefusedBeyondTheDocumentedLimit()` |
| 4b: product patch out | `git diff -- include/PatchWiring.h src/core/PatchWiring.cpp > logs/fix.patch` | 0 | 64-line patch (ledger: `logs/4b-ledger.txt`) |
| 4b: reverse it | `git apply -R logs/fix.patch` | 0 | `git status` then listed only the test file |
| 4b: rebuild | `cmake --build build --target zene PatcherCommandsTest -j4 > logs/build-3-4b-reverted.log 2>&1` | 0 | Built |
| 4b: must FAIL | `ctest -R '^PatcherCommandsTest$' --output-on-failure > logs/test-4b-mutation-red.log 2>&1` | 8 | Same assertion as RED: `'!PatchWiring::fromJson(overLimit, &parsed, &error)' returned FALSE`; 15 passed, 1 failed |
| 4b: restore | `git apply logs/fix.patch` | 0 | Three files modified again |
| 4b: rebuild | `cmake --build build --target zene PatcherCommandsTest -j4 > logs/build-4b-restored.log 2>&1` | 0 | Built |
| 4b: must PASS | `ctest -R '^PatcherCommandsTest$' -V > logs/test-5-reapplied.log 2>&1` | 0 | `Totals: 16 passed, 0 failed`; the slot `PASS` |
| Family build | `cmake --build build --target PatcherCanvasTest RoutingGraphTest RoutingGraphLiveTest -j4 > logs/build-5-family.log 2>&1` | 0 | Three targets built |
| Family tests | `ctest -R '^(PatcherCommandsTest\|PatcherCanvasTest\|RoutingGraphTest\|RoutingGraphLiveTest)$' -V > logs/test-6-family.log 2>&1` | 0 | 4/4 passed |
| Gates (6 file gates + doc figures) | `bash tests/fork-sources-gate.sh`, `bash tests/all-sources-reproduce.sh`, `bash tests/no-upstream-regression-gate.sh`, `tests/scripted/check-namespace`, `bash tests/no-tautology-gate.sh`, `python3 tests/doc-figures-gate.py` (each to its own `logs/gate-*.log`) | 0 each | PASS: 2818 fork-NEW / 1214 inherited / 49 tooling registered; list reproduces; every inherited change declared; 0 namespace errors; no tautology; `README.md: 935 ids / 78 groups` |
| Gate: file length | `bash tests/file-length-gate.sh --check > logs/gate-file-length-worktree.log 2>&1` (worktree) and the same in a base tree | 0 / 0 | PASS in both: no new over-500 file, no grandfathered file grew |
| Gate: complexity | `PYTHONPATH=<lizard 1.26.1 target> bash tests/complexity-gate.sh --check > logs/gate-complexity-worktree-lizard.log 2>&1` (worktree) and same in the base tree | 0 / 0 | PASS in both, with the same single pre-existing "improved" note; `fromJson` is not over CCN 10 |
| `feature_check.py` | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 1 | Environment failure BEFORE any ratchet row: see "Gate note" - its base-listing cache could not be created |

Affected-family test count: `PatcherCommandsTest` 16 of 16 QTest functions pass, plus
`PatcherCanvasTest`, `RoutingGraphTest`, `RoutingGraphLiveTest` 1 ctest each, 4/4 ctest tests passing.
Zero tests were not run.

### Gate note (unpiped exit code 1, environment only)

`feature_check.py` runs its six file gates (all PASS, logs in `build/feature-check/`) and then dies
computing the ratchet baselines:

```
bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36...' is not allowed
             in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
subprocess.CalledProcessError: returned non-zero exit status 97
```

Two lane conditions cause it, both outside the repository: `/home/kruzzzzy/.local/share/zene-bunny-fix`
is mounted read-only here (`touch gate-baselines/.writetest` → "Read-only file system"), so its
`gate-baselines/<base>.json` cache cannot be written, and the `git checkout --detach` it would use to
build that cache is refused by the lane guard. I did not work around either: the two ratchet gates
were run directly instead, in this worktree and in a base tree extracted with `git archive` from the
same base commit (`23cd3568d9a36b46186ada831ed4f536e29749f2`), and both PASS in both trees with the
same tool. `lizard` is not installed in this lane (`complexity-gate: lizard is not installed`, exit 2),
so the gate was given lizard 1.26.1 from a private `pip install --target` in the run folder - the gate
script itself was not edited. Base-tree ratchet logs: `logs/gate-file-length-base.log`,
`logs/gate-complexity-base-lizard.log`.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `logs/test-4b-mutation-red.log`, EXIT=8, `FAIL! : ... '!PatchWiring::fromJson(overLimit, &parsed,
  &error)' returned FALSE`. Restored: `logs/test-5-reapplied.log`, EXIT=0, `Totals: 16 passed, 0
  failed`. The first run on the unfixed tree is `logs/test-1-red.log`, EXIT=8, the same assertion. The
  reversal is `logs/fix.patch` (a diff of `include/PatchWiring.h` and `src/core/PatchWiring.cpp`
  only); `logs/4b-ledger.txt` holds `GIT_DIFF_EXIT=0`, `GIT_APPLY_R_EXIT=0`.
* **Deterministic.** No clock, sleep, thread or race: the slot builds two fixed `QJsonArray`s (4096 and
  4097 identical edges), calls the parser, and compares the command's typed refusal and the full
  `patcher.get_state` object. The fixture's values are constants and the render slots are unchanged.
* **At the cause and complete.** The one entry point for an untrusted array is `PatchWiring::fromJson`
  (`src/core/ControlCommandsPatcherEdit.cpp:322`, its only caller, reached from
  `patcher.set_wiring`, from the canvas at `src/gui/PatcherCanvas.cpp:259`, and from an inverse
  transaction replayed by `control.undo`). The refusal sits before the copy, so it covers every one of
  them. Siblings checked and deliberately left alone: `addEdge`/`linear` (internal derivation, capped
  wiring would truncate a chain's own wiring), `toJson` (would truncate), `patcher.get_state` (read
  only). No other command takes an `edges` array - `patcher.set_wiring` is the group's only writer.
* **No collateral damage.** Old projects are untouched: a patch is session state and is not saved into
  `<fxchain>` (`docs/PATCHER-GRAPH.md` §5), so no saved data can carry an over-limit array. The cap
  only applies to arrays a caller hands in; nothing else in the tree grows by it. The at-limit case is
  asserted so a legitimate large wiring is not rejected, and validation (refs, ports, cycles,
  duplicates, reachability) is unchanged. `PatcherCommandsTest` 16/16, `PatcherCanvasTest`,
  `RoutingGraphTest`, `RoutingGraphLiveTest` all pass.
* **Not ALREADY-FIXED or FALSE-POSITIVE.** The unbounded append was present at
  `src/core/PatchWiring.cpp:228` on this branch, with no check anywhere between the wire and the
  vector; the test above failed on the unmodified tree.
* **Undo / realtime / commands.** No command id, schema or description changed, so the
  `ControlCommandsSnapshot` canary is untouched; undo still records the same one inverse
  (`patcher.set_wiring` with the previous wiring), and a refusal writes nothing so it cannot add a
  step. `PatchWiring.cpp` runs only from the control command handler - no allocation, lock, wait or
  log is added to anything the audio thread runs, and `aPatchedBlockAllocatesNothing` passes.
* **Registration.** No new file: the product edit is in fork-NEW `include/PatchWiring.h` and
  `src/core/PatchWiring.cpp` (already in `tests/fork-sources.txt`), and the test edit is in the
  already-registered `tests/src/core/PatcherCommandsTest.cpp`, whose entry in
  `tests/upstream-modifications.txt` already covers this inherited test file. `fork-sources`,
  `all-sources-reproduce` and `no-upstream-regression` gates PASS (EXIT=0 each).

### Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-159` →
EXIT=1, `logs/submit-check-1.log`: `PASS` for "commits on the branch" (commit `583556392c`),
"working tree clean", "report", "tests added or changed", and the one `FAIL` is
`gates (feature_check.py)` - the environment failure above, not a gate the repository fails. Every
ASK item of that run is answered by the five bullets above: the regression's RED/GREEN exit codes,
determinism, cause and completeness, collateral damage, and the verdict's evidence.
`feature_check.py`'s own six file-gate rows all PASS when run directly, and its two ratchet rows PASS
when run directly in this tree and in a base tree; the remaining tool gap (no `lizard` in this lane)
was closed with a private install, not by editing the gate.

## Other findings

* `docs/PATCHER-GRAPH.md` §6 still quotes the line counts from the lane that wrote it
  (`PatchWiring.h` 161, `PatchWiring.cpp` 194, `PatcherCommandsTest.cpp` 497). Those are a historical
  record of that gate run, not a figure any gate reads, so they were left alone; the file is now
  longer.
* `src/core/ControlCommandsPatcherEdit.cpp:166` still carries `[[maybe_unused]]` on
  `wiringEdgesAreDistinct` - unreachable code retained by an earlier merge. Not touched here.
