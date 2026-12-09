FIXED

# cluster new-p23-179: ModulationVoices::noteOn can write a reused slot (round 2)

Round 1 was sent back: taking the slot as Writing made `find()` skip it, so a note-off arriving
during a restart was discarded (and the restart resurrected the voice), a same-note note-on
claimed a second slot (duplicate voice), the retry loop was unbounded, and the regression drove
the helper seam instead of the public `noteOn` (restoring the unsafe `noteOn` still passed). This
round redesigns slot ownership and rewrites the tests. All four points are addressed below and
each is covered by a named deterministic test.

## Decision: REAL (unchanged from round 1)

- Pre-fix `noteOn()` (`src/core/ModulationVoices.cpp` pre-round-1 lines 46-56): `find()` then an
  unconditional `startedAt` store. Within one pool generation a slot goes Live(G) -> Free(G) ->
  Writing(G) -> Live(G): the same word again. A retrigger delayed between `find()` and its store
  could overwrite a reusing note's start time.
- Round 1's Writing-hold fixed that one write but broke two lifecycle interleavings (lost
  note-off during the hold; duplicate voice from a same-note note-on during the hold), which the
  round-1 RED runs below reproduce on the round-1 code.

## Fix (round 2): Held state + end bit in the slot word, held-aware find, bounded attempts

State word layout (`include/ModulationVoices.h:119-165`): generation (29 bits) | end flag (bit 2,
`endBit`) | kind (2 bits). Kinds: Free=0, Writing=1 (claim being filled by `publish()`), Live=2,
**Held=3** (a live voice taken by `takeLive()` while revalidated/restarted/ended; fields stable
because `claim()` never takes Held and only the holder's settle or a recorded end transitions it).

- `takeLive()` (`ModulationVoices.cpp:86-110`): CASes Live(G) -> Held(G, end=0) on the whole word,
  then rechecks track/channel/key under Held (fields stable; the word alone repeats across a
  same-generation reuse). Mismatch settles back to Live (or Free if ended meanwhile).
- `settleHeld()` (`:114-135`): the holder's exit, CASing the exact Held word to Live or Free.
  The end bit is read from the very word exchanged, so a note-off recorded during the hold cannot
  slip between check and restore: the slot settles Free instead of resurrecting Live.
- `requestHeldEnd()` (`:138-156`): a note-off that finds its voice Held records its end by CASing
  Held(G,0) -> Held(G,1) on that same word (after checking the stable Held fields). Exactly one of
  {holder settle, end record} wins the word; the loser reloads and re-decides. No lost note-off.
- `find()` (`:30-41`) now also matches Held slots (stable fields, current generation) - never
  Writing slots (fields being filled, unstable). So a concurrent same-note note-on sees the one
  held voice instead of `find()==-1` + a duplicate claim.
- `noteOn()` (`:51-79`) and `noteOff()` (`:229-248`): bounded loops, `UpdateAttempts = 4`
  (`include/ModulationVoices.h:102`). Every retry follows a rival's completed transition. On
  exhaustion `noteOn` drops its restart update **without claiming** (no duplicate; the rival's
  settled voice stands) and `noteOff` returns. `takeLive()`/`settleHeld()` CAS loops are on a
  single word, the established `claim()` pattern, each iteration reloading after a lost exchange.
- `restartLive()` (`:162-172`): stores `startedAt` only under Held ownership, then settles; an
  end recorded meanwhile frees the slot (the store is then residue a later `publish()` overwrites).
- Siblings checked, unchanged because already safe under their protocols: `claim()`/`publish()`
  (Writing owner only; `claimable()` at `:119-129` takes neither Writing nor Held),
  `clear()` (generation bump only; settle uses the take's generation, retiring as `publish()`
  did), `voice()`/`beginRead()` (refuses non-Live, so a Held voice is reported next block),
  `activeCount()/dropped()` (Live-only count; drop counter only on claim failure in `publish()`).
  The `find()` test hook (`ModulationVoices::setFindHitHookForTesting`, null in production) is
  invoked from `find()` just before a hit returns, so a test can drive the reuse interleaving
  inside the public `noteOn`'s own `find()`.

Audio-thread constraints: no allocation, lock, wait or log added; work per call is bounded
(4 attempts × 64-slot scans worst case, a few single-word CAS loops); no control command added;
the pool is runtime-only state (no saved-data change); generation width 30->29 bits is internal
state only.

## Regression tests (`tests/src/core/InstrumentRoutingTest.cpp`)

1. `aRetriggerAcrossAReuseOfItsSlotDoesNotRewriteTheNewVoice` (~line 415): drives the **public**
   `noteOn(7,0,60,99.0)`; the find-hit hook (`reuseSlotOnFindHit`, one-shot, clears itself first)
   frees the found note and re-claims its slot for note 9 (1,62,2.0) inside that call's own
   `find()`. Asserts the hook ran, note 9 keeps startedAt 2.0 in the found slot, note 7 is voiced
   in another slot at 99.0, `activeCount()==2`. Restoring the original unsafe `noteOn` body
   (helpers and hook retained) fails this test at the startedAt compare (control run below).
2. `aNoteOffWhileARestartHoldsItsVoiceEndsIt` (~line 449): holds the voice through the same
   `takeLive` public `noteOn` uses, calls public `noteOff`, then `restartLive` must settle Free:
   `voice()==false`, `activeCount()==0`, slot reusable.
3. `aSameNoteNoteOnWhileARestartHoldsItsVoiceDoesNotDuplicateIt` (~line 466): holds the voice,
   calls public same-note `noteOn(...,99.0)` in the window; it must still find the one held slot
   (no second claim), the holder settles at 3.0, `activeCount()==1`, one `noteOff` reaches 0.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-179.r2/logs)

