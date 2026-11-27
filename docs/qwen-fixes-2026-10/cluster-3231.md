FALSE-POSITIVE

# Cluster 3231 - "Changing channel count reuses stale channel data" (LufsMeter)

## Verdict and evidence

The scenario in the finding ("measure six channels, switch to two, then back to six") cannot
happen. A `LufsMeter` has no way to change its channel count after it is built.

- `include/LufsMeter.h:228`: `void setChannelCount(ch_cnt_t channelCount);` is declared in the
  `private:` section (the section starts at `include/LufsMeter.h:186`).
- `src/core/LufsMeter.cpp:84-88`: the constructor is the only caller. It runs
  `setChannelCount()` and then `setSampleRate()`, on members that are default-initialised
  (`m_ring`, `m_pendingSum`, `m_filterState`, `m_truePeak`, `m_gating`, `m_shortTerm` are all
  `{}` / value-initialised in `include/LufsMeter.h:264-280`), so there is no old state to be stale.
- The only public way to a different layout is to construct a new meter. That starts from empty
  state. The public `channelCount()` (`include/LufsMeter.h:131`) is a getter only.
- `processPlanar()` ignores a block whose `channelCount` differs from the meter's
  (`src/core/LufsMeter.cpp:163`), and `processBlock()` ignores blocks on a meter with more than 2
  channels (`src/core/LufsMeter.cpp:150`), so a mismatched feed cannot write to the ring either.
- `reset()` (`src/core/LufsMeter.cpp:104-115`) already clears filter state, true peak, pending
  sums, ring, gating and short-term histograms. If a reconfiguration path were ever added, it
  would only need to call that.
- Other `LufsMeter` users are the files below. The compiler stops them calling a private
  member, and I did not read their bodies:
  `src/core/ControlCommandsMeter*.cpp`, `MasterLoudnessTap.cpp`, `MasteringChain.cpp`,
  `LoudnessReport.cpp`, `ControlCommandsExport.cpp`, `ControlCommandsMixerStrip.cpp`.
  The `setChannelCount` hits that fff showed under `src/core` belong to `AudioPortsModel`, a
  different class.

I searched for a friend declaration or a `#define private public` hack against `LufsMeter`. My
search call was badly scoped (the path argument was ignored and it returned unrelated Carla
hits), so that particular check is **unverified**; the header I read in full (`include/LufsMeter.h`,
lines 1-285) has no `friend` declaration.

No product code changed and no regression test was added: there is no reachable failing
behaviour to pin.

## Commands run (from the log folder `.../runs/3231.r1/logs`)

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=1.
  It did not produce a PASS/FAIL table. The script's own `git checkout --detach` of its baseline
  tree was refused by bunny-guard (`bunny-guard: 'git -C .../gate-baselines/tree checkout -q
  --detach 23cd3568d9...' is not allowed in a Bunny lane`). Log: `gate-1.log`. This step is
  BLOCKED by the tooling; I did not work around it. The diff of this commit is one docs file.
- No build or ctest was run: nothing in the product changed.

## Delegation

Not used. The job was reading two files and writing a report, and no build or test was needed, so
a handoff would have cost more than doing it.

## Other findings

- `include/LufsMeter.h:229` declares `designBiquads(sample_rate_t)`, which I did not find defined in
  `src/core/LufsMeter.cpp` (the file computes coefficients in the static `kWeightingCoefficients`).
  The header comment at `include/LufsMeter.h:46` also names `designBiquads()`. This is a stale
  declaration and comment, not touched here.

## Self-check

- Regression test fails without / passes with the change: not applicable. The verdict is
  FALSE-POSITIVE, no product code changed, and no test was added (the 4b revert/apply step has
  nothing to revert).
- Deterministic test: not applicable, no test.
- Fix at the cause and complete: no fix. The only caller of `setChannelCount()` is the
  constructor (`src/core/LufsMeter.cpp:86`); the method is private (`include/LufsMeter.h:228`).
- No collateral damage: the commit changes one docs file; no product code, no saved data format.
- FALSE-POSITIVE evidence: `include/LufsMeter.h:228` (private declaration, `private:` at line 186),
  `src/core/LufsMeter.cpp:84-88` (constructor, default-initialised members at
  `include/LufsMeter.h:264-280`), `src/core/LufsMeter.cpp:163` and `:150` (mismatched feeds are ignored).
- Gates: `feature_check.py` exits 1 because bunny-guard refused its baseline `git checkout --detach`
  (see `gate-1.log` and `submit-1.log`). That FAIL comes from the tooling, not from a gate result
  on my diff. I did not work around it.
