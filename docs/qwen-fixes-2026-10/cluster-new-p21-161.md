FALSE-POSITIVE
new-p21-161: FALSE-POSITIVE

## new-p21-161 — FilterHolder keeps a raw pointer into Region::filters

**Decision: FALSE-POSITIVE.** The pointer member is real (`plugins/SfzPlayer/sfizz/src/sfizz/FilterPool.h:47`, assigned at `plugins/SfzPlayer/sfizz/src/sfizz/FilterPool.cpp:31`), but the consequence the finding describes — "later `process()` dereferences freed/reallocated memory" — cannot happen: after `setup()` returns, the only read of `description` in the whole engine is a null test. Everything the filter needs is copied out of the description inside `setup()`, while its `const Region& region` argument is provably alive, and the reload path the finding names destroys the holders before the region sets.

### Evidence

1. Every dereference of `description` happens inside `setup()`, which receives the region by reference: `FilterPool.cpp:26` (`setup(const Region& region, ...)`), assignment at `:31`, reads at `:32`, `:36`, `:37`, `:38`, `:41`, `:44`, `:45-49`, `:53`, `:54`. The caller is `Voice.cpp:510-512`, which passes the voice's live region in the same call that builds the holder.
2. The only read after `setup()` returns is the null test at `FilterPool.cpp:70` (`if (description == nullptr)`). The filter path uses the cached scalars and the resolved modulation targets instead: `baseCutoff` (`:36`), `baseGain` (`:53`), `baseResonance` (`:54`), `gainTarget`/`cutoffTarget`/`resonanceTarget` (`:57-59`), consumed at `:93-120`. Nothing in `process()` (`:65-121`) reads the pointee. `reset()` (`:18-24`) clears the member.
3. The member is private with no accessor, so no other translation unit can read it: `FilterPool.h:45-55` (private block, `:47`); the public surface is `:16-44` (constructor, `setup`, `process`, `setSampleRate`, `reset` only). The only container of holders is `Voice.cpp:269` (`std::vector<FilterHolder> filters_`), used at `Voice.cpp:511` (`setup`) and `Voice.cpp:1719-1720` (`reset`).
4. The reload path the finding names destroys the holders before the regions: `Synth::Impl::clear()` (`Synth.cpp:260`) runs `voiceManager_.reset()` at `Synth.cpp:268`, which destroys every `Voice` and its holders, before `sets_.clear()` at `Synth.cpp:282` frees the region sets. A holder is not alive across the region-set swap.
5. `Voice::reset()` (`Voice.cpp:1703`) drops the region (`:1706`) and resets every holder (`:1719-1720`), so a holder that has lost its region is also put back into the passthrough state.
6. The sibling has the same shape and the same conclusion: `EQHolder::description` is assigned at `EQPool.cpp:29`, dereferenced only inside `setup()` (`:30`, `:34-36`), and read only as a null test in `process()` at `EQPool.cpp:49`.
7. The behaviour the member actually controls — passthrough before `setup()` and after `reset()` — is already covered by `tests/src/plugins/SfzFilterEqDescriptionTest.cpp:115-140` (cluster new-p21-156) and `tests/src/plugins/FilterPoolTest.cpp:86-113` (clusters new-p21-158/159).

### Why there is no RED/GREEN pair

A pointer that is never dereferenced has no observable effect: `process()` on a holder whose region has been destroyed produces exactly the same block as `process()` before, because the decision is `description == nullptr` and the pointer is non-null either way. A test written for "the holder still works after its region dies" therefore passes on the untouched tree — no product change can flip it — so it would prove nothing and would be the wrong test under the brief's rule. I added no product file; the branch has no `src/`, `include/` or `plugins/` change. The claim rests on the code references above.

### Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-161.r1/logs/`. Every exit code below is copied from the run.

| Step | Command | EXIT |
| --- | --- | --- |
| Build the two tests that cover the holders | `cmake --build build --target FilterPoolTest SfzFilterEqDescriptionTest -j4 > .../logs/build-1.log 2>&1` | 0 (`[100%] Built target SfzFilterEqDescriptionTest`, `EXIT=0` in the log) |
| Run them on the untouched tree | `cd build/tests && ctest -R '^(FilterPoolTest\|SfzFilterEqDescriptionTest)$' --output-on-failure > .../logs/test-1.log 2>&1` | 0 (`100% tests passed out of 2`, 0.37 s) |
| Gates, before the report existed | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1` | 0 (`RESULT: PASS`, 8 rows PASS) |
| Gates, with this report in the tree | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-2.log 2>&1` | 0 (`RESULT: PASS`, 1 changed file: this report) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-161 > .../logs/submit-1.log 2>&1` | 0 (`RESULT: PASS - submit`, run at commit `d4a18fb7be`, the commit that added this report) |

The proof manifest for this verdict is `.../logs/proof.json`: code references only, no regression-test artifact, because there is no product change to reverse.

### Other findings

- `description` is dead state after `setup()` returns: only the null test remains of it, and that test is true exactly when `setup()` has run since the last `reset()`, so it could be a `bool` with no behaviour change. That is a cleanup, not this defect; doing it here would be a refactor with no observable behaviour to test, so I left it alone.
- `FilterHolder::reset()` sets `description = nullptr` twice (`FilterPool.cpp:21` and `:23`), a leftover from clusters new-p21-156/new-p21-158. Harmless, not changed.
- `setup()` bounds-checks `filterId` only with `ASSERT` (`FilterPool.cpp:29`), which compiles out in release builds. Every in-tree caller loops `i < region.filters.size()` (`Voice.cpp:510-512`), so it is not reachable today. Not this finding, not changed.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not applicable: there is no product change, so there is nothing to revert and no red run to record. The tree is unmodified product code; the holder family tests pass on it (`ctest`, EXIT 0, `test-1.log`). Writing a test that passes on the untouched tree would be a test that proves nothing, which the brief calls a wrong test, so I did not add one.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).** The tests I ran are `tests/src/plugins/FilterPoolTest.cpp` and `tests/src/plugins/SfzFilterEqDescriptionTest.cpp`. They inject fixed float blocks (a Nyquist-rate square wave, a 1 kHz sine), a fixed `Resources` sample rate and block size, and compare buffers with `std::equal` / a mismatch count; no timing, sleep or thread is involved. I did not add or modify any test.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.** No fix, so nothing changed. The call sites and siblings this finding depends on were still checked: `Voice.cpp:511` (`setup` at note start), `Voice.cpp:1719-1720` (`reset` on voice reset), `Synth.cpp:268`/`:282` (holders destroyed before the region sets), and the sibling `EQHolder` (`EQPool.cpp:29`, `:49`). All are consistent with "the member is read only inside `setup()` and as a null test".
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.** No product code, no saved-data format and no limit was touched; the only file the branch changes is this report.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.** `FilterPool.cpp:70` is the only read of `description` outside `setup()` and it is a null comparison; `FilterPool.cpp:32-59` shows every dereference inside `setup()`'s live `const Region&`; `FilterPool.h:45-55` shows the member is private with no accessor; `Synth.cpp:268` runs before `Synth.cpp:282` on the reload path.
