FALSE-POSITIVE

# new-p22-55 — rack commands pass unchecked indices to Rack::chain

Verdict: **FALSE-POSITIVE**. The finding is right that both handlers hand the raw `chain`
argument to `rack.chain`, and wrong that this can reach a bad index: `Rack::chain` is
bounds-checked, both handlers test its answer and refuse with a typed error, and an
argument beyond `int` never reaches either handler at all. A run-time probe that drives the
finding's exact case (`-2` and `2147483647`) on the unmodified tree passes; the same probe
fails when the accessor's bound is removed, so the probe is live, and nothing on this branch
needs changing.

## The claim, checked against this tree

The finding (`src/core/ControlCommandsRack.cpp:290`, historical line number, unchanged):
`remove_chain` special-cases only chain 0 and `set_selected` only `Rack::Parallel`, so "other
negative or huge indices are passed to `rack.chain`" and should be bounds-checked against
`0..chainCount()-1` (and -1).

The premise is that `Rack::chain` is a raw accessor. It is not — it is the bounds-checked
one:

- `src/core/Rack.cpp:80-85` — `Rack::chain(int index)`: `0` returns the channel's own chain,
  `index < 1 || index > static_cast<int>(m_parallelChains.size())` returns `nullptr`, and only
  then `m_parallelChains[index - 1]`. A `-2` takes the second branch; a huge value takes it
  too (comparison, no arithmetic and no narrowing). `Rack::removeChain` (`:192-194`) guards
  again with the same condition.

Both doors in the finding already test that answer:

- `remove_chain` — `src/core/ControlCommandsRack.cpp:290-297`:
  `EffectChain* chain = rack.chain(index); if (chain == nullptr) { return ControlResult::failure(ControlErrorKind::NotFound, "the rack has no chain %1 (it has %2)"); }`
  The `journalRemoval` (`:226`) and `rack.removeChain` (`:303`) calls sit *after* that return.
- `set_selected` — `src/core/ControlCommandsRack.cpp:359-364`:
  `if (index != Rack::Parallel && rack.chain(index) == nullptr)` → `InvalidArgs`
  "'chain' %1 is neither -1 (parallel) nor a chain of this rack (0..%2)". `Rack::Parallel` is
  `-1` (`include/Rack.h:111`), so `-2` and `INT_MAX` are both refused. This is the intended
  contract, documented on the engine: "An index that is not a chain leaves the rack un-wired
  rather than guessing" (`include/Rack.h:137-141`), and the surface refuses instead of leaving
  the rack silently un-wired.

A value outside `int` cannot reach either handler:

- the declared argument is `integerProperty(std::numeric_limits<int>::lowest(),
  std::numeric_limits<int>::max())` for both commands (`src/core/ControlCommandsRack.cpp:263-264`,
  `:334-335`);
- `ControlSchema` requires a whole number for `integer` (`src/core/ControlSchema.cpp:50-53`) and
  enforces `minimum`/`maximum` (`:84-100`);
- the registry validates the arguments **before** the handler
  (`src/core/ControlRegistry.cpp:255-259`), so `1e300` is refused as `InvalidArgs` with the
  handler never entered;
- `chainArg` (`src/core/ControlCommandsRack.cpp:66-79`) is the second guard inside the handler:
  non-finite, fractional or out-of-`int` doubles are refused rather than narrowed.

Two halves of the finding are already pinned by committed tests, which is why this is a
false positive rather than a missing test:

- `tests/src/core/RackMacrosTestParts2.h:232-270`
  (`RackMacrosTest::integerIndexArgumentsAreBoundedToInt`) — asserts the `minimum`/`maximum` of
  the `chain` argument of `rack.remove_chain` **and** `rack.set_selected` are exactly
  `int` min/max, and that `int` max + 1 is refused with `InvalidArgs`.
- `tests/src/core/RackMacrosTestParts2.h:136-139`
  (`RackMacrosTest::theSurfaceRefusesWhatCannotExist`) — `rack.set_selected` with a chain that
  does not exist is `InvalidArgs`; with chain 0, `rack.remove_chain` is `Refused` (`:141-145`).

