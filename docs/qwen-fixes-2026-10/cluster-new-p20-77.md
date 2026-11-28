FALSE-POSITIVE

# Cluster new-p20-77 — "Default MIDI drain budget can be unbounded on the audio thread"

Finding (Luna patrol, BUG 8): `drainMidi()` "defaults `maxEvents` to `size_t`'s maximum and continues until the queue is empty".

## Verdict: FALSE-POSITIVE — `maxEvents` has no default, and every call site passes a finite budget

| Evidence | Where |
|---|---|
| `maxEvents` is a required positional parameter with no default value: `std::size_t maxEvents,` | `include/MidiHandoffQueue.h:653` |
| The only `numeric_limits::max()` default is `maxEmittedEvents` (`:655`), a second, optional cap on emitted frames. It can only tighten the bound, never loosen it | `include/MidiHandoffQueue.h:655`, `:672` |
| The loop is bounded by `maxEvents`: each iteration either returns or does `queue.pop()` then `++taken`; at the top of the next one `taken >= maxEvents` returns. Cuts add at most 16 per iteration. Producers refilling the queue cannot extend that | `include/MidiHandoffQueue.h:659-679` |
| History: `maxEvents` never had a default. `git log -S"maxEvents,"` shows it introduced as a required parameter; `numeric_limits` entered the file only with `maxEmittedEvents` (`git log -S"maxEmittedEvents"` → e24a598487, Q050-041) | git history, commands below |
| Every caller passes a finite budget: Carla `Capacity` | `plugins/CarlaBase/CarlaMidiHandoff.h:80` |
| Vestige `m_midiHandoff.capacity()` | `plugins/Vestige/Vestige.cpp:405` |
| ZynAddSubFx `m_midiHandoff.capacity()` | `plugins/ZynAddSubFx/ZynAddSubFx.cpp:387` |
| RemotePlugin `budget = MidiDrainPerPeriod(128) - min(128, m_midiSentSinceRequest)` | `src/core/RemotePlugin.cpp:452`, `:816`, `:834` |
| Existing test shows the cap leaves the rest queued (`drainMidi(queue, overflow, 2, ...)` takes only A, B) | `tests/src/core/MidiHandoffQueueTest.cpp:359-361` |

No code change, so there is no regression test to write; the bound is already pinned by the existing test above.

## Commands run (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p20-77.r1/logs)

| Command | Result |
|---|---|
| `cd build/tests && ctest -R MidiHandoffQueue` (test-1.log, binary not yet built) | EXIT=8, "Not Run" |
| `cmake --build build --target MidiHandoffQueueTest -j4` (build-1.log) | EXIT=0 |
| `cd build/tests && ctest -R MidiHandoffQueue --output-on-failure` (test-2.log) | EXIT=0, 1/1 passed |
| `git log --oneline -S"maxEvents," -- include/MidiHandoffQueue.h` | f7114c8414 (required parameter) |
| `git log --oneline -S"maxEmittedEvents" -- include/MidiHandoffQueue.h` | e24a598487 |

## Self-check

- Verdict has file:line evidence: yes (table above).
- No product code changed, so no new function, no CCN change, no test skip, no audio-thread change, no new control command.
- Not verified: a caller outside the searched tree (`drainMidi` matches across the repo were reviewed; only the five listed call `drainMidi` itself; `Vst3Host` uses a different function, `drainMidiIntoEventList`, not covered by this finding).

## Other findings

None.

Delegation: none. Haiku was unavailable (plan limit) and the one build and test run was small, so I ran it myself.

### ASK items
- Regression test red/green: not applicable, no product change (FALSE-POSITIVE); `MidiHandoffQueueTest` passes unchanged (test-2.log, EXIT=0).
- Determinism: no new test added.
- Fix at cause and complete: no fix needed; all `drainMidi` callers checked (table above).
- Collateral damage: none, no code changed.
- Contract showing FALSE-POSITIVE: `include/MidiHandoffQueue.h:653` (required `maxEvents`), `:672` (loop bound), callers listed above.
