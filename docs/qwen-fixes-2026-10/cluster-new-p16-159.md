FIXED

new-p16-159: PatchWiring JSON parsing has no edge-count limit

## Verdict: REAL, fixed at the parse boundary

`PatchWiring::fromJson` appended every entry of the caller's array to a `std::vector<PatchEdge>`
with no bound. The append is `parsed.addEdge(edge);` at `src/core/PatchWiring.cpp:228`, inside the
loop at `src/core/PatchWiring.cpp:207`, and the builder itself is unbounded
(`include/PatchWiring.h:145`, `void addEdge(...) { m_edges.push_back(edge); }`). The only caller is
`patcher.set_wiring`'s argument reader: `src/core/ControlCommandsPatcherEdit.cpp:307` reads
`args.value("edges")` and `src/core/ControlCommandsPatcherEdit.cpp:322` hands it to `fromJson`
(read this session at `ControlCommandsPatcherEdit.cpp:302-336`). Nothing between the wire and the
vector bounds the array: the socket caps the request *line*
(`include/ControlServer.h:83`, `MaxRequestLineBytes = 1024 * 1024`) and the argument reader only
checks that the value is an array, so one request could turn its whole array into a second copy on
the control thread, and `control::validateWiring` then walked that copy edge by edge
(`src/core/ControlCommandsPatcherEdit.cpp:271-302`). The same function is reachable from the GUI
canvas (`src/gui/PatcherCanvas.cpp:259` sends the wiring through this command) and from an inverse
transaction replayed by `control.undo` (`ControlCommandsPatcherEdit.cpp:414`).

The header stated three bounds on the type's behaviour but no maximum edge count, so the finding's
premise held on this branch. The unbounded append was present; the regression test below fails
against the tree with the product change reverted (RED, exit 8).

## The fix

* `include/PatchWiring.h:137` - `static constexpr int MaxEdges = 4096;`, with the bound's contract in
  its doc comment: it is enforced in `fromJson` and deliberately NOT in `addEdge()` or `linear()`,
  because `linear()` derives a chain's own wiring from its effect list and a bound there would
  silently truncate that derivation instead of refusing a request.
* `include/PatchWiring.h:168` - `fromJson`'s contract now names the refusal.
* `src/core/PatchWiring.cpp:197` - `if (array.size() > MaxEdges)` refuses BEFORE the loop, so a
  refusal costs the array that already exists rather than the copy it would have made, and the
  destination wiring is untouched (the existing "parse into a local first" rule at
  `src/core/PatchWiring.cpp:204-206`).

4096 is the fork's own shape for a per-request array cap (`src/core/ControlCommandsClipControllers.cpp:46`,
`MaxPoints = 4096`) and is far above any chain a chain graph can hold: the node set is one input node
plus one node per effect, one input port each, so a wiring has at most one edge per effect. Nothing
internal is capped: `linear(effectCount)` still builds a wiring for any chain, and a wiring built by it
is unaffected - only an array handed in by a caller is measured.

`docs/PATCHER-GRAPH.md` §4 lists the cap beside the other typed refusals. No command id, schema or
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

Test matrix, as run this session: **normal path** - 4096 edges parse, and the other 15 slots of the
file (small wirings, the derived wiring, the render) are unchanged; **failure** - 4097 refused with
the limit named, destination untouched; **exhaustion** - the command path refuses 4097 typed
`invalid_args` with the state unchanged (a full `readState()` comparison); **reconfiguration** - the
authored wiring still survives `EffectChain::rebuildRoutingGraph()`
(`theAuthoredWiringSurvivesADerivedRebuild`), and the canvas sibling still drives the same command
(`PatcherCanvasTest` passes); **audio thread** - no audio-path code is touched: `PatchWiring.cpp` is
data and parsing only, the parser runs in the control command handler, and the file's zero-allocation
slot (`aPatchedBlockAllocatesNothing`) still passes; **platforms** - standard C++20 and Qt JSON in
shared core, the size is formatted through `qlonglong` so Qt 5's `int`-returning `QJsonArray::size()`
stays portable, no platform API and no `windows.h` name. `PatchWiring.h` was changed, so both `zene`
and `PatcherCommandsTest` were rebuilt.

