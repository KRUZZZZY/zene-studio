FIXED

# cluster new-p23-179: ModulationVoices::noteOn can write a reused slot (round 3)

History: round 1 (Writing-hold) lost a concurrent note-off, allowed a duplicate voice and retried
unboundedly; round 2 (Held + end bit on a 32-bit word) removed those but its regression tests still
drove private helpers, a retrigger could take (and briefly hold) a *different* note's reused slot,
a held voice was invisible to readers, and a new note-on after a note-off recorded against a held
voice found the dying slot and was lost. Round 3 redesigns slot ownership around a per-claim word
and rewrites every lifecycle test to drive the public `noteOn`/`noteOff` through two hooks.

## Decision: REAL

Pre-fix `noteOn()` was `find()` then an unconditional `startedAt` store. In one pool generation a
slot goes Live(G) -> Free -> Writing(G) -> Live(G): the same word again, so a retrigger delayed
between `find()` and its store overwrote a reusing note's start time. The control run below (the
original unsafe body restored on top of the new helpers) reproduces it: `startedAt` 99 instead of 2.

## Fix (`include/ModulationVoices.h`, `src/core/ModulationVoices.cpp`)

- Slot state is a 64-bit atomic: `(claim sequence << 32) | (generation << 3) | (end << 2) | kind`
  (`ModulationVoices.h` `Slot`, `makeWord`). `claim()` bumps the sequence (`ModulationVoices.cpp`
  `claim()`), so a word `find()` returns is unique to one claim's voice. The old `claims` counter is
  folded into it.
- `find()` returns `Found{slot, word}` (the exact observed word), matching Live and Held voices
  that have not ended (`isVoice`).
- `noteOn()` (bounded: `UpdateAttempts = 4` re-finds, no unbounded loop on the audio worker):
  no voice -> claim+publish; voice found Held -> return without claiming (no duplicate; the holder
  restarts it); else `restart()` CASes Live(word) -> Held(word). Success proves the same
  incarnation, so there is no field recheck and no take of another note's slot; failure re-finds.
  The holder stores `startedAt` and `settleRestart()` CASes Held -> Live, or stores Free if the CAS
  lost to a recorded end.
- `noteOff()` (bounded, 4 re-finds): `end()` CASes Live(word) -> Free, or sets the end bit on the
  exact Held word, which the holder honors; no note-off is discarded.
- A Held voice stays visible: `beginRead`/`endRead`/`activeCount` use `isVoice` (Live, or Held
  without an end); `endRead` compares sequence+generation, so a read across a reuse is still refused.
  A Held voice whose end was recorded is not a voice, so a new note-on of that note claims its own
  slot (`claim()` never takes Held) and a later note-off finds only the new voice.
- Generation is 29 bits and masked consistently (`generationMask`; `currentGeneration()` masks).
- Test seams (null in production, one atomic load each): `setFindHitHookForTesting` (in `find()`
  before a hit returns) and `setHeldHookForTesting` (in `restart()` right after the Held CAS).
- Siblings checked: `claim()/publish()/clear()` keep their protocol (`clear()` still only bumps the
  generation); `claimable()` takes neither Writing nor Held; `InstrumentTrackNotes.cpp` and
  `ModulationLayerPublisher.cpp` use only the public API (unchanged signatures).

Audio-thread constraints: no allocation, lock, wait or log; per-call work is bounded (<= 4 x
64-slot scan plus single-word CASes); no control command; runtime-only state, no saved data.

## Regression tests (`tests/src/core/InstrumentRoutingTest.cpp`, all through public noteOn/noteOff)

1. `aRetriggerAcrossAReuseOfItsSlotDoesNotRewriteTheNewVoice`: find-hit hook frees the found note
   and re-claims its slot for note 9 inside the retrigger's own `find()`; the stale 99.0 must not land.
2. `aNoteOffWhileARetriggerHoldsItsVoiceEndsIt`: held hook runs a public `noteOff`; the voice must end.
3. `aSameNoteNoteOnWhileARetriggerHoldsItsVoiceDoesNotDuplicateIt`: held hook runs a same-note
   `noteOn` (and reads the voice): it stays visible, no second slot, one `noteOff` empties the pool.
4. `aNewNoteOnAfterANoteOffWhileHeldGetsItsOwnVoice`: held hook runs `noteOff` then `noteOn` of the
   same note: the new note gets exactly one voice of its own.

Tests find slots only through the public `voice()` reader (`slotOf`), so they build and run
unchanged against the previous design. `InstrumentRoutingTestParts1.h:555` only widens `liveNow`
to `uint64_t` (the word grew; `stateWord(gen, kind)` is kept).