| Step | Command | EXIT |
|---|---|---|
| Hook seam build/test (no behaviour change) | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/build-01-seam.log` ; `ctest -R InstrumentRoutingTest > logs/test-01-seam.log` | 0 / 0 |
| RED build (tests on round-1 code) | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/build-02-red.log` | 0 |
| RED test | `ctest -R InstrumentRoutingTest --output-on-failure > logs/test-02-red.log` | 8 (test 2 FAIL `!voices.voice(found, &v)` at `InstrumentRoutingTest.cpp:459`; test 3 FAIL compare at `:475`; test 1 passed on round-1 logic; Totals 27 passed, 2 failed) |
| Surgical control build (original unsafe `noteOn` body restored, helpers/hook kept; temporary, reverted with `git checkout`) | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/build-03-control.log` | 0 |
| Surgical control test | `ctest -R InstrumentRoutingTest --output-on-failure > logs/test-03-control.log` | 8 (test 1 FAIL startedAt compare at `:438` - stale 99.0 overwrote the reusing note; Totals 26 passed, 3 failed) |
| GREEN build | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/build-04-green.log` | 0 |
| GREEN test | `ctest -R InstrumentRoutingTest --output-on-failure > logs/test-04-green.log` | 0 |
| Family build/test | `build-05-family.log` / `test-05-family.log` (`Modulation\|InstrumentRouting`, 6 tests) | 0 / 0 |
| Gates (first) | `feature_check.py > logs/gates-01.log` | 1 (FAIL complexity: `settleHeld` CCN 11) |
| CCN refactor + rebuild/test | extracted `validIndex`/`settleTarget` helpers; `build-09-green2.log` / `test-09-green2.log` | 0 / 0 |
| Gates (final) | `feature_check.py > logs/gates-02.log` | 0 (all PASS, `RESULT: PASS`) |
| 4b reverse | `git diff -- include/ModulationVoices.h src/core/ModulationVoices.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build/test without fix | `build-10-revert.log` / `test-10-revert.log` | 0 / 8 (tests 2 and 3 FAIL as in RED; Totals 27 passed, 2 failed) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b build + family test with fix | `build-11-family.log` / `test-11-family.log` | 0 / 0 |

Round-1 commits remain on the branch history (seam `bb970f1f6e`, round-1 fix `3e827b1e20`); round 2
adds the hook seam commit `2ed15730c` and this round's fix+tests+report commit.

## Other findings (not fixed here)

- A note-on for a note whose first publish is still Writing (being filled by a rival) can still
  duplicate, as it could before round 1: `find()` cannot match unstable Writing fields, and
  waiting is not allowed on the audio thread. Pre-existing; same-track event streams are the
  serialization the pool relies on for same-note ordering. Noted, not changed.
- Under extreme contention (rivals completing transitions on every attempt) a restart update or
  note-off can be dropped after `UpdateAttempts` - the bounded alternative to rescanning forever
  on an audio worker. Each dropped attempt implies a rival completed work, so this needs
  sustained same-slot churn to trigger.
- Local TSan does not run on this box (per the run brief); the ordering argument is reasoned from
  the single-word CAS protocol (holder settle vs end record), not observed under a race detector.

## Self-check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-179`
(`logs/submit-01.log`) gave EXIT=0: PASS commits, PASS working tree clean, PASS report, PASS tests
added/changed, PASS gates, `RESULT: PASS - submit`. Its ASK items are answered here with evidence:

- Fails without product change, passes with it: yes - 4b above (EXIT=8 without, 0 with), plus the
  surgical unsafe-`noteOn` control (EXIT=8, test 1 fails at the stale-write compare) proving the
  rewritten test drives the public `noteOn` and catches its original unsafe body.
- Deterministic: yes - single thread, no sleeps/timing/races; interleavings driven by the
  find-hit hook inside public `noteOn` (test 1) and by holding through `takeLive` while calling
  public `noteOff`/`noteOn` (tests 2-3); timestamps injected (1.0/2.0/99.0/3.0).
- At the cause and complete: cause was the unvalidated store after `find()`; validation now
  happens under Held ownership with the end bit making note-off-during-hold atomic with the
  holder's settle; `find()` matching Held removes the duplicate-claim path; `noteOff` sibling
  fixed with the same take/settle/record protocol; `publish`/`claim`/`clear`/readers checked
  above. Header+cpp changed together; named includer targets rebuilt.
- No collateral damage: runtime-only pool, no saved-data/format change, no new caller-visible
  limits (the attempt bound only drops an update under sustained rival transitions, documented
  above); normal retrigger, pool exhaustion/dropped count and clear semantics unchanged and
  covered by the passing family tests.
- ALREADY-FIXED/FALSE-POSITIVE item: not applicable - verdict is REAL/FIXED.
- Realtime/undo/commands: bounded, nonblocking, no alloc/lock/log added; no control command; no
  registration change needed (both product files already fork sources); gates PASS
  (`logs/gates-02.log`, EXIT=0).