## Commands and exit codes (all run this session)

`WT=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-159`,
`L=/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-159.r1/logs`. `ctest` runs from `build/tests`.

| Step | Command | EXIT | Observed |
| --- | --- | --- | --- |
| product patch out | `git diff 583556392c^ 583556392c -- include/PatchWiring.h src/core/PatchWiring.cpp > $L/fix-2.patch` | 0 | 64-line patch |
| reverse applies | `git apply -R --check $L/fix-2.patch` | 0 | clean |
| REVERT product change | `git apply -R $L/fix-2.patch` | 0 | `git status --short` listed only ` M include/PatchWiring.h`, ` M src/core/PatchWiring.cpp` (`$L/4b-ledger-2.txt`) |
| build, no fix | `cmake --build build --target PatcherCommandsTest -j4 > $L/build-9-red.log 2>&1` | 0 | Built |
| **RED** | `ctest -R '^PatcherCommandsTest$' --output-on-failure > $L/test-7-red.log 2>&1` | **8** | `FAIL!  : PatcherCommandsTest::anEdgesArrayIsRefusedBeyondTheDocumentedLimit() '!PatchWiring::fromJson(overLimit, &parsed, &error)' returned FALSE.`; `Totals: 15 passed, 1 failed` |
| RESTORE product change | `git apply $L/fix-2.patch` | 0 | `git status --short` empty and `git diff --stat` empty - the tree is byte-identical to `HEAD` again |
| build, with fix | `cmake --build build --target zene PatcherCommandsTest -j4 > $L/build-10-green.log 2>&1` | 0 | Built |
| **GREEN** | `ctest -R '^PatcherCommandsTest$' -V > $L/test-8-green.log 2>&1` | **0** | `PASS   : PatcherCommandsTest::anEdgesArrayIsRefusedBeyondTheDocumentedLimit()`; `Totals: 16 passed, 0 failed` |
| family build | `cmake --build build --target PatcherCanvasTest RoutingGraphTest RoutingGraphLiveTest -j4 > $L/build-11-family.log 2>&1` | 0 | three targets built |
| family tests | `ctest -R '^(PatcherCommandsTest\|PatcherCanvasTest\|RoutingGraphTest\|RoutingGraphLiveTest)$' -V > $L/test-9-family.log 2>&1` | 0 | 4/4 ctest tests passed; QTest totals 16 / 29 / 9 / 14, 0 failed |
| six file gates | `bash tests/fork-sources-gate.sh`, `bash tests/all-sources-reproduce.sh`, `bash tests/no-upstream-regression-gate.sh`, `tests/scripted/check-namespace`, `bash tests/no-tautology-gate.sh`, `python3 tests/doc-figures-gate.py`, one per log in `$L/gate2-*.log`, exit codes in `$L/gate2-summary.log` | **0 each** | 2818 fork-NEW / 1214 inherited / 49 tooling; list reproduces; every inherited change declared; 0 namespace errors; no tautology; `README.md: 935 ids / 78 groups` |
| file-length ratchet | `bash tests/file-length-gate.sh --check > $L/gate-file-length-worktree-2.log 2>&1` | 0 | `PASS (check mode: no regressions; baseline not written)` |
| complexity ratchet | `PYTHONPATH=$L/lizard-pkg bash tests/complexity-gate.sh --check > $L/gate-complexity-worktree-2.log 2>&1` | 0 | `PASS (check mode: no regressions...)`; no `REGRESSION:` line at all, so `fromJson` did not cross CCN 10 |
| gates as one command | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $L/gates-2.log 2>&1` | **1** | six gates ran (fresh logs in `build/feature-check/`, all PASS) then a traceback in `base_listings()`; see "Gate environment" |

Affected-family test count: `PatcherCommandsTest` 16 of 16 QTest functions pass, plus
`PatcherCanvasTest`, `RoutingGraphTest`, `RoutingGraphLiveTest` 1 ctest each, 4/4 ctest tests passing.
Zero tests were not run.

## Gate environment: the one FAIL, and why it is not a repository failure

`feature_check.py` exits 1 in this lane, reproducibly, before it can print its table. It runs the six
file gates first (their logs are rewritten in `build/feature-check/` and all six PASS), then calls
`base_listings()` at `feature_check.py:83`, which at `feature_check.py:60` runs

```
git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2
```

and dies: `subprocess.CalledProcessError: ... returned non-zero exit status 97`, because that command is
refused by the lane's git shim (`bunny-guard: ... is not allowed in a Bunny lane`). Checked directly this
session instead of assumed:

* `touch /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/.writetest` -> `Read-only file
  system`, exit 1; the same in `gate-baselines/tree`. The baseline cache cannot be written here, and
  `gate-baselines/23cd3568d9a36b46186ada831ed4f536e29749f2.json` does not exist.
* `git` on `PATH` is `/home/kruzzzzy/.local/share/zene-bunny-fix/bunny/shims/git`, which denies
  `checkout --detach` (and `worktree`, `switch`, ...) by design.
* The tool that is supposed to prevent exactly this says so itself: `warm_feature_baselines.py`'s own
  docstring - "Inside a lane jail that directory is read-only and the bunny git guard refuses the
  checkout, so every review whose base was not yet cached got 'feature_check.py exited 1' (105 of 733
  reviews by 2026-11-25)". It is meant to be run by `kads-feature-baselines.timer`, which does not
  exist in this environment (`systemctl --user list-timers` is empty; no unit file on disk).

I did not work around either leg: no copied `git`, no hand-written baseline JSON, no gate edit. Instead
every row the table would contain was produced by running the same gate commands directly - the six file
gates (exit 0 each) and both ratchet gates in check mode (exit 0 each, no `REGRESSION:` line at all, so
the "NEW item in your files" comparison is empty by construction). `lizard`, which the complexity gate
needs and which this lane does not ship, was installed into `$L/lizard-pkg` with
`pip install --target ... lizard==1.26.1` and given on `PYTHONPATH`; the gate script itself was not
edited. All eight rows PASS; the single `FAIL` in the completion check is this environment defect, not a
gate the repository fails.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `$L/test-7-red.log`, EXIT=8, `FAIL!  : PatcherCommandsTest::anEdgesArrayIsRefusedBeyondTheDocumentedLimit()
  '!PatchWiring::fromJson(overLimit, &parsed, &error)' returned FALSE.`, `Totals: 15 passed, 1 failed`.
  Restored: `$L/test-8-green.log`, EXIT=0, `Totals: 16 passed, 0 failed`, the slot `PASS`. The reversal is
  `$L/fix-2.patch`, a diff of `include/PatchWiring.h` and `src/core/PatchWiring.cpp` only; the ledger
  `$L/4b-ledger-2.txt` holds `GIT_APPLY_R_EXIT=0` and `GIT_APPLY_EXIT=0`, and `git status --short` was
  empty after the restore.
* **Deterministic.** No clock, sleep, thread or race: the slot builds two fixed `QJsonArray`s (4096 and
  4097 identical edges), calls the parser, and compares the command's typed refusal and the full
  `patcher.get_state` object. The fixture's values are constants, the parser is pure, and the render
  slots are unchanged. The run took 511 ms (RED) and 503 ms (GREEN) of QTest time with no waiting.
* **At the cause and complete.** The one entry point for an untrusted array is `PatchWiring::fromJson`
  (`src/core/ControlCommandsPatcherEdit.cpp:322`, its only caller, reached from `patcher.set_wiring`,
  from the canvas at `src/gui/PatcherCanvas.cpp:259`, and from an inverse transaction replayed by
  `control.undo`). The refusal sits before the copy, so it covers all of them; `MaxEdges` is referenced
  only by the header and `src/core/PatchWiring.cpp:197,201` (checked with a tree-wide search this
  session). Siblings checked and deliberately left alone: `addEdge`/`linear` (internal derivation, a cap
  there would truncate a chain's own wiring), `toJson` (would truncate), `patcher.get_state` (read only).
  No other command takes an `edges` array - `patcher.set_wiring` is the group's only writer.
* **No collateral damage.** Old projects are untouched: a patch is session state and is not saved into
  `<fxchain>` (`docs/PATCHER-GRAPH.md` §5), so no saved data can carry an over-limit array. The cap only
  applies to arrays a caller hands in; nothing else in the tree grows by it. The at-limit case is asserted
  so a legitimate large wiring is not rejected, and validation (refs, ports, cycles, duplicates,
  reachability) is unchanged. `PatcherCommandsTest` 16/16, `PatcherCanvasTest`, `RoutingGraphTest`,
  `RoutingGraphLiveTest` all pass (EXIT=0).
* **Not ALREADY-FIXED or FALSE-POSITIVE.** The unbounded append was present
  (`src/core/PatchWiring.cpp:228` on this tree, loop at `:207`), with no check anywhere between the wire and
  the vector, and the regression test failed on the reverted tree (EXIT=8) before it passed (EXIT=0).
* **Undo / realtime / commands.** No command id, schema or description changed, so the
  `ControlCommandsSnapshot` canary is untouched; undo still records the same one inverse
  (`patcher.set_wiring` with the previous wiring), and a refusal writes nothing, so it cannot add a step.
  `PatchWiring.cpp` runs only from the control command handler - no allocation, lock, wait or log is
  added to anything the audio thread runs, and `aPatchedBlockAllocatesNothing` passes.
* **Registration.** No new file: the product edit is in fork-NEW `include/PatchWiring.h` and
  `src/core/PatchWiring.cpp` (already in `tests/fork-sources.txt`), and the test edit is in the
  already-registered `tests/src/core/PatcherCommandsTest.cpp`, whose entry in
  `tests/upstream-modifications.txt` already covers this inherited test file. `fork-sources`,
  `all-sources-reproduce` and `no-upstream-regression` gates PASS (EXIT=0 each, this session).

### Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $WT new-p16-159` ->
EXIT=1, `$L/submit-check-3.log`, run on commit `eb17e19890` with a clean tree:

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p16-159.md
  PASS  tests added or changed - tests/src/core/PatcherCommandsTest.cpp
  FAIL  gates (feature_check.py)
