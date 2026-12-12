FIXED

new-p21-234: FIXED

## Decision: REAL

Before any fix, every sample-rate change on the control thread built a new
prepared-voice pool and kept the old one in `m_pools` for the whole life of
the instrument, with nothing ever pruning it:

- `plugins/Stk/Mallets/Mallets.h:249` (before) -
  `std::vector<std::unique_ptr<MalletsVoicePool>> m_pools;` owns the current
  pool and every retired pool.
- `plugins/Stk/Mallets/Mallets.cpp:284-291` (before) - the
  `AudioEngine::sampleRateChanged` lambda did `m_pools.push_back(...)` and
  published the new pool; no erase/prune path existed anywhere.
- The p21-233 report listed this as pre-existing lifetime design: "m_pools
  (and m_retiredPools before it) is never pruned while the instrument lives"
  (docs/qwen-fixes-2026-10/cluster-new-p21-233.md:150-152).

Each pool owns 128 prepared STK voices (MALLETS_VOICE_LIMIT,
`plugins/Stk/Mallets/Mallets.cpp:85`), so repeated device/sample-rate
changes accumulated that footprint without bound. The sibling FreeBoy
instrument reclaims retired pools (cluster new-p15-69,
`plugins/FreeBoy/FreeBoy.cpp:164-171`).

Round 1 pruned only at the next sample-rate change; review correctly sent
that back: a pool that goes idle after reconfiguration stayed allocated
until another change. Round 2 (this commit) adds release-triggered
reclamation, below.

## Fix (at the cause)

All freeing stays on the control thread; the render thread only touches
lock-free atomics and posts one queued call:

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
  thread only): clears the posted flag, defers while a render note is
  inside the load-and-claim window, otherwise drops every pool that is not
  the published one and whose slots are all free.
- `plugins/Stk/Mallets/Mallets.cpp:733-751` - `deleteNotePluginData()`
  (render owner): releases the slot and the budget as before, then posts
  the prune to the instrument's own thread with
  `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` - the `Song.cpp:337`
  pattern for "free on the control thread, never on the render thread".
  `m_prunePosted` (`Mallets.h`, atomic, exchanged false->true on post and
  cleared at the top of the prune) coalesces a burst of note endings into
  one posted prune. The queued functor is bound to the instrument QObject,
  so Qt drops it if the instrument is destroyed first; even if it ran, the
  prune re-reads `m_pools`, `m_voicePool` and both counts on the control
  thread, and never drops the published pool or a pool with a slot in use
  - so a pool still rendering a sustained note survives a prune triggered
  by another note's release, and a prune deferred by an in-flight reader
  retries at the next trigger (rate change or note release).
- `plugins/Stk/Mallets/Mallets.cpp:594-601` - `playNoteImpl()` brackets the
  published-pool load and the claim in the reader count (seq_cst, the
  FreeBoy handoff discipline); budget acquire and claim behaviour unchanged.
- `plugins/Stk/Mallets/Mallets.cpp:339-344` - the destructor unpublishes the
  pool (`store(nullptr)`) before the members are freed, so a render in
  flight cannot load a pool that is about to be freed with the instrument.
- `plugins/Stk/Mallets/Mallets.h:245-264` - `pruneRetiredPools()` and
  `m_prunePosted` declared with `m_pools`, plus the `LMMS_TESTING`-only
  pool-count/slots seams. The shipped `malletsstk` module carries no seam
  symbol (checked with `nm -D` in this round): **NONE**.

Every `m_pools`/`m_voicePool`/`m_voicesInUse` reference was checked:
construction, the rate-change slot, the render read, `deleteNotePluginData`,
the prune and the destructor are the only sites; the voice budget, the
128-note limit and the slot claim/release protocol are otherwise untouched.

## Regression test

`tests/src/plugins/MalletsInstrumentViewTest.cpp` -
`retiredVoicePoolsAreReleasedOnceIdle` (device stopped in `initTestCase`,
rate changes driven synchronously through `setSampleRateForTesting` +
`emit sampleRateChanged`, the control queue drained with
`QCoreApplication::processEvents()`; no sleeps/threads/clocks):

