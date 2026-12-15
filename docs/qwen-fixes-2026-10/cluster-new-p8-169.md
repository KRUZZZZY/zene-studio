BLOCKED

# cluster new-p8-169: voice reads can accept a slot that was freed and reused mid-read

new-p8-169: BLOCKED. The bug is REAL, and the fix and regression test are committed and proven red/green (see
below). The gate step cannot run: `feature_check.py` is refused by the session guard (it runs
`git -C <gate-baselines>/tree checkout -q --detach 23cd3568d9...`, and the guard answers "bunny-guard: ... is not
allowed in a Bunny lane"; logs/11-gates.log, EXIT=1). `submit_check.py` therefore reports `FAIL gates
(feature_check.py)` (logs/12-submit-check.log, EXIT=1). Per the run rules I did not work around the guard. Missing
capability: permission for the gate script to check out its baseline tree. With that, the verdict is FIXED, unless
the gates show a problem.

## Decision: REAL

- `src/core/ModulationVoices.cpp` (before the fix, `voice()`, old lines 136-148): the read loaded the slot word,
  copied `track`/`channel`/`key`/`startedAt` with relaxed loads, and accepted the copy if the word was the same
  afterwards (`return from.state.load(...) == state;`).
- The word is `(poolGeneration << 2) | State` (`include/ModulationVoices.h`, `Slot::state`, `stateWord()`). The
  generation in it is the *pool* generation, which only `clear()` bumps (`ModulationVoices.cpp`, `clear()`). It is
  not a per-slot reuse count.
- Within one pool generation G, a slot goes Live(G), then `noteOff()` CAS to Free(G), then `claim()` CAS to
  Writing(G), then `publish()` stores Live(G). That is the *same* word again (ABA). A reader that copied some
  fields before the reuse and some after saw `Live(G)` both times and returned a voice that mixed two notes.
  The regression test reproduces exactly this: the copy holds track 7 (old note) and key 62 (new note), and the
  old check accepted it.
- A second weakness: relaxed field loads may be reordered after the final acquire load, so even without the ABA
  the old check did not bound the copied fields. The fix adds the fence that closes this.

## Fix (at the cause)

Each slot gets a per-slot claim counter (`Slot::claims`) that works as a seqlock sequence:
- `claim()`: after winning the CAS to Writing, `claims.fetch_add(1, release)` then
  `atomic_thread_fence(release)`, before `publish()` writes the fields.
- `beginRead()`: loads `claims` (acquire) *before* `state` (acquire), and records both in the `ReadMark`.
- `endRead()`: `atomic_thread_fence(acquire)`, then accepts only if both `claims` and `state` are unchanged.

Why it is correct. If the reader copied any field written by a later claim B, B's release fence pairs with the
reader's acquire fence, so `claims` in `endRead` shows B's bump, and the copy is refused. If the reader's first
`claims` load already saw B's bump, that release RMW orders B's Writing CAS before the reader's `state` load. The
reader then sees Writing (refused) or B's own Live, and in that case the fields are B's (acquire on B's publish).
A free alone still changes the word, so it is refused as before. A retrigger (`noteOn` on the same key) rewrites
only `startedAt` of the same note without a claim, as before. Either value belongs to that one note.

Audio-thread constraints. The fix adds one atomic RMW and one fence per claim, and one fence and one load per
read. Nothing allocates, frees, locks, waits or logs. No control command is added. Nothing about saved data
changes: the pool is runtime state only.

Siblings checked. `find()` and `activeCount()` read the state word too, but they do not copy a voice out. See
"Other findings" for `find()`. Every other writer of a slot's fields goes through `claim()`/`publish()`
(`noteOn` is the only caller of `publish`/`claim` in product code). The read seam (`beginRead`/`endRead`) is
used only by `voice()`.

Commits:
1. `test(new-p8-169): a begin/end read seam ... (no behaviour change)`. `voice()` is split into
   `beginRead()`/`endRead()` with the old logic, so the fix patch can be reversed without removing the seam.
2. The fix plus the regression test plus this report.

## Regression test

`tests/src/core/InstrumentRoutingTest.cpp`, `InstrumentRoutingTest::aVoiceReadAcrossAReuseOfItsSlotIsRefused`.
It is deterministic: no threads, no sleeps. It drives the interleaving through the seam:
1. noteOn(7,0,60) is a live voice in slot S.
2. `beginRead(S)`, then copy track and channel.
3. `noteOff(7,0,60)` and `noteOn(9,1,62)`. The test asserts the new voice is in the same slot S.
4. Copy key and startedAt. The test asserts the copy is mixed (track 7, key 62).
5. `endRead(S, mark)` must be false.
6. A fresh `voice(S)` returns note 9 whole.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p8-169.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build (seam, no fix) | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/01-build-red.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R InstrumentRoutingTest --output-on-failure > logs/02-test-red.log 2>&1` | 8 (`FAIL! aVoiceReadAcrossAReuseOfItsSlotIsRefused() '!ModulationVoices::endRead(slot, mark)' returned FALSE`; Totals 23 passed, 1 failed) |
| GREEN build | `cmake --build build -j4 --target zene InstrumentRoutingTest ModulationAudioViewTest > logs/03-build-green.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R 'InstrumentRoutingTest\|ModulationAudioViewTest' --output-on-failure > logs/04-test-green.log 2>&1` | 0 (100% tests passed out of 2) |
| 4b revert | `git diff -- include/ModulationVoices.h src/core/ModulationVoices.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build | `cmake --build build -j4 --target zene InstrumentRoutingTest > logs/05-build-revert.log 2>&1` | 0 |
| 4b test without fix | `cd build/tests && ctest -R InstrumentRoutingTest --output-on-failure > logs/06-test-revert.log 2>&1` | 8 (same FAIL! line; 23 passed, 1 failed) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b build | `cmake --build build -j4 --target zene InstrumentRoutingTest ModulationAudioViewTest > logs/07-build-reapply.log 2>&1` | 0 |
| 4b test with fix | `cd build/tests && ctest -R InstrumentRoutingTest --output-on-failure > logs/08-test-reapply.log 2>&1` | 0 (100% tests passed out of 1) |
| full build | `cmake --build build -j4 > logs/09-build-all.log 2>&1` | 97 (refused by the guard: "bunny-guard: build a named target ... (full builds are the parent's job)") |
| family build | `cmake --build build -j4 --target zene RackZoneFeedRunTest ModulationLayerValueTest ModulationLayerTest ModulationAudioViewTest ModulationLayerProjectRoundTripTest RackZonesTest RackZoneRoutingTest InstrumentRoutingTest ModulationRateTest > logs/09-build-family.log 2>&1` | 0 |
| family tests | `cd build/tests && ctest -R 'Modulation\|InstrumentRouting\|RackZone' --output-on-failure > logs/10-test-family.log 2>&1` | 0 (100% tests passed out of 9) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/11-gates.log 2>&1` | 1. **BLOCKED**: the script's own `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` was refused by the session guard ("bunny-guard: ... is not allowed in a Bunny lane"), so no PASS/FAIL table was produced. Per the run rules I did not work around the guard. |

The full build is the only build step left unverified: named targets only, because the guard refuses full builds.

## Gate items I could check by hand (the gate script itself did not run)

- Registration: no new product file. `include/ModulationVoices.h` and `src/core/ModulationVoices.cpp` are fork
  sources (`tests/fork-sources.txt` lists both), so no `upstream-modifications.txt` entry is needed. The test file
  already exists.
- Complexity: the new or changed functions `beginRead`, `endRead`, `voice` and `claim` each have a CCN of 5 or less.
- File length: `src/core/ModulationVoices.cpp` and `include/ModulationVoices.h` stay under 200 lines each.
  The test body went into `InstrumentRoutingTest.cpp` (about 330 lines), not into `InstrumentRoutingTestParts1.h`,
  which is already over 500 lines.
- Header change: every target that includes the header and was named was rebuilt, and `lmmsobjs`/`zene`/`zene_api`
  were rebuilt through `zene`.

## Other findings (not fixed here)

- `ModulationVoices::noteOn()` retrigger path: `find()` returns a slot index, and `startedAt` is then stored
  without re-checking that the slot still holds that note. If a control-thread `clear()` retires the voice and
  another track's note re-claims the slot in between, the retrigger writes its start time into the other note's
  voice.
- `ModulationVoices::find()` matches on fields read with relaxed loads and no re-check, so a concurrent reuse of a
  slot by another track can, in principle, produce a false match or a miss. The same seqlock mark could guard it.
- Local TSan does not run on this box. The memory-order argument above is reasoned from the C++ fence-fence
  synchronisation rules (the standard seqlock pattern), not observed under a race detector.

Delegation: Sonnet wrote the regression test and ran the RED build and test (logs 01-02). Haiku ran the
includer analysis and the GREEN build and test (logs 03-04). A second Haiku ran the 4b revert and re-apply proof
(logs 05-08); its full-build step was refused by the guard. I designed the seam and the fix, reviewed both diffs,
ran the family build and tests and the gate script myself (logs 09-11), and wrote this report.

## Self-check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-169 > logs/12-submit-check.log 2>&1`
gave EXIT=1. Its items: PASS commits on the branch, PASS working tree clean, PASS report, PASS tests added or changed, and
FAIL gates (feature_check.py). That FAIL is the guard refusal described at the top. It is not a gate verdict.

- Red without the fix, green with it: yes. With `fix.patch` (the product files only) reverted, `ctest -R InstrumentRoutingTest`
  gave EXIT=8 with `FAIL! ... aVoiceReadAcrossAReuseOfItsSlotIsRefused() '!ModulationVoices::endRead(slot, mark)' returned FALSE`
  (logs/06-test-revert.log). Re-applied, it gave EXIT=0 with "100% tests passed out of 1" (logs/08-test-reapply.log).
- Deterministic: yes. Single thread, no sleeps and no timing. The interleaving is driven through the private read seam
  `ModulationVoices::beginRead()` / `endRead()` (`InstrumentRoutingTest` is a friend). The test calls `noteOff`/`noteOn`
  between them, and it asserts that the same slot was reused.
- At the cause and complete: the cause is that the slot word repeats across free, re-claim and publish within one pool
  generation. The counter is bumped at the single place a slot changes owner (`claim()`, whose only caller is `noteOn`).
  `voice()` is the only reader that copies a voice out, and it is the only user of `beginRead`/`endRead`. The siblings
  `find()` and `activeCount()` were read. Their separate concerns are listed under "Other findings" and are not changed
  here. The header was changed together with the .cpp, and every named dependent target was rebuilt
  (logs/03-build-green.log, logs/09-build-family.log, EXIT=0). Family tests: 9/9 passed (logs/10-test-family.log).
- No collateral damage: the pool is runtime-only state. Nothing is saved or loaded, so projects are unaffected. No
  limit or check was added for other callers. A read that the old code accepted is refused only when the slot was
  re-claimed during it, and the reader then reports that voice the next block, as the existing comment in `voice()`
  states. No allocation, lock, wait or log was added on the audio path: one atomic RMW plus a fence per claim, and one
  load plus a fence per read.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable. The verdict on the bug is REAL, shown by the red run above.