## Commands and EXIT codes (logs: /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-179.r3/logs)

Seam commit `e888c5a87b` adds only `setHeldHookForTesting` to the round-2 code (no behaviour change)
so the new tests build against the old design.

| Step | Command | EXIT |
|---|---|---|
| RED build (new tests on round-2 code + seam) | `cmake --build build --target zene InstrumentRoutingTest -j4 > build-01-red.log` | 0 |
| RED test | `ctest -R '^InstrumentRoutingTest$' --output-on-failure > test-01-red.log` (build/tests) | 8: test 3 FAIL `s_visibleWhileHeld` (held voice invisible to readers) `InstrumentRoutingTest.cpp:548`; test 4 FAIL `fresh >= 0 && fresh != found` (new note lost) `:572`; Totals 30 passed, 2 failed |
| GREEN build | `cmake --build build --target zene InstrumentRoutingTest ModulationAudioViewTest -j4 > build-03-green.log` | 0 (build-02 failed on `stateWord`, fixed, see above) |
| GREEN test | `ctest -R '^InstrumentRoutingTest$' --output-on-failure > test-03-green.log` | 0 |
| 4b reverse | `git diff -- include/ModulationVoices.h src/core/ModulationVoices.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build / test without fix | `build-04-revert.log` / `test-04-revert.log` | 0 / 8 (same two FAIL as RED; Totals 30 passed, 2 failed) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| Unsafe-`noteOn` control (original `find`+blind `startedAt` store on top of the new helpers; temporary, restored byte-for-byte, `cmp` vs `fix.patch` identical) | `build-05-control.log` / `test-05-control.log` | 0 / 8: test 1 FAIL `v.startedAt` actual 99 expected 2.0 `InstrumentRoutingTest.cpp:506`; tests 2-4 FAIL `s_hookRuns == 1` (no hold in the unsafe body); Totals 28 passed, 4 failed |
| Final build (fix restored) | `cmake --build build --target zene InstrumentRoutingTest ModulationAudioViewTest ModulationLayerValueTest ModulationLayerTest ModulationLayerProjectRoundTripTest ModulationRateTest -j4 > build-06-final.log` | 0 |
| Final green | `ctest -R '^InstrumentRoutingTest$' --output-on-failure > test-06-green.log` | 0 |
| Family | `ctest -R 'Modulation\|InstrumentRouting' --output-on-failure > test-06-family.log` | 0 (6/6 passed) |
| Gates | `python3 .../feature_check.py <worktree> > gates-01.log` | 0 (all PASS, `RESULT: PASS`) |

Note on the red run: against the round-2 code only tests 3 and 4 fail (that design already
honored a note-off during a hold); they are the defects round 3 removes. Tests 1-4 together fail
against the original unsafe `noteOn` (control run), which is the stale-write bug of the finding.

## Other findings (not fixed here)

- Two concurrent first note-ons of the same note, with no voice yet, can both claim a slot
  (`find()` cannot match a Writing slot and waiting is not allowed on the audio thread). Pre-existing;
  same-track event streams serialise same-note ordering. Unchanged.
- Under sustained rival churn a retrigger or note-off is dropped after 4 attempts (the bounded
  alternative to rescanning forever); each drop implies a rival completed a transition.
- A note-on racing `clear()` can restart a voice of the just-retired pool (invisible, claimable);
  it is the same semantics `publish()` has always had for a claim spanning a clear.
- Local TSan does not run on this box: the ordering argument (single-word CAS per transition,
  sequence bump before field stores with release/acquire fences paired in `endRead`) is reasoned,
  not observed under a race detector.

## Self-check

- Fails without the fix, passes with it: yes (4b above: EXIT 8 / 0), and the unsafe-`noteOn`
  control fails test 1 on the stale `startedAt` write through the public `noteOn`.
- Deterministic: yes; single thread, no sleeps or timing; interleavings are injected by the
  find-hit and held hooks inside the public calls; timestamps injected.
- At the cause and complete: the cause was acting on a `find()` slot without proving it is still
  that voice; the per-claim sequence in the CAS word proves it, and `noteOff` uses the same
  protocol. Readers, `activeCount`, `claim`, `publish` and `clear` checked and kept consistent.
- No collateral damage: runtime-only pool, no saved-data change, public API unchanged.
- Realtime/commands: bounded, nonblocking, nothing allocated/locked/logged; no control command added.
- Delegation: Haiku ran the red, green, 4b-revert and control builds/tests (4 starts) and reported
  exit codes and failing assertions, which I checked against the log tails; its fifth start was
  refused by the budget hook, so I ran the final build, family tests and gates myself.