| Path | Assertion | Result |
| --- | --- | --- |
| Normal claim | one note claims a slot of pool 1 (`slotsInUse == 1`) | PASS |
| Reconfiguration, pool still serving | after the 1st rate change the count is 2, retired pool still 1 slot in use, note still renders | PASS |
| Release after retirement, no further rate change | `deleteNotePluginData` + handle release, queue pumped: count is 1 - the idle retired pool was freed on the control thread | PASS |
| New note on the new pool | a fresh note is voiced from the newest pool | PASS |
| Existing family slots | budget/refill, publication pin, sustained-note handoff, missing-rawwaves error | PASS (10/10) |

RED/GREEN for this round (logs in the r2 run folder):

- RED (test first, product = round-1 code): build EXIT=0
  (`01-build-red.log`); `./MalletsInstrumentViewTest
  retiredVoicePoolsAreReleasedOnceIdle` EXIT=1 (`02-test-red.log`) -
  `Actual (malletsVoicePoolCountForTesting()): 2, Expected (poolsAtStart): 1`
  at line 472. The pool stays allocated after its last note ends.
- GREEN (fix applied): build EXIT=0 (`03-build-green.log`); targeted slot
  EXIT=0 (`04-test-green.log`); full family 10/10 EXIT=0
  (`06-test-family.log`); `ctest -R '^MalletsInstrumentViewTest$'` EXIT=0
  (`07-test-ctest.log`).
- 4b for this round: `git diff -- plugins/Stk/Mallets/Mallets.cpp
  plugins/Stk/Mallets/Mallets.h > logs/fix.patch` EXIT=0; `git apply -R`
  EXIT=0; rebuilt EXIT=0 (`08-build-red-proof.log`); test EXIT=1
  (`09-test-red-proof.log`, same Actual 2 vs Expected 1 at line 472 - the
  round-2 delta is exactly what the test pins); `git apply` EXIT=0;
  rebuilt `zene malletsstk MalletsInstrumentViewTest` EXIT=0
  (`10-build-green-proof.log`); `ctest` EXIT=0 (`11-test-green-proof.log`),
  slots 10/10 EXIT=0 (`12-test-green-proof-slots.log`).

Round 1 evidence (r1 logs, unchanged): whole-patch reversal EXIT=2
(seam absent); prune-disabled mutation EXIT=1 (Actual 3 vs Expected 1);
over-prune mutation EXIT=1 (Actual 1 vs Expected 2); restored fix
10/10 EXIT=0.

## Commands and exit codes (r2 run log folder unless noted)

- `cmake --build build --target MalletsInstrumentViewTest -j4` (RED build) -> EXIT=0, `01-build-red.log`
- `./MalletsInstrumentViewTest retiredVoicePoolsAreReleasedOnceIdle` -> EXIT=1, `02-test-red.log` (Actual 2, Expected 1, line 472)
- `cmake --build build --target MalletsInstrumentViewTest -j4` (GREEN) -> EXIT=0, `03-build-green.log`
- `./MalletsInstrumentViewTest retiredVoicePoolsAreReleasedOnceIdle` -> EXIT=0, `04-test-green.log`
- `cmake --build build --target zene malletsstk MalletsInstrumentViewTest -j4` -> EXIT=0, `05-build-product.log`
- `./MalletsInstrumentViewTest` -> EXIT=0, `06-test-family.log` (10 passed, 0 failed)
- `ctest -R '^MalletsInstrumentViewTest$' --output-on-failure` (from build/tests) -> EXIT=0, `07-test-ctest.log`
- `git apply -R logs/fix.patch` -> EXIT=0; rebuild -> EXIT=0, `08-build-red-proof.log`; test -> EXIT=1, `09-test-red-proof.log`
- `git apply logs/fix.patch` -> EXIT=0; rebuild zene/malletsstk/test -> EXIT=0, `10-build-green-proof.log`; `ctest` -> EXIT=0, `11-test-green-proof.log`; slots -> EXIT=0, `12-test-green-proof-slots.log`
- `nm -D` over the shipped `malletsstk` module -> no `ForTesting`/`malletsVoicePool` symbol (NONE)
- `python3 .../feature_check.py <worktree>` -> EXIT=0, `13-feature-check.log`: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item), file-length PASS (no new item), RESULT: PASS.

