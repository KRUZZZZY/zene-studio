FIXED

# cluster new-p21-53 - `rack.add_chain`'s undo removes the chain that call created, not the rack's newest

## Verdict: FIXED (real, at the cause)

The defect, at the base commit `8e48d6bd35` (`src/core/ControlCommandsRack.cpp:184-193`):

```cpp
const int mark = before;
addUndoStep(
    [channelIdText, mark]() {
        ...
        if (current->chainCount() <= mark) { return; }
        current->removeChain(current->chainCount() - 1);   // :191 - the NEWEST chain
    },
```

The step took back "whichever chain is last whenever the rack is longer than it was", which is the
chain the call created only while nothing else touched the rack. The command's own contract says
otherwise: `src/core/ControlReversibilityTableAction.cpp:285-292` - "action checkpoint: the
recorded undo step removes the chain the command created, through the same `Rack::removeChain`
`rack.remove_chain` uses". And an index is not an identity: `Rack::addChain` appends
(`src/core/Rack.cpp:203`) and `Rack::removeChain` closes the gap (`src/core/Rack.cpp:226-231`), so a
chain added after the call is the newest one and a chain removed BELOW the created one slides it
down. Both ends of that are now regression-tested.

## Fix (four product files)

- `include/Rack.h:138`, `:155`, `:157`, `:241-245` - a parallel chain now carries an identity the
  rack mints, and the rack can look a chain up by it:
  `addChain(quint64 token = 0)`, `chainToken(int) -> quint64`, `chainWithToken(quint64) -> int`.
  Tokens are minted in order, never reused, never persisted (a loaded project mints fresh ones).
- `src/core/Rack.cpp:87-101` - the two lookups; `:203-215` - `addChain` mints a token or takes the
  one it is re-created under; `:229` - `removeChain` drops that chain's token in the same place it
  drops the chain; `:262` - `clear`; `:451-453` - `loadSettings` mints one per loaded chain.
- `src/core/ControlCommandsRack.cpp:186-206` - the recorded step records `rack.chainToken(index)`
  of the chain the call made and keeps that identity for the life of the step: undo removes
  `chainWithToken(...)`'s index (nothing when the chain is already gone), and the redo re-creates the
  chain under the SAME token (`current->addChain(created)`), so a removal step - whose journal froze
  the same token when the chain was removed - still names one chain after an undo/redo round trip.
  The step is pushed after the chain exists, which is what lets it carry the identity.
- `src/core/ControlDeviceMoves.cpp:169-182` - `journalChainRemoval` (the one writer of a chain
  removal step, shared by `rack.remove_chain`) now carries the removed chain's token into the chain
  its undo re-creates. Without that, the reachable `add_chain` -> `remove_chain` -> undo -> undo
  sequence would leave a chain behind, so the identity survives a remove-and-put-back.

### The send-back this fix answers (round 1 -> round 2)

The first submission minted a FRESH identity on every redo
(`*created = current->chainToken(current->addChain())`). That broke the sequence
`add_chain` -> `remove_chain` -> undo x2 -> redo x2 -> undo x2: the undo of the removal put the chain
back under the identity the removal journal had frozen, the redo of the creation then made a chain
with a different identity, so the last undo - the creation's - found no chain to take back and left
the rack with one. The step now keeps its identity across redo, which is what the send-back asked
for, and `undoRemovalAfterRedoingBothSteps` covers the sequence step by step.

## Regression test

`tests/src/core/RackAddChainUndoTest.cpp` (new; registered at `tests/CMakeLists.txt:765-766`,
`tests/fork-sources.txt`, `tests/all-sources.txt`). It builds a real Engine, Mixer and racks and
drives the registered `rack.add_chain` / `rack.remove_chain` / `control.undo` / `control.redo`.

