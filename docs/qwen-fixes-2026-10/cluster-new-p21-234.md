FIXED

new-p21-234: FIXED

## Decision: REAL

Before the fix, every sample-rate change on the control thread built a new
prepared-voice pool and kept the old one in `m_pools` for the whole life of
the instrument, with nothing ever pruning it:

- `plugins/Stk/Mallets/Mallets.h:249` (before) -
  `std::vector<std::unique_ptr<MalletsVoicePool>> m_pools;` owns the current
  pool and every retired pool.
- `plugins/Stk/Mallets/Mallets.cpp:284-291` (before) - the
  `AudioEngine::sampleRateChanged` lambda did `m_pools.push_back(...)` and
  published the new pool; no erase/prune path existed anywhere (`rg m_pools`
  showed only the constructor, the lambda and the destructor).
- The p21-233 report already listed this as pre-existing lifetime design:
  "m_pools (and m_retiredPools before it) is never pruned while the
  instrument lives; every sample-rate change keeps one more pool until the
  instrument is destroyed" (docs/qwen-fixes-2026-10/cluster-new-p21-233.md:150-152).

Each pool owns 128 prepared STK voices (MALLETS_VOICE_LIMIT,
`plugins/Stk/Mallets/Mallets.cpp:85`), so repeated device/sample-rate
changes accumulate that footprint without bound for the instrument's
lifetime. The sibling FreeBoy instrument already reclaims retired pools
(cluster new-p15-69, `plugins/FreeBoy/FreeBoy.cpp:164-171`); Mallets is the
same pattern left un-pruned, and this fix gives it the same reclamation at
the instrument boundary (no shared registry is needed: a Mallets pool can
only be claimed from through its own instrument).

## Fix (at the cause)

All freeing stays on the control thread; the render thread only touches
lock-free atomics:

- `plugins/Stk/Mallets/Mallets.cpp:130,168` - each `MalletsVoiceSlot` names
  its owning `MalletsVoicePool`, so `release()` can hand the bookkeeping
  back to the pool that owns that slot.
- `plugins/Stk/Mallets/Mallets.cpp:184-207,225-230` - every pool counts its
  slots in use: `claim()` increments `m_slotsInUse` before the note is
  handed the slot, `release()` decrements it; `slotsInUse()` is the count
  the prune reads.
- `plugins/Stk/Mallets/Mallets.cpp:133-142` - the render-thread reader
  bracket `activeMalletsVoicePoolReaders` (lock-free, with a
  `static_assert(is_always_lock_free)`), the same guard the sibling
  FreeBoy handoff uses (cluster new-p15-70).
- `plugins/Stk/Mallets/Mallets.cpp:318-326` - the `sampleRateChanged` slot
  builds and publishes the new pool, then calls `pruneRetiredPools()`.
- `plugins/Stk/Mallets/Mallets.cpp:356-366` - `pruneRetiredPools()` (control
  thread only): if a render note is inside the load-and-claim window it
  defers; otherwise it drops every pool that is not the published one and
  whose slots are all free. A sustained note therefore keeps its pool, and
  an idle retired pool is freed at the next rate change.
- `plugins/Stk/Mallets/Mallets.cpp:594-601` - `playNoteImpl()` brackets the
  published-pool load and the claim in the reader count (seq_cst, the
  FreeBoy handoff discipline); the budget acquire and the claim are
  unchanged in behaviour.
- `plugins/Stk/Mallets/Mallets.cpp:339-344` - the destructor unpublishes the
  pool (`store(nullptr)`) before the members are freed, so a render in
  flight cannot load a pool that is about to be freed with the instrument.