Registration: `plugins/Stk/Mallets/Mallets.cpp`/`Mallets.h` and the held
test file are already listed in `tests/upstream-modifications.txt` with
`cluster new-p21-234` reasons (extended this round for the release-posted
prune); `tests/rt-safety-scope.txt` lines 87-88 now describe the
deleteNotePluginData post and both prune triggers. No new product file, so
`tests/fork-sources.txt` is unchanged.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes).** Yes: round-2 patch reversed -> EXIT=1
  (`09-test-red-proof.log`), reapplied -> EXIT=0 (`11-test-green-proof.log`,
  `12-test-green-proof-slots.log` 10/10). Before the fix at all -> EXIT=1
  (`02-test-red.log`, same assertion).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Yes:
  device stopped in `initTestCase`; rate injected via
  `setSampleRateForTesting` + direct `emit sampleRateChanged`; the queued
  control-thread prune is drained deterministically with
  `QCoreApplication::processEvents()` on the test thread (the instrument
  lives on that thread in the test, so the queued call runs inline in the
  drain - the same delivery the control thread performs next iteration).
  No sleeps, no threads, no clocks.
- **The fix is at the cause and complete: every caller and sibling
  checked.** Pools are created in exactly two places (constructor,
  rate-change slot) and freed in exactly one (`pruneRetiredPools`), now
  triggered from both idle causes - retirement at a rate change and the
  last slot release of a retired pool (`deleteNotePluginData`). The prune
  re-reads the published pointer and both counts on the control thread, so
  a release-triggered prune can never drop a pool that is published,
  serving a sustained note, or being claimed from. The sibling FreeBoy
  reclamation (thread reaper + reader bracket) is the reference pattern;
  the queued-invoke delivery is the `Song.cpp:337` pattern.
- **No collateral damage.** No save/load format, parameter or limit
  changed; `MALLETS_VOICE_LIMIT` (128) and the shared `m_voicesInUse`
  budget are untouched, and the existing budget/handoff slots pass
  unchanged (10/10). Sustained-note behaviour across a rate change is
  unchanged and still asserted. No `src/core/Song*`/`AudioEngine*`
  transport-state files were changed.
- **If ALREADY-FIXED or FALSE-POSITIVE: code or contract.** Not applicable -
  the verdict is REAL.
- **Realtime.** The render thread gains only: the existing lock-free
  per-pool slot counter, the seq_cst reader bracket, one atomic exchange
  (`m_prunePosted`) in `deleteNotePluginData`, and one Qt queued-invoke
  post (the `Song.cpp:337` off-thread handoff; posting a meta-call does not
  allocate/free a pool or run the prune). All pool construction/freeing
  stays on the control thread. No command was added (ControlCommandsSnapshot
  canary untouched); no undo interaction.
- **Sibling commands in the command files you changed.** None: this commit
  changes no `ControlCommands*`, `ControlRegistry*` or
  `ControlReversibilityTable*` file.

## Other findings

- The prune runs only at the two idle causes (rate change, note release).
  A prune deferred by an in-flight render reader retries at the next
  trigger; a reader window is one claim, so this is bounded by the next
  note ending. No background thread was added to the plugin.
- The p21-233 note on `PluginPortsMigrationTest`'s Mallets slots (missing
  `PART_C_STK_DIR` in this checkout) is unchanged; the same production
  sources render through `/usr/share/stk/rawwaves` in
  `MalletsInstrumentViewTest`, green here.