| path | test | without the fix | with the fix |
| --- | --- | --- | --- |
| normal | `undoRemovesTheChainTheCommandCreated` | pass | pass |
| reconfiguration A (a chain arrives after the call) | `undoLeavesALaterChainAlone` | **FAIL** - took the later chain | pass |
| reconfiguration B (a chain below goes, the created one slides) | `undoFollowsTheCreatedChainDownWhenALowerChainGoes` | **FAIL** - took the later chain | pass |
| failure (the created chain is already gone) | `undoWhoseChainIsAlreadyGoneRemovesNothing` | **FAIL** - removed the chain that slid into the slot | pass |
| redo | `undoAfterRedoRemovesTheChainTheRedoMade` | pass | pass |
| redo round trip: add -> remove -> undo x2 -> redo x2 -> undo x2 | `undoRemovalAfterRedoingBothSteps` | **FAIL** - the redo's new identity left the chain behind (round 2's for the redo half, `test-2-run.log`) | pass |
| honest sequence add -> remove -> undo -> undo | `undoingTheCreationAfterTheRemovalWasUndoneStillEmptiesTheRack` | pass | pass |
| audio thread | none of the new code is on it: `chainToken`/`chainWithToken` are control-thread const reads of the chain list, and `processAudioBuffer`/`canProcessThroughRack` are unchanged | - | - |
| exhaustion | undo with an empty stack/evicted step is unchanged (`control.undo`'s own typed refusals); the step now refuses when its chain is gone instead of taking another | - | - |

Determinism: no sleeps, no wall clock, no threads. Every slot calls a command synchronously through
`ControlRegistry::invoke`, so the assertions read the state the command left.

## Commands and exit codes

Round 1's logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-53.r1/logs` (rows 1-21);
round 2's, after the send-back, are in `.../new-p21-53.r2/logs` (rows 22-28) and are the ones for the
redo-identity change. Builds go through the lane's shared build guard, so `cmake --build` was the only
way to drive the tree (a direct `cmake -S . -B build` is refused by it with exit 97, r1 `build-1.log`).

| # | command | log | exit |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene -j4` (regenerates the makefiles for the new test target) | `build-2.log` | 0 |
| 2 | `cmake --build build --target RackAddChainUndoTest -j4` (RED: unfixed product code) | `build-3.log` | 0 |
| 3 | `cd build/tests && ctest -R RackAddChainUndoTest --output-on-failure` (RED) | `test-1.log` | **8** - 3 failed, 5 passed |
| 4 | `cmake --build build --target zene RackAddChainUndoTest -j4` (GREEN) | `build-4.log` | 0 |
| 5 | `cd build/tests && ctest -R RackAddChainUndoTest --output-on-failure` (GREEN) | `test-2.log` | 0 |
| 6 | `cmake --build build --target RackTest RackMacrosTest RackZonesTest RackZoneRoutingTest RackZoneFeedRunTest UndoHonestyTest UndoHonestyStateTest DeviceMovesUndoTest -j4` | `build-5.log` | 0 |
| 7 | `cd build/tests && ctest -R '^(RackTest\|RackMacrosTest\|RackZonesTest\|RackZoneRoutingTest\|RackZoneFeedRunTest\|UndoHonestyTest\|UndoHonestyStateTest\|DeviceMovesUndoTest\|RackAddChainUndoTest)$' --output-on-failure` | `test-4.log` | 0 - 9 of 9 passed |
| 8 | `git diff -- include/Rack.h src/core/Rack.cpp src/core/ControlCommandsRack.cpp src/core/ControlDeviceMoves.cpp > logs/fix.patch` | `fix.patch` | 0 (196 lines) |
| 9 | `git apply -R logs/fix.patch` (4b: product code reverted, test kept) | `test-5.log` | 0 (`EXIT_REVERSE=0`) |
| 10 | `cmake --build build --target zene RackAddChainUndoTest -j4` | `test-5.log` | 0 (`EXIT_BUILD=0`) |
| 11 | `cd build/tests && ctest -R '^RackAddChainUndoTest$' --output-on-failure` | `test-5-run.log` | **8** (`EXIT_TEST=8`) - the same 3 failures |
| 12 | `git apply logs/fix.patch` (fix restored) | `test-6.log` | 0 (`EXIT_APPLY=0`) |
| 13 | `cmake --build build --target zene RackAddChainUndoTest -j4` | `test-6.log` | 0 (`EXIT_BUILD=0`) |
| 14 | `cd build/tests && ctest -R '^RackAddChainUndoTest$' --output-on-failure` | `test-7.log` | 0 (`EXIT_TEST=0`) |
| 15 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the new test was staged) | `gates-1.log` | **1** - fork-sources and all-sources-reproduce: the recipe derives only tracked paths, and the new test file was untracked |
| 16 | `git add tests/src/core/RackAddChainUndoTest.cpp tests/CMakeLists.txt tests/fork-sources.txt tests/all-sources.txt include/Rack.h src/core/Rack.cpp src/core/ControlCommandsRack.cpp src/core/ControlDeviceMoves.cpp` (explicit paths, no `-A`) | `git-add.log` | 0 |
| 17 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-2.log` | 0 - `RESULT: PASS`, every gate PASS |
| 18 | experiment: the identity carry dropped (`current->addChain()` instead of `addChain(token)` at `src/core/ControlDeviceMoves.cpp:182`, everything else fixed), `cmake --build build --target RackAddChainUndoTest -j4` | `build-7.log` | 0 |
| 19 | `cd build/tests && ctest -R '^RackAddChainUndoTest$' --output-on-failure` without the carry | `test-8-run.log` | **8** - `undoingTheCreationAfterTheRemovalWasUndoneStillEmptiesTheRack` failed (7 passed, 1 failed) |
| 20 | carry restored (`current->addChain(token)`), `cmake --build build --target zene RackAddChainUndoTest -j4` | `build-8.log`, `test-9.log` | 0 |
| 21 | `cd build/tests && ctest -R '^RackAddChainUndoTest$' --output-on-failure` after the restore | `test-9-run.log` | 0 - 6 of 6 cases pass |
| 22 | r2: `cmake --build build --target RackAddChainUndoTest -j4` | `r2/build-1.log` | 0 (`EXIT_BUILD=0`) |
| 23 | r2: `cd build/tests && ctest -R '^RackAddChainUndoTest$' --output-on-failure` (7 cases, product code as committed) | `r2/test-1-run.log` | 0 (`EXIT_TEST=0`) |
| 24 | r2 negative control: `git diff 3c9ee69ef5 10c9e56840 -- src/core/ControlCommandsRack.cpp > logs/fix.patch` (this round's product delta only), then `git apply -R logs/fix.patch` | `r2/fix.patch`, `r2/test-2.log` | 0 (`EXIT_DIFF=0`, `EXIT_REVERSE=0`) |
| 25 | r2: `cmake --build build --target RackAddChainUndoTest -j4` with the redo hunk reverted | `r2/build-2.log` | 0 (`EXIT_BUILD=0`) |
| 26 | r2: `cd build/tests && ctest -R '^RackAddChainUndoTest$' --output-on-failure` with the redo hunk reverted | `r2/test-2-run.log` | **8** (`EXIT_TEST=8`) - only `undoRemovalAfterRedoingBothSteps` fails: "undoing the creation after both steps were redone took nothing back" (8 passed, 1 failed) |
| 27 | r2: `git apply logs/fix.patch` (redo identity restored), `cmake --build build --target zene RackAddChainUndoTest -j4` | `r2/test-3.log`, `r2/build-3.log` | 0 (`EXIT_APPLY=0`, `EXIT_BUILD=0`) |
| 28 | r2: `cd build/tests && ctest -R '^RackAddChainUndoTest$' --output-on-failure` after the restore | `r2/test-3-run.log` | 0 (`EXIT_TEST=0`) - 7 of 7 cases pass |
| 29 | r2: `cmake --build build --target RackTest RackMacrosTest RackZonesTest RackZoneRoutingTest RackZoneFeedRunTest UndoHonestyTest UndoHonestyStateTest DeviceMovesUndoTest -j4` and `ctest -R '^(...|RackAddChainUndoTest)$' --output-on-failure` | `r2/build-4.log`, `r2/test-4-run.log` | 0, 0 - 9 of 9 passed |
| 30 | r2: `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` on the committed tree (9 changed files) | `r2/gates-1.log` | 0 - `RESULT: PASS`, every gate PASS |

The wider `ctest -R "Rack|Undo"` run (`test-3.log`, exit 8) is recorded as it happened: 30 of its 35
entries were `Not Run` because those test binaries are not built in this lane's tree, and the three
that ran and failed are the python `ControlDrumRackPads` / `ControlDrumRackChains` /
`ControlUndoStructuralTranscript` scripts, which refuse the tree with "build lists no loadable
audiofileprocessor module" - this lane's build has no plugin modules, so they cannot pass here for a
reason unrelated to this change. Run 7 above is the family these files belong to.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Round 1 (the whole fix reverted): `ctest -R '^RackAddChainUndoTest$'` exit **8** (3 of 6 test
  functions failed, `r1/test-5-run.log`); restored and rebuilt: exit **0** (`r1/test-7.log`). The pass
  before the fix is not vacuous either: the RED run of the same binary is `r1/test-1.log`, exit 8,
  same three failures. Round 2 (only this round's product delta reverted - the redo reusing the step's
  token, `r2/fix.patch`): exit **8**, and the ONE failing case is the new
  `undoRemovalAfterRedoingBothSteps` (`r2/test-2-run.log`); restored and rebuilt: exit **0**, 7 of 7
  cases pass (`r2/test-3-run.log`). That is the reviewer's own reproduction, caught by the test.
- **The send-back's sequence is the reviewed defect, and it is fixed at the cause.** Redo now
  re-creates the chain under the identity the step recorded (`addChain(created)`,
  `src/core/ControlCommandsRack.cpp:205`) instead of minting a new one, so the removal step's
  journal - which froze that identity - and the creation step name the same chain after
  `add -> remove -> undo x2 -> redo x2 -> undo x2`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** Every case calls the
  registered command synchronously (`ControlRegistry::invoke`) or the rack's own API
  (`Rack::addChain` / `Rack::removeChain`, the same calls the commands make) and then reads the
  state the call left. There is no thread, no timer and no `QTest::qWait`; no seam or injected clock
  is needed because nothing here is time- or order-dependent beyond the order of the calls the test
  itself makes. The only captured values are the chain indexes and `EffectChain*` the rack handed
  back, plus the fixed channel numbers (one mixer channel per case, so the cases cannot interfere).
- **The fix is at the cause and complete: every caller and sibling checked.**
  - `Rack::addChain` callers: `rack.add_chain` (fixed), `rack.wrap`'s `addWrappingChain`
    (`src/core/ControlCommandsRackWrap.cpp:91-111`, still mints a fresh identity - its own step
    trims a chain count and needs no identity), `journalChainRemoval`'s inverse
    (`src/core/ControlDeviceMoves.cpp:182`, now re-creates under the recorded token), and tests -
    the default argument keeps all of them source-compatible.
  - `Rack::removeChain` callers are unchanged; the token is erased in the same call, so
    `chainToken()`/`chainWithToken()` stay index-aligned on all four paths that touch
    `m_parallelChains` (`Rack.cpp:208`, `:228`, `:261`, `:451`). A re-creation passes an existing
  token through the same call, which cannot leave the two vectors out of step: the token push and the
  chain push are two lines of the same function.
  - `journalChainRemoval` is the one shared writer of a chain-removal step (`rack.remove_chain`,
    `UndoHonestyStateTest`'s direct call); it answers the same, and its step now also carries the
    identity. That carry is MEASURED, not assumed: with only that line dropped (`addChain()` instead
    of `addChain(token)`), the honest-sequence case fails - `ctest` exit 8, `test-8-run.log` - and
    with it restored the binary is green again (`test-9.log`, exit 0).
  - Siblings the completion check names, from the one command file the diff touches
    (`src/core/ControlCommandsRack.cpp`), each checked against the new field:
    - `rack.add_chain` - the subject of this fix.
    - `rack.remove_chain` - calls `journalChainRemoval`, which now records the removed chain's token
      for its own inverse; the removal itself, its reply and its reversibility class are unchanged.
    - `rack.get_state` - reports `chain_count` and per-chain device counts; it never names a chain by
      identity, and the token is not reported (the wire shape is unchanged).
    - `rack.set_selected`, `rack.split` - a selection index and a split mode; neither stores a chain
      identity, and `Rack::setSelectedChain` / `Rack::setSplit` are untouched.
    - `rack.macro_add`, `rack.macro_remove`, `rack.macro_set`, `rack.macro_set_pair`,
      `rack.macro_target_add`, `rack.macro_target_remove` - macros and their targets live in
      `RackMacros` and never touch `m_parallelChains` or `m_chainTokens`; their own undo still
      records a macro index (a separate, pre-existing shape, listed under Other findings).
    - `rack.layer_add`, `rack.layer_remove`, `rack.layer_set`, `rack.layer_zone_add`,
      `rack.layer_zone_remove`, `rack.layer_zone_set`, `rack.layers` - the layering commands address
      devices and zones, not rack chains; they do not read the token vector.
    - `rack.zone_add`, `rack.zone_remove`, `rack.zone_resolve`, `rack.wrap` - zones own their list and
      their reindexing already runs inside `Rack::removeChain`; `rack.wrap` calls
      `Rack::addChain()` with the default (fresh) token and its own step trims a chain count, which
      is unchanged. None of these can observe the new field, and none changed behaviour.
- **A re-created chain cannot collide with a live one.** `Rack::addChain(token)` reuses a token
  only where that chain is gone (the redo of a creation whose undo removed it, or the undo of a
  removal): `m_nextChainToken` still only moves up (`src/core/Rack.cpp:209-213`), so no later fresh
  chain can take an identity that is already in use, and `chainWithToken` therefore names at most one
  chain. The two round-2 sequences (undo/redo of a creation, undo/redo of a removal) are both test
  cases.
- **No collateral damage: old projects and saved data load exactly as before.** Tokens are run-local
  and are never written: `saveSettings` (`src/core/Rack.cpp:404-425`) is untouched, so a saved
  project is byte-identical, and `loadSettings` mints fresh identities for the chains it reads. No
  limit or check was added - the step removes exactly the chain it created and nothing else, where
  before it removed the last one. The one collateral path the identity could have broken
  (`add_chain` -> `remove_chain` -> undo -> undo) is a test case of its own and passes.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code.** Not applicable - the verdict is
  FIXED, and the defect's code is cited above (`ControlCommandsRack.cpp:184-193` at the base
  commit) against the contract at `ControlReversibilityTableAction.cpp:285-292`.
- **The completion check itself.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py
  <worktree> new-p21-53` prints every mechanical item PASS (commits, clean tree, report, tests,
  registration, gates) and these ASK items, each answered above and in the sibling list; its last
  line is `RESULT: PASS - submit`, exit 0 - re-run after each report edit; round 1's runs are
  `r1/submit-1.log`..`r1/submit-4.log`, round 2's is `r2/submit-1.log`.

## Other findings

- `rack.macro_add` (`src/core/ControlCommandsRackMacros.cpp:150-160`) and `rack.zone_add` record the
  list INDEX of the macro/zone they create and remove it by that index on undo - the same class of
  defect as this one for the macro and zone lists. Out of this finding's scope; not changed.
- `ControlCommandsRackWrap.cpp:96-110`'s wrap step trims `while (chainCount() > chains)`, and
  `journalChainRemoval`'s redo removes `index` unconditionally: both are positional, like the code
  this finding fixed. Not changed here.
- `tests/control-drum-rack-pads.py`, `tests/control-drum-rack-chains.py` and
  `tests/control-undo-structural-transcript.py` fail in this lane's build tree with "build lists no
  loadable audiofileprocessor module" because no plugin modules are built there (pre-existing,
  unrelated to this change).