- `plugins/Stk/Mallets/Mallets.h:245-264` - `pruneRetiredPools()` declared
  with `m_pools`, and the `LMMS_TESTING`-only pool-count/slots seams. The
  shipped `malletsstk` module carries no seam symbol (checked with `nm -D`,
  run log `18b-nm-seam-check` recorded in this report's commands): **NONE**.

Every other `m_pools`/`m_voicePool`/`m_voicesInUse` reference was checked:
construction, the rate-change slot, the render read, `deleteNotePluginData`
and the destructor are the only sites; the voice budget, the 128-note limit
and the slot claim/release protocol are otherwise untouched.

## Regression test

`tests/src/plugins/MalletsInstrumentViewTest.cpp` -
`retiredVoicePoolsAreReleasedOnceIdle` (device stopped in `initTestCase`,
rate changes driven synchronously through `setSampleRateForTesting` +
`emit sampleRateChanged`, no sleeps/threads/clocks):

| Path | Assertion | Result |
| --- | --- | --- |
| Normal claim | one note claims a slot of pool 1 (`slotsInUse == 1`) | PASS |
| Reconfiguration, pool still serving | after the 1st rate change the count is 2 and the retired pool still reports 1 slot in use; the note still renders | PASS |
| Release after retirement | `deleteNotePluginData` + handle release returns the slot (`slotsInUse == 0`) | PASS |
| Reconfiguration, pool idle | after the 2nd rate change the count is 1 (only the published pool remains) | PASS |
| New note on the new pool | a fresh note is voiced from the newest pool | PASS |
| Existing family slots | budget/refill, publication pin, sustained-note handoff, missing-rawwaves error | PASS (10/10) |

4b proof (mutation, seam present so the test runs):

- Prune disabled (`if (true) return;` in `pruneRetiredPools`): build EXIT=0
  (`11-build-noprune.log`); `./MalletsInstrumentViewTest
  retiredVoicePoolsAreReleasedOnceIdle` EXIT=1 (`12-test-noprune.log`) -
  `Actual (malletsVoicePoolCountForTesting()): 3, Expected (poolsAtStart): 1`
  at line 476. The retired pools accumulate again.
- Prune over-eager (drop every non-published pool regardless of slots in
  use): build EXIT=0 (`13-build-overprune.log`); same command EXIT=1
  (`14-test-overprune.log`) - `Actual: 1, Expected (poolsAtStart + 1): 2` at
  line 449. The kept-pool side is pinned too.
- Whole product patch reversed (`git apply -R fix.patch`): the test does
  not compile (no seam), EXIT=2 (`10-build-red-proof.log`, "has no member
  named 'malletsVoicePoolCountForTesting'"). The patch was then reapplied
  (`git apply fix.patch`, EXIT=0) and rebuilt.
- Correct fix restored: `cmake --build build --target zene malletsstk
  MalletsInstrumentViewTest -j4` EXIT=0 (`15-build-green-final.log`);
  `ctest -R '^MalletsInstrumentViewTest$'` EXIT=0 (`16-test-green-final.log`,
  100% tests passed out of 1); `./MalletsInstrumentViewTest` EXIT=0
  (`17-test-green-final-slots.log`: "Totals: 10 passed, 0 failed").

## Commands and exit codes (all logs in the run log folder)

RED (test written first, product unchanged):

- `cmake --build build --target MalletsInstrumentViewTest -j4` -> EXIT=2,
  `01-build-red.log` - `'class lmms::MalletsInstrument' has no member named
  'malletsVoicePoolCountForTesting'` (the seam does not exist yet, so the
  regression cannot pass before the fix).

GREEN (product fix in place):

- `cmake --build build --target MalletsInstrumentViewTest -j4` -> EXIT=0,
  `03-build-green.log`
- `ctest -R '^MalletsInstrumentViewTest$' --output-on-failure` -> EXIT=0,
  `08-test-green2.log` (after the expectation correction below)
- `./MalletsInstrumentViewTest` -> EXIT=0, `09-test-green-slots.log` /
  `17-test-green-final-slots.log`: 10 passed, 0 failed.
- `cmake --build build --target zene malletsstk MalletsInstrumentViewTest -j4`
  -> EXIT=0, `15-build-green-final.log`
- `nm -D` seam check over the shipped `malletsstk` module -> no
  `ForTesting`/`malletsVoicePool` symbol (NONE).

Intermediate failures during development, kept as evidence (logs 02-07,
12-14): `02-build-green.log` EXIT=2 (private seam - test could not name it,
fixed by making the seam public under `LMMS_TESTING` only);
`04-test-green.log` EXIT=8 - the new test read pool count 1 where it
expected 2 after the *second* rate change; diagnosis (logs 05-06) traced
this to the test's own arithmetic: the second rate change legitimately
prunes both idle retired pools, leaving only the published one, so the
expectation was corrected to `poolsAtStart` and the product counter was
verified exact (`slotsInUse` 1 -> 0 across claim/release, and the kept
pool at count 1 while the note renders). No product code changed for that
correction.

4b commands (reversed patch -> FAIL, reapplied -> PASS):

- `git diff -- plugins/Stk/Mallets/Mallets.cpp plugins/Stk/Mallets/Mallets.h
  > .../logs/fix.patch` -> EXIT=0
- `git apply -R .../logs/fix.patch` -> EXIT=0; rebuild EXIT=2, `10-build-red-proof.log`
- `git apply .../logs/fix.patch` -> EXIT=0; rebuilt and re-run green above
  (EXIT=0, `16-test-green-final.log`).
- Mutation builds/tests: `11-build-noprune.log`/`12-test-noprune.log`
  (prune disabled, EXIT=1), `13-build-overprune.log`/`14-test-overprune.log`
  (over-prune, EXIT=1). Both mutations were reverted; the final patch in
  `fix.patch` is the shipped one.

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  <worktree>` -> EXIT=0, `18-feature-check.log`: fork-sources PASS,
  all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace
  PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item),
  file-length PASS (no new item), RESULT: PASS.
- Registration: `plugins/Stk/Mallets/Mallets.cpp`/`Mallets.h` are inherited
  files already listed in `tests/upstream-modifications.txt`; new
  `cluster new-p21-234` reasons were added for both, and the held test file
  line was extended with the new regression. `tests/rt-safety-scope.txt`
  gained the `MalletsInstrument::pruneRetiredPools` control-thread line. No
  new product file, so `tests/fork-sources.txt` is unchanged.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes).** Yes: reversed patch rebuilt EXIT=2
  (`10-build-red-proof.log`, seam absent so the test cannot compile/pass);
  two runtime mutations with the seam present fail on the pool-count
  assertions (EXIT=1, `12-test-noprune.log` Actual 3 vs Expected 1 at line
  476; `14-test-overprune.log` Actual 1 vs Expected 2 at line 449); restored
  fix passes EXIT=0 (`16-test-green-final.log`, `17-test-green-final-slots.log`
  10/10).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Yes:
  the device is stopped in `initTestCase`, rate changes are injected with
  `setSampleRateForTesting` and `sampleRateChanged` is emitted directly on
  the test thread, notes are rendered one period at a time and released
  through the production `deleteNotePluginData` path; pool/slot counts are
  read through the `LMMS_TESTING` seam. No threads, sleeps or clocks.
- **The fix is at the cause and complete: every caller and sibling
  checked.** The prune lives in the only place pools are created (the
  `sampleRateChanged` slot) and is the only place a retired pool is freed;
  the constructor, the slot, `playNoteImpl`, `deleteNotePluginData` and the
  destructor are the only users of `m_pools`/`m_voicePool` and all were
  updated or verified. The slot bookkeeping returns to the owning pool via
  the back-pointer, so a note released after its pool retired still
  decrements the right pool. The sibling FreeBoy reclamation (cluster
  new-p15-69) is the reference pattern.
- **No collateral damage.** No save/load format, parameter or limit
  changed; `MALLETS_VOICE_LIMIT` (128) and the shared `m_voicesInUse`
  budget are untouched, and the existing budget/handoff slots pass
  unchanged. The prune never drops the published pool and never drops a
  pool with a slot in use or a render reader inside the claim window, so
  sustained-note behaviour across a rate change is identical (verified by
  `aSampleRateChangeKeepsSustainedNotesAndVoicesNewOnes`). No
  `src/gui/Song*`/`AudioEngine*` transport-state files were changed.
- **If ALREADY-FIXED or FALSE-POSITIVE: code or contract.** Not applicable -
  the verdict is REAL.
- **Realtime.** The render thread only gains lock-free atomic increments
  (reader bracket in `playNoteImpl`, per-pool slot counter in
  `claim`/`release`) - no allocation, free, lock, wait or log. All
  allocation/freeing happens on the control thread in the rate-change slot
  and the destructor. No command was added (the ControlCommandsSnapshot
  canary is untouched); no undo interaction (device reconfiguration is not
  an editable model/document state).
- **Sibling commands in the command files you changed.** None: this commit
  changes no `ControlCommands*`, `ControlRegistry*` or
  `ControlReversibilityTable*` file.

## Other findings

- The prune only runs at a rate change. A retired pool whose last note ends
  between rate changes stays owned until the next rate change (bounded by
  one extra pool per instrument); it is freed at that next change, and with
  the instrument at destruction. This matches the fix brief ("release a
  retired pool once none of its slots are in use") without adding a
  background thread to the plugin.
- The p21-233 note on `PluginPortsMigrationTest`'s Mallets slots (missing
  `PART_C_STK_DIR` in this checkout) is unchanged; the same production
  sources render through `/usr/share/stk/rawwaves` in
  `MalletsInstrumentViewTest`, which is green here.