## Runtime check (run in this session)

A temporary probe (never committed; reverted with `git checkout -- tests/src/core/RackMacrosTestParts2.h`)
added the finding's exact case to `RackMacrosTest::theSurfaceRefusesWhatCannotExist`: for
`chain = -2` and `chain = INT_MAX`, `rack.set_selected` must fail with `InvalidArgs` and
`rack.remove_chain` with `NotFound`; for `1e300` and `-1e300` both must fail with `InvalidArgs`;
then `rack.get_state` must still report `chain_count == 2` and the same `selected`. No sleeps,
no timing, no threads — the commands are driven synchronously through the registry.

| run | state of the tree | log | EXIT |
|---|---|---|---|
| build-1 | probe added, product code untouched | build-1.log | 0 |
| test-1 | `ctest -R RackMacrosTest` | test-1.log | 0 (1/1 passed) |
| build-2 | negative control: `Rack::chain`'s bound temporarily deleted | build-2.log | 0 |
| test-3 | `ctest -R RackMacrosTest` | test-3.log | 8 (1/1 failed, `FAIL!` at `RackMacrosTestParts2.h(138)`: `'!badSelection.ok' returned FALSE`) |
| build-3 | bound restored from git | build-3.log | 0 |
| test-4 | `ctest -R RackMacrosTest` | test-4.log | 0 (1/1 passed) |
| build-4 | probe reverted | build-4.log | 0 |
| test-5 | `ctest -R RackMacrosTest`, committed state | test-5.log | 0 (1/1 passed) |

`test-3.log` is the important one: with the accessor's bound removed, `rack.set_selected` with
chain `-2` was **accepted**, and the probe caught it at its first assertion. The finding's
precondition, if it held, would be visible in exactly that line. It is not, with the tree as
committed.

`git diff` for the whole worktree after the revert is empty — no product file changed.

## Sibling audit (every other path into the same accessor)

- `src/core/ControlCommandsRackMacros.cpp:288-296` — `chain`/`effect` are read through
  `intArg` (range-checked) and then `RackMacros::effectOfTarget` refuses `chain < 0`
  (`src/core/RackMacros.cpp:50-57`) and `chain >= rack.chainCount()` (`:58-64`) before
  `rack.chain` (`:62`).
- `src/core/ControlCommandsRackZones.cpp:138` — `isValidRackZone(zone, rack.chainCount())`
  before anything is stored; `src/core/RackZones.cpp:63-75` rejects a chain outside the rack
  (and the loader does the same for project data, `:254-255`).
- `src/core/ControlCommandsRackWrap.cpp:167-174` — `index = rack.chainCount()` (a fresh chain)
  and the re-creation lambda tests `index < current->chainCount()`.
- `src/core/ControlRackSupport.cpp:242-248` (`rackState`) and
  `src/core/ControlCommandsHandoff.cpp:72`, `src/core/ControlCommandsLowLatency.cpp:95`,
  `src/core/ControlDeviceSupport.cpp:313`, `src/core/ControlCommandsIdContract.cpp:66`,
  `src/core/ControlStructuralSupport.cpp:563`, `src/core/MissingDevices.cpp:254`,
  `src/core/MixerStrip.cpp:296`, `src/core/AutomationLatency.cpp:84` — all iterate
  `0..chainCount()-1` and pass indices produced by that loop.
- `src/core/ControlCommandsRack.cpp:226` (`journalRemoval`) is called from `:302`, after the
  `nullptr` return at `:291-297`, with the same index in hand.

## Commands and exit codes (unpiped, from this session's logs)

