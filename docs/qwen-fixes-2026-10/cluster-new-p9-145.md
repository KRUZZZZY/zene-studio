FIXED

## Verdict

REAL, fixed. `plugins/Xpressive/ExprSynth.cpp` (before the fix, lines 374-386)
held one mutable global `std::mt19937 SimpleRandom::generator(17)` plus a
global distribution, wrapped by a shared static `simple_rand` function.
That one generator was mutated by:

- `rand()` evaluation: the shared `simple_rand` registered at old
  `ExprSynth.cpp:565` and called from `ExprSynth::renderOutput` on the audio
  thread (`plugins/Xpressive/Xpressive.cpp:282,293-314` builds the fronts in
  `playNoteImpl`, the render path), and
- `ExprFront` construction: old `ExprSynth.cpp:392` (`m_rand_vec` seed) and
  old `:553` (`seed` constant), reached both from `playNoteImpl`
  (`Xpressive.cpp:293-294`, audio/note-worker threads) and from the GUI
  preview (`Xpressive.cpp:688,723`, GUI thread).

Concurrent mutation of one `std::mt19937` is a data race, and there was no
synchronisation anywhere on it (no mutex/atomic around `SimpleRandom`).
Local TSan does not run on this box, so the race was confirmed by code
inspection of the two call paths above, not by a TSan report; the regression
test below proves the isolation property deterministically instead.

## Fix (smallest at the cause, all shared-state users moved)

- `plugins/Xpressive/ExprSynth.cpp:364-382`: the global generator and
  distribution are gone. `SimpleRandom` now only hands out seeds from a
  namespace-scope `std::atomic<unsigned int> seedTicket` (splitmix32-mixed
  in `nextSeed()`, so consecutive tickets seed uncorrelated generators).
  `memory_order_relaxed` is enough: the ticket's only job is uniqueness.
- `plugins/Xpressive/ExprSynth.cpp:384-402`: new per-expression
  `SimpleRandomFunction` (exprtk `ifunction` with arty 0) owning its own
  `std::mt19937` and `uniform_real_distribution<float>(-1, 1)`. It is
  deliberately not marked side-effect free, so ExprTk does not merge
  repeated `rand()` calls (the old `freefunc0<...,false>` contract).
- `plugins/Xpressive/ExprSynth.cpp:407-410,435-437`: `ExprFrontData` owns
  that function (`m_simple_rand`) plus `m_seed`, each seeded by a fresh
  `nextSeed()` ticket at construction — the same fresh-seed-per-wave
  behaviour `randv` and `seed` had before, now without touching shared
  state. `m_rand_vec` likewise takes `nextSeed()` instead of the global.
- `plugins/Xpressive/ExprSynth.cpp:573,585`: `seed` constant reads
  `m_data->m_seed`; `rand` is registered from `m_data->m_simple_rand`
  (lifetime = the `ExprFrontData` heap object, same pattern as `randv`,
  `last` and `integrate`).
- The now-unused `freefunc0` wrapper template was removed (its only use was
  the shared `simple_rand`).

Sibling audit: `grep` for `SimpleRandom::generator`, `simple_rand` and
`float_random_with_engine` finds no remaining product user (only the frozen
copy under `tests/reference/` and a historical report). The other global
functions (`sinew`, `randsv`, wave functions) are stateless reads of a
`static const` table, so they are not shared mutable state.

Behaviour preserved / intentionally changed:

- Preserved: fresh distinct seeds per expression (notes/previews still get
  different `rand()`/`randv()`/`seed` values), `rand()` range [-1, 1),
  repeated `rand()` calls stay distinct, nothing saved in projects changes
  (the seed is runtime-only, never persisted), and an `ExprFront` is still
  confined to the one thread evaluating it, exactly as `integrate()`/`last()`
  already required.
