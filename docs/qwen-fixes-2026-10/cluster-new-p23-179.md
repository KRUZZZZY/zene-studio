FIXED

# cluster new-p23-179: ModulationVoices::noteOn can write a reused slot

## Decision: REAL

- Before the fix, `src/core/ModulationVoices.cpp:46-56` (pre-fix lines): `noteOn()` called
  `find(track, channel, key)`, and on a hit stored `startedAt` unconditionally:
  `m_slots[existing].startedAt.store(seconds, relaxed)`. Nothing rechecked that the slot still
  held that note at the store.
- The slot word is `(poolGeneration << 2) | State` (`include/ModulationVoices.h`, `stateWord()`),
  and within one pool generation a slot goes Live(G), `noteOff()` CAS to Free(G), `claim()` CAS to
  Writing(G), `publish()` stores Live(G) - the same word again. So between `find()` and the store,
  another worker can end the found note, and a second note can claim the same slot (claim scans from
  slot 0) and publish its own `startedAt`; the delayed retrigger then overwrites that other note's
  start time with its own stale `seconds`. The per-voice cycle of the second note then runs from
  the wrong time. This is the same ABA shape the reader side already guards with the `claims`
  seqlock counter (`beginRead`/`endRead`); the retrigger writer had no equivalent guard.
- The regression test below reproduces exactly the bad interleaving deterministically through a
  seam (see "Fix"): with the old logic the stale store lands on the reusing note, with the fix it
  does not.

## Fix (at the cause)

`noteOn()`'s retrigger is now taken under Writing ownership and revalidated there, and the sibling
writer `noteOff()` uses the same validation before freeing:

- `takeLive(slot, track, channel, key)` (`src/core/ModulationVoices.cpp:74-99`): loops on the slot
  word while it is Live in the current pool generation and CASes the whole word Live(G) ->
  Writing(G). While Writing, the fields cannot change under the holder: `claimable()`
  (`ModulationVoices.cpp:119-129`) never takes a Writing slot, and `noteOff()` frees only a taken
  Live slot. Under that ownership it rechecks the fields (`matches()`, `:67-72`): on a match the
  caller holds the voice; on a mismatch (a same-generation reuse published the same Live word for
  a different note) it restores Live(G) and returns no hold. Generation is re-read every iteration,
  so a `clear()` between `find()` and the take retires the voice instead of restarting it.
- `restartLive(hold, seconds)` (`:110-117`): stores `startedAt`, then `restoreLive()` (`:101-108`)
  puts the slot back Live in the generation it was taken in (a clear that ran while held retires
  it, exactly as in `publish()`). No reuse can intervene between validation and the store, because
  the slot is Writing throughout.
- `noteOn()` (`:43-65`): `find()` is now only a hint. On a failed take it decides again from
  scratch (re-find, or claim a new slot and publish) instead of writing the found index. Each
  retry follows another worker's completed free/claim/publish/state change.
- `noteOff()` (`:176-188`): same sibling fix. It takes the found slot with `takeLive()` and frees
  only on a validated hold; before, it CASed Live -> Free by slot index, which a completed reuse
  (same Live word) would have satisfied for the wrong note.
- `find()` now uses the shared `matches()` helper (`:38`); its behaviour is unchanged, and both of
  its writers revalidate under `takeLive()`, so a relaxed field read that matches a reused slot is
  refused there rather than acted on.

Why not just recheck state before the store: a recheck narrows but does not close the window
(free + re-claim + publish can still land between the recheck and the store, restoring the exact
Live word). A `startedAt` CAS loop has the same hole when the reusing note's start happens to
equal the old value. Writing ownership is the mechanism the pool already uses to make a slot's
fields stable (`claim()`/`publish()`), so the restart joins that protocol instead of adding a new
one.

Siblings checked, unchanged because already safe under their existing protocol:

- `publish()` (`:159-174`): only the `claim()` owner writes fields, into a Writing slot nobody
  else can take; its unconditional stores are the owner half of that protocol.
- `claim()` (`:131-157`): CASes the whole word and re-reads the generation after every failed
  exchange; `claimable()` excludes Writing, which is what protects a held restart slot.
- `clear()`: bumps only the pool generation; held/taken slots restore their own generation and
  stay retired, as `publish()` already did. No writer waits for a clear.