RESULT: FAIL - 1 item(s) to fix before submitting
```

The single `FAIL` is the environment defect in "Gate environment" above: `feature_check.py` cannot
compute a ratchet baseline inside this lane (`$L/gates-2.log`, EXIT=1, traceback in
`base_listings()`), while all eight rows it would print PASS when run directly (six file gates
EXIT=0 each, `$L/gate2-summary.log`; file-length EXIT=0; complexity EXIT=0). It is not something a
change to the repository can clear, and I did not fake the row. Outside the lane it clears with
`python3 ~/.local/share/zene-bunny-fix/qwen/warm_feature_baselines.py`, which is the tool written for
exactly this case. The five ASK items are answered by the five bullets above with the exit codes and
log names quoted from this session's runs.

## Other findings

* The first build attempt of `zene` in this session failed at link time:
  `ld: ../zene: warning: allocated section '.text' not in segment` ... `ld: final link failed: bad value`,
  make `Error 2` (`$L/build-6-state.log`, EXIT=2). It did not reproduce: rebuilding the same target
  without any source change succeeded, `$L/build-8-zene-retry.log`, EXIT=0, and the later
  `zene` + `PatcherCommandsTest` build also succeeded (`$L/build-10-green.log`, EXIT=0). The change in
  this cluster touches no link input, so this looks like a toolchain/environment fault (92 % full root
  filesystem) rather than a regression.
* `docs/PATCHER-GRAPH.md` §6 still quotes the line counts from the lane that wrote it
  (`PatchWiring.h` 161, `PatchWiring.cpp` 194, `PatcherCommandsTest.cpp` 497). Those are a historical
  record of that gate run, not a figure any gate reads, so they were left alone; the files are longer now.
* `src/core/ControlCommandsPatcherEdit.cpp:166` still carries `[[maybe_unused]]` on
  `wiringEdgesAreDistinct` - unreachable code retained by an earlier merge. Not touched here.
* The completion check's `gates` row cannot pass in this lane for any branch whose base commit is not in
  `qwen/gate-baselines/`; the fix belongs to `kads-feature-baselines.timer`, not to a fix branch.