```
cmake --build build --target RackMacrosTest -j4 > .../logs/build-1.log 2>&1        EXIT=0
cd build/tests && ctest -R RackMacrosTest --output-on-failure > .../logs/test-1.log EXIT=0
cmake --build build --target RackMacrosTest -j4 > .../logs/build-2.log 2>&1        EXIT=0
cd build/tests && ctest -R RackMacrosTest --output-on-failure > .../logs/test-3.log EXIT=8
cmake --build build --target RackMacrosTest -j4 > .../logs/build-3.log 2>&1        EXIT=0
cd build/tests && ctest -R RackMacrosTest --output-on-failure > .../logs/test-4.log EXIT=0
cmake --build build --target RackMacrosTest -j4 > .../logs/build-4.log 2>&1        EXIT=0
cd build/tests && ctest -R RackMacrosTest --output-on-failure > .../logs/test-5.log EXIT=0
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-1.log   EXIT=0
```

The log folder is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-55.r1/logs`.

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit
codes).** There is no product change to revert: the verdict is FALSE-POSITIVE and `git diff`
is empty. The equivalent proof is the negative control above: the probe passes on the tree as
committed (`test-1.log` EXIT=0) and fails when the one guard it exercises is deleted
(`test-3.log` EXIT=8, `FAIL!` at `RackMacrosTestParts2.h(138)`), then passes again when the
guard is restored (`test-4.log` EXIT=0). The probe was temporary and is not part of the
commit; the branch keeps product and test files exactly as they were.

**? The test is deterministic: no wall-clock timing, sleeps or races.** The probe drove
`rack.set_selected`, `rack.remove_chain` and `rack.get_state` synchronously through
`revtest::run` with literal injected values (`-2`, `std::numeric_limits<int>::max()`, `1e300`,
`-1e300`, chain 0). No `QTest::qWait`, no sleeps, no threads, no timers; the only ordering is
`initTestCase` then the slots, which is how the existing suite already runs.

**? The fix is at the cause and complete: every caller and sibling of what you changed was
checked.** Nothing was changed. The sibling audit above covers every other caller of
`Rack::chain` in the rack family (macros, zones, wrap, state, handoff, id contract, structural
support, missing devices, mixer strip, automation latency) and each either loop-bounds its
index or refuses before the call.

**? No collateral damage: old projects and saved data still load as before, and any limit or
check you added does not hit other callers that legitimately exceed it.** No file under
`src/`, `include/` or `plugins/` changed, so no load path, save path or limit changed. Project
data with a `selected` that names no chain still loads exactly as before
(`src/core/Rack.cpp:423-428`, "selected" naming no chain → wires nothing).

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it.** `src/core/Rack.cpp:80-85` (bounds-checked accessor),
`src/core/ControlCommandsRack.cpp:290-297` (`remove_chain` refuses a null chain),
`src/core/ControlCommandsRack.cpp:359-364` (`set_selected` refuses anything but -1 that is not
a chain), `src/core/ControlRegistry.cpp:255-259` with `src/core/ControlSchema.cpp:84-100`
(arguments validated, including the int range, before the handler), and the intended contract
in `include/Rack.h:137-141` ("An index that is not a chain leaves the rack un-wired rather
than guessing", `:140`).

Realtime, undo and command-surface checks: no process, render or play code was touched; no
undo step was added or changed; no command was added, so
`tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched. Registration is
unchanged: no new product file, no inherited file modified, so neither `tests/fork-sources.txt`
nor `tests/upstream-modifications.txt` changes. `feature_check.py` reports `RESULT: PASS`
(`gate-1.log`, EXIT=0, 0 changed files: complexity and file-length have "no new item in your
files").

## Other findings

- `RackMacrosTest::theSurfaceRefusesWhatCannotExist` is order-dependent: run alone
  (`./RackMacrosTest theSurfaceRefusesWhatCannotExist`, `test-2.log` EXIT=1) it fails at
  `tests/src/core/RackMacrosTestParts2.h:193` — `badTarget.errorKind` is `1`, expected
  `ControlErrorKind::InvalidArgs` (`3`) — because it relies on the macro created by an earlier
  slot. It passes in the full binary (`test-1.log`, `test-5.log`). Pre-existing test hygiene,
  not touched here.