- `voice()`/`beginRead()`/`endRead()`: a reader refuses a Writing slot, so a held restart is
  invisible for the few stores it lasts and reported whole next block; a reader spanning a
  restart sees the same note's old or new `startedAt`, both belonging to that note (the retrigger
  semantics the pool already had).
- `activeCount()/dropped()`: read-only / claim-failure counter; during a restart hold the voice
  briefly counts as being written, as it already did during `publish()`.

Audio-thread constraints: the fix adds one CAS loop on an existing atomic word and one extra
state store per retrigger/note-off. Nothing allocates, frees, locks, waits (retries only follow
another worker's completed change) or logs; no control command is added; the pool is runtime-only
state, so saved projects are unaffected and no limit changed for any caller.

Commits:

1. `bb970f1f6e` `test(new-p23-179): a take/restore/restart seam for ModulationVoices retrigger (no behaviour change)`:
   `noteOn()`'s retrigger was split into `takeLive()`/`restoreLive()`/`restartLive()` with the old
   unconditional-store logic, so the fix patch can be reversed without removing the seam.
2. The fix, the regression test, and this report (this commit).

## Regression test

`tests/src/core/InstrumentRoutingTest.cpp`,
`InstrumentRoutingTest::aRetriggerAcrossAReuseOfItsSlotDoesNotRewriteTheNewVoice`.
Deterministic, single thread, no sleeps or timing; it drives the interleaving through the seam
(`InstrumentRoutingTest` is a friend, as for the existing `beginRead`/`endRead` test):

1. `noteOn(7,0,60,1.0)` is live; `find()` returns its slot (the delayed retrigger's first half).
2. `noteOff(7,0,60)`, then `noteOn(9,1,62,2.0)`; assert note 9 is live in the same slot at 2.0.
3. The delayed retrigger resumes: `takeLive(found,7,0,60)` must not take the slot,
   `restartLive(...,99.0)` must not rewrite note 9 (still track 9, key 62, startedAt 2.0).
4. The public `noteOn(7,0,60,99.0)` then voices the old note in a different slot at 99.0, note 9
   untouched, `activeCount()==2`.
5. Fresh pool: `takeLive()` succeeds, then while the restart holds the slot `noteOff(7,0,60)` must
   not free it and `noteOn(9,1,62,2.0)` must take a different slot; `restartLive(held,3.0)` leaves
   note 7 at 3.0 and note 9 at 2.0, `activeCount()==2`.

The normal retrigger path (same voice restarted, pool exhaustion at 64 dropping 3, `clear()`)
remains covered by the existing `voicePoolIsFixed` test, which passes unchanged; the new test
adds the reuse paths above.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-179.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| Seam build | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/build-01-seam.log 2>&1` | 0 |
| Seam test (no behaviour change) | `ctest -R InstrumentRoutingTest --output-on-failure > logs/test-01-seam.log 2>&1` (from `build/tests`) | 0 |
| RED build (test added, seam still unconditional) | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/build-02-red.log 2>&1` | 0 |
| RED test | `ctest -R InstrumentRoutingTest --output-on-failure > logs/test-02-red.log 2>&1` | 8 (`FAIL! aRetriggerAcrossAReuseOfItsSlotDoesNotRewriteTheNewVoice() 'stale.slot < 0' returned FALSE`; Totals 26 passed, 1 failed) |
| GREEN build | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/build-03-green.log 2>&1` | 0 |
| GREEN test | `ctest -R InstrumentRoutingTest --output-on-failure > logs/test-03-green.log 2>&1` | 0 |
| Family build | `cmake --build build --target zene InstrumentRoutingTest ModulationLayerValueTest ModulationLayerTest ModulationAudioViewTest ModulationLayerProjectRoundTripTest ModulationRateTest -j4 > logs/build-04-family.log 2>&1` | 0 |
| Family tests | `ctest -R 'Modulation\|InstrumentRouting' --output-on-failure > logs/test-05-family.log 2>&1` | 0 (100% tests passed out of 6; an earlier run `test-04-family.log` EXIT=8 was only the not-yet-built family binaries, `InstrumentRoutingTest` itself passed there) |
| 4b make patch + reverse | `git diff -- src/core/ModulationVoices.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build without fix | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/build-06-revert.log 2>&1` | 0 |
| 4b test without fix | `ctest -R InstrumentRoutingTest --output-on-failure > logs/test-06-revert.log 2>&1` | 8 (same `FAIL! ... 'stale.slot < 0' returned FALSE`, Loc `InstrumentRoutingTest.cpp(408)`; Totals 26 passed, 1 failed) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b build with fix | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/build-07-reapply.log 2>&1` | 0 |
| 4b test with fix | `ctest -R InstrumentRoutingTest --output-on-failure > logs/test-07-reapply.log 2>&1` | 0 |
| Final family build | `cmake --build build --target zene InstrumentRoutingTest ModulationLayerValueTest ModulationLayerTest ModulationAudioViewTest ModulationLayerProjectRoundTripTest ModulationRateTest -j4 > logs/build-08-family.log 2>&1` | 0 |
| Final family tests | `ctest -R 'Modulation\|InstrumentRouting' --output-on-failure > logs/test-08-family.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-179 > logs/gates-01.log 2>&1` | 0 (all PASS, `RESULT: PASS`) |

Note: the first family ctest run (`logs/test-04-family.log`, EXIT=8) ran before those five
Modulation binaries existed in this build tree (`Unable to find executable` x5); they were built
(`build-04-family.log`) and the family then passed (`test-05-family.log`).

## Other findings (not fixed here)

- Concurrent note-ons for the *same* `(track, channel, key)` from two threads could still race in
  `find()`/`claim()` (both miss, both claim different slots). That predates this fix - the old
  find-then-claim path had the same window for a brand-new note - and the pool's callers serialize
  one track's event stream (`ModulationLayerPublisher::voiceChanged` from
  `InstrumentTrack::processOutEvent`), while workers of different tracks are exactly the
  cross-note reuse this fix closes. Local TSan does not run on this box (per the run brief), so
  the memory-order argument is reasoned from the CAS/Writing-ownership protocol, not observed
  under a race detector.
- For the same serialized-per-track reason, a `noteOff` that arrives while a restart of the same
  note holds its slot sees Writing and does not free it, just as a `noteOff` arriving during
  `publish()` already did not find the voice. Not changed here.

## Self-check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-179`
(`logs/submit-01.log`) gave EXIT=0: PASS commits on the branch, PASS working tree clean, PASS
report, PASS tests added or changed, PASS gates; its five ASK items are answered here from the
evidence above. The ALREADY-FIXED/FALSE-POSITIVE item is not applicable: the verdict is REAL /
FIXED, shown by the red runs below.

- Red without the fix, green with it: yes, twice - the initial RED run (`logs/test-02-red.log`,
  EXIT=8) and the 4b reversal (`logs/test-06-revert.log`, EXIT=8, same FAIL line) against
  `logs/test-07-reapply.log` EXIT=0. The reversal used `git diff -- src/core/ModulationVoices.cpp`
  only, because the seam commit `bb970f1f6e` landed first with no behaviour change.
- Deterministic: yes. Single thread, injected timestamps (1.0/2.0/99.0/3.0), no sleeps, no real
  racing; the interleavings are driven through the `takeLive`/`restartLive` seam between the
  `find()` hint and the `startedAt` store.
- At the cause and complete: the cause was the unconditional store after `find()`. The fix
  validates under Writing ownership in `takeLive()` and makes `noteOn()` re-decide on failure;
  the sibling writer `noteOff()` was given the same validation (it had the same ABA window,
  freeing by slot index). `publish()`/`claim()` were checked and are safe by the same Writing
  protocol; `clear()` and the reader seqlock interact as described above. Header
  (`include/ModulationVoices.h`) and implementation changed together (seam commit), and every
  named target including the header was rebuilt (`zene` plus the six family tests).
- No collateral damage: runtime-only voice pool; no saved data, project format, limit or
  caller-visible behaviour changes outside the stale-write and stale-free windows. The pool-full
  drop count, retrigger-in-place, generation retirement on `clear()`, and reader refusal of
  Writing slots are unchanged, and `voicePoolIsFixed` plus the five Modulation family tests pass
  (`logs/test-08-family.log`, EXIT=0).
- Realtime/undo/commands: no allocation, lock, wait or log added on the audio path; no control
  command added; nothing undoable is touched.
- Registration/gates: no new product file; `include/ModulationVoices.h` and
  `src/core/ModulationVoices.cpp` are already fork sources, so no `upstream-modifications.txt`
  entry is needed; the gates pass (`logs/gates-01.log`, EXIT=0, complexity and file-length PASS
  with no new items).