- Changed (unavoidably, and per the finding's own fix direction): the exact
  `rand()` values in a run differ from the old single-sequence values. Those
  values were already interleaving-dependent under concurrency, so no saved
  data or documented contract depended on them.
- Realtime: evaluation advances only the owning expression's generator —
  no allocation, lock, logging or atomic on the audio evaluation path.
  Atomics are taken only at construction, which already allocates
  (`new ExprFrontData`). No control commands added; no undo surface touched.
- Exhaustion: tickets wrap after 2^32 constructions, after which seeds
  repeat; the old generator likewise eventually repeats. Practically
  unreachable in one session.

Registration: `tests/upstream-modifications.txt` gained one line for
`plugins/Xpressive/ExprSynth.cpp` (cluster new-p9-145). The test file
`tests/src/plugins/ExprSynthTest.cpp` is already in `tests/fork-sources.txt`.
No header was changed, so no extra targets include a changed declaration;
both TUs that include `ExprSynth.cpp` (`ExprSynthTest`, `AudioPluginTest`)
were rebuilt.

## Regression test

`tests/src/plugins/ExprSynthTest.cpp:333`
`randSequencesAreIndependentBetweenExpressions` (helpers at `:83-133`):
builds two `rand()` fronts, checks their fresh first values differ,
reseeds both per-expression generators to 12345 through the internal seam
the test TU already uses (it includes `ExprSynth.cpp`), records a 4-value
sequence, then replays it (a) interleaved with evaluations of the second
front and (b) with construction+evaluation of a third front in between.
Deterministic: no threads, sleeps or timing in the test — interleaving is
scripted on one thread, which is exactly the perturbation the shared
global suffered. Against the unfixed code the seam reports "no
per-expression generator" and every replay draws later values from the one
shared sequence, so the slot fails; with the fix all replays match.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-145.r1/logs`

| # | Command | EXIT | Log |
|---|---|---:|---|
| 1 | `cmake --build build --target ExprSynthTest -j4` (RED build, test only) | 0 | build-1.log |
| 2 | `cd build/tests && ctest -R '^ExprSynthTest$' --output-on-failure` (RED) | 8 | test-1.log: only `randSequencesAreIndependentBetweenExpressions` FAIL, 9 passed |
| 3 | `cmake --build build --target ExprSynthTest ExprSynthAllocationTest xpressive -j4` (GREEN) | 0 | build-2.log |
| 4 | `cd build/tests && ctest -R '^ExprSynthTest$' --output-on-failure` (GREEN) | 0 | test-2.log |
| 5 | `./ExprSynthTest` from `build/tests` (GREEN, all slots listed) | 0 | test-3.log: Totals 10 passed, 0 failed |
| 6 | `cd build/tests && ctest -R 'ExprSynth' --output-on-failure` (GREEN) | 0 | test-4.log: 2 of 2 passed |
| 4b-1 | `git diff -- plugins/Xpressive/ExprSynth.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | fix.patch (sha256 07723e0b4ad81643635a2d08cc4ebc74969b9c1bf16982f41fe8a5af708456a8) |
| 4b-2 | `cmake --build build --target ExprSynthTest -j4` (reverted) | 0 | build-3-reverted.log |
| 4b-3 | `cd build/tests && ctest -R '^ExprSynthTest$' --output-on-failure` (reverted) | 8 | test-5-reverted.log: same single slot FAIL, 9 passed |
| 4b-4 | `git apply .../logs/fix.patch` | 0 | (no log; exit shown by shell) |
| 4b-5 | `cmake --build build --target ExprSynthTest ExprSynthAllocationTest AudioPluginTest xpressive -j4` (reapplied) | 0 | build-4-reapplied.log |
| 4b-6 | `cd build/tests && ctest -R '^ExprSynthTest$' --output-on-failure` (reapplied) | 0 | test-6-reapplied.log |
| 7 | `cd build/tests && ctest -R 'ExprSynth\|AudioPluginTest' --output-on-failure` | 0 | test-7-family.log: 3 of 3 passed |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-145` | 0 | feature-check-1.log: all 8 gates PASS, RESULT: PASS |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-145 new-p9-145` (pre-commit probe) | 1 | submit-check-1.log: FAIL only on uncommitted tree; the five ASK items are answered in Self-check above and the check is re-run after committing |

## Self-check

- **Regression test fails without the fix and passes with it (exit codes).**
  Reverted (`git apply -R fix.patch`, build EXIT=0, build-3-reverted.log):
  `ctest -R '^ExprSynthTest$'` EXIT=8, test-5-reverted.log — the only FAIL
  is `randSequencesAreIndependentBetweenExpressions` at
  `tests/src/plugins/ExprSynthTest.cpp:377`. Reapplied (`git apply
  fix.patch` EXIT=0, build EXIT=0, build-4-reapplied.log): same ctest
  EXIT=0, test-6-reapplied.log. The pre-fix RED run was likewise EXIT=8
  (test-1.log) and the first GREEN run EXIT=0 (test-2.log, test-3.log
  "Totals: 10 passed, 0 failed").
- **Deterministic: no wall-clock timing, sleeps or races.**
  `randSequencesAreIndependentBetweenExpressions`
  (`tests/src/plugins/ExprSynthTest.cpp:333`) runs on the one test thread.
  The seam is `reseedSimpleRand` (`:88`), which reseeds the front's own
  generator/distribution to the injected constant seed 12345 through the
  member the test TU already exposes by including `ExprSynth.cpp`.
  Interleaving (other front's evaluations; third front construction) is
  scripted inline, never concurrent, so the shared-global failure is
  reproduced by draw order alone. (The pre-existing
  `waveTableCopyWaitsForRenderPeriod` slot in the same file is untouched.)
- **Fix at the cause, complete across callers and siblings.**
  All three users of the shared generator moved to per-expression state:
  `rand()` (`ExprSynth.cpp:585` registers `m_data->m_simple_rand`, defined
  `:384-402`), `randv` seed (`:408`, `m_rand_vec(SimpleRandom::nextSeed())`)
  and `seed` constant (`:573` reads `m_data->m_seed`, seeded at `:410`).
  Callers checked: audio path `Xpressive::playNoteImpl`
  (`Xpressive.cpp:282,293-314`) and GUI preview (`Xpressive.cpp:688,723`)
  both build `ExprFront` and evaluate it; each now touches only its own
  `ExprFrontData`. Siblings checked: `integrate`/`last` were already
  per-front state and keep the same thread confinement; the remaining
  globals (`sinew` family, `randsv_func`) are stateless over a
  `static const` table. `grep` confirms no product reference to
  `SimpleRandom::generator`, `simple_rand` or `float_random_with_engine`
  remains. Both TUs including `ExprSynth.cpp` were rebuilt
  (`ExprSynthTest`, `AudioPluginTest`), plus the `xpressive` plugin.
- **No collateral damage; no new limit hits legitimate callers.**
  No saved format, symbol name or expression-language surface changed:
  `rand`, `randv`, `randsv` and `seed` keep their names and ranges, and
  `seed`/`randv` seeds remain runtime-only fresh-per-front values as
  before (`Xpressive.cpp:970-990` help contract), so old projects load and
  play the same expressions. The only values that change are the exact
  `rand()` draws, which under the old shared generator depended on
  cross-thread interleaving anyway. No limit or check was added; the
  atomic ticket wraps only after 2^32 constructions in one process, which
  repeats seeds rather than rejecting anything. Family evidence:
  `ctest -R 'ExprSynth|AudioPluginTest'` EXIT=0, 3 of 3 passed
  (test-7-family.log).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict
  is FIXED. The bug was real on this branch — mutating global at old
  `ExprSynth.cpp:374-386`, mutated by evaluation through the shared
  `simple_rand` (old `:565`) and by construction draws (old `:392`, `:553`),
  with the audio caller at `Xpressive.cpp:293-294` and the GUI caller at
  `Xpressive.cpp:688` running on different threads.

## Other findings

None fixed here. The GUI preview in `XpressiveView::expressionChanged`
still constructs and compiles an `ExprFront` per edit on the GUI thread;
that allocation behaviour pre-dates this bug and is unchanged (the race
removed here was the shared generator it used to touch).
