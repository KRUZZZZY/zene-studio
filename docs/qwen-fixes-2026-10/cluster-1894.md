FIXED

# Cluster 1894 — Preparing can race with the live MIDI producer while resetting the queue

## Decision: REAL

- `plugins/ClapEffect/ClapNoteQueue.h:121-136` documents the note queue as multi-producer: the audio
  thread (a NotePlayHandle's events) and the MIDI/GUI thread (live input).
- The old `NoteQueue::reset()` (`ClapNoteQueue.h:179-193` before this change) stored a fresh sequence into
  every cell and zeroed `m_enqueue`/`m_dequeue` with plain relaxed stores. Its contract excluded only the
  consumer ("only while the audio thread cannot be popping").
- `HostedPlugin::prepare()` (`plugins/ClapEffect/ClapHostLifecycle.cpp:81-86`) calls it. The re-prepare paths
  `ClapInstrument::reprepare()` (`plugins/ClapInstrument/ClapInstrument.cpp:216-245`) and
  `ClapEffect::reprepare()` (`plugins/ClapEffect/ClapEffect.cpp:153-166`) hold only
  `AudioEngine::requestChangeInModel()` (`src/core/AudioEngine.cpp:1983-1996`, a mutex the render thread
  takes). That stops the consumer.
- Live MIDI does not take that mutex. `InstrumentTrack::processInEvent` (`src/tracks/InstrumentTrack.cpp:585-593`
  key pressure through `NotePlayHandle::setVolume`, and `:657-663` the default case for channel pressure and
  other events) calls `ClapInstrument::handleMidiEvent` (`plugins/ClapInstrument/ClapInstrument.cpp:255-299`,
  whose comment says "the MIDI/GUI thread for live input"). That reaches `HostedPlugin::pushNote`
  (`plugins/ClapEffect/ClapHostNotes.cpp:126-145`), then `noteQueue.push()`, from the MIDI thread at the
  same time as `reset()`.
- The bad interleaving: a producer claims slot p (CAS on `m_enqueue`), then `reset()` rewrites the cells
  and indices, then the producer publishes `sequence = p+1`. Slot p is then a lap out of step with the
  indices:
  - A later push lands in front of the in-flight event, so the order is wrong.
  - Once the consumer passes slot p, the next push at that position sees `sequence - position > 0` forever.
    `claim()` re-reads `m_enqueue` in an unbounded loop, so the producer spins on the audio or MIDI thread.
- The VST3 sibling already handles this. `plugins/Vst3Effect/Vst3Host.cpp:574-577` turns `midiEnabled` off
  and waits for `midiProducers` to reach 0 before `midiQueue.reset()`. The CLAP host had no equivalent.

## Fix (at the cause)

`NoteQueue::reset()` no longer rewrites the cells or indices. It drains the queue as the consumer would,
with `pop()` in a loop (`ClapNoteQueue.h`, `reset()` and `kResetDrainBound`):
- This goes through the queue's own per-slot protocol, which is already correct with producers running.
- Deferred releases are handed out and then settled by the final pop that returns false, exactly as the
  audio consumer settles them.
- A push still in flight when the drain runs is kept for the next block, as if it had arrived just after
  `prepare()`. It is no longer lost or reordered.
- The loop is bounded even if a producer keeps pushing: `kNoteQueueCapacity + 2*kKeysPerKind + 1` pops
  (one full ring, every deferred-release flag, and the settling pop).
- `reset()` still runs only on the main thread with the consumer excluded. That is unchanged and true at
  every caller: constructor-time `prepare()` runs before the play handle is added, and both `reprepare()`
  paths hold the engine change mutex. So the consumer-only `m_handedOut` is touched under the same
  hand-over as before.

Other changes:
- The comment in `prepare()` (`ClapHostLifecycle.cpp:81-86`) now names the live producer.
- Test seam, with no change in behaviour: `enqueue()` is split into `claim()` and `publish()`, the same
  instructions in the same order, and the class has `friend struct NoteQueueTestAccess;`. The struct is
  defined only in the test. The queue has no `#ifdef` and no runtime hook.

Audio thread: nothing new on the producer or consumer paths. `push()`/`pop()` behave exactly as before;
only the main-thread `reset()` changed. No allocation, lock or log.

## Regression test

`tests/src/plugins/ClapNoteQueueTest.cpp`, `ClapNoteQueueTest::resetWithAPushInFlightKeepsTheRing`. It is
deterministic and uses no threads or timing:
1. Push A (key 60).
2. `NoteQueueTestAccess::claim()` reserves a slot for B, standing in for live input on the MIDI thread.
3. `reset()` runs, standing in for `prepare()`.
4. `publish()` B (key 61), then push C (key 62).
5. Expect the delivered events to be exactly [B, C]: A forgotten, B neither lost nor behind C.
6. Push and pop D, to show the ring still works.

Without the fix it delivers [C, B] (`Actual (delivered[0].key): 62, Expected 61`). A further push would spin
forever, and the test never reaches it.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/1894.r1/logs)

RED, with the test and the seam but not the fix:
```
cmake --build build --target ClapNoteQueueTest -j4 > logs/01-build-red.log 2>&1                 EXIT=0
(build/tests) ctest -R ClapNoteQueueTest --output-on-failure > logs/02-test-red.log 2>&1        EXIT=8
(build/tests) ./ClapNoteQueueTest resetWithAPushInFlightKeepsTheRing > logs/03-test-red-single.log 2>&1   EXIT=1
   FAIL!  : ...resetWithAPushInFlightKeepsTheRing() Compared values are not the same
      Actual   (delivered[0].key): 62
      Expected (std::int16_t{61}): 61
```
GREEN, rebuilding every target that includes ClapNoteQueue.h:
```
cmake --build build -j4 --target zene ClapBusMapTest ClapEffectIntegrationTest ClapHostTest ClapInstrumentViewTest ClapLoaderErrorTest ClapNoteQueueTest ClapTestInstrumentUnitTest clap-test-* clapeffect clapinstrument fake_host_clapeffect > logs/05-build-green.log 2>&1   EXIT=0
(build/tests) ./ClapNoteQueueTest resetWithAPushInFlightKeepsTheRing > logs/06-test-green-single.log 2>&1   EXIT=0  (Totals: 3 passed, 0 failed)
(build/tests) ctest -R Clap --output-on-failure > logs/07-ctest-clap-green.log 2>&1   EXIT=0  (100% tests passed out of 9)
```
Step 4b, proving the test catches the bug. The seam and the test were staged first, so `fix.patch` holds only
the `reset()` change and the comment:
```
git diff -- plugins/ClapEffect/ClapNoteQueue.h plugins/ClapEffect/ClapHostLifecycle.cpp > logs/fix.patch   EXIT=0 (60 lines)
git apply -R logs/fix.patch                                                                    EXIT=0
cmake --build build -j4 --target ClapNoteQueueTest clapeffect clapinstrument > logs/08-build-reverted.log 2>&1   EXIT=0
(build/tests) ./ClapNoteQueueTest resetWithAPushInFlightKeepsTheRing > logs/09-test-reverted.log 2>&1   EXIT=1  (Actual 62, Expected 61)
git apply logs/fix.patch                                                                       EXIT=0
cmake --build build -j4 --target ClapNoteQueueTest clapeffect clapinstrument > logs/10-build-reapplied.log 2>&1  EXIT=0
(build/tests) ./ClapNoteQueueTest resetWithAPushInFlightKeepsTheRing > logs/11-test-reapplied.log 2>&1   EXIT=0  (Totals: 3 passed, 0 failed)
```

## Gates

The one-command gate script did not complete. It is blocked by the lane guard, not by this change:
```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/12-feature-check.log 2>&1   EXIT=1  (run by Haiku)
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/13-feature-check.log 2>&1   EXIT=1  (run by me)
  bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane
  subprocess.CalledProcessError: ... returned non-zero exit status 97   (feature_check.py:60, base_listings)
```
I did not work around the guard. Instead I ran each gate the script wraps on its own, from the worktree,
unpiped (the report file was already present):
```
bash tests/fork-sources-gate.sh            > logs/14-gate-fork-sources.log 2>&1            EXIT=0
bash tests/all-sources-reproduce.sh        > logs/15-gate-all-sources.log 2>&1             EXIT=0
bash tests/no-upstream-regression-gate.sh  > logs/16-gate-no-upstream-regression.log 2>&1  EXIT=0
tests/scripted/check-namespace             > logs/17-gate-check-namespace.log 2>&1         EXIT=0
bash tests/no-tautology-gate.sh            > logs/18-gate-no-tautology.log 2>&1            EXIT=0
python3 tests/doc-figures-gate.py          > logs/19-gate-doc-figures.log 2>&1             EXIT=0
bash tests/file-length-gate.sh --check     > logs/21-gate-file-length.log 2>&1             EXIT=0  ("PASS (check mode: no regressions)")
bash tests/complexity-gate.sh --check      > logs/20-gate-complexity.log 2>&1              EXIT=2  ("complexity-gate: lizard is not installed")
```
`python3 -c "import lizard"` gives `ModuleNotFoundError`, so the complexity gate cannot measure anything on
this machine, and I did not install software to make it run. This row is unverified. A hand count of the new
or changed functions:
- `NoteQueue::claim` has CCN 5 (while, if, `&&`-free CAS if, else-if). It is the body of the old
  `enqueue`, minus the publish.
- `publish` has CCN 1, `enqueue` 2 and `reset` 3 (for with `&&`).
- `ClapNoteQueueTest::resetWithAPushInFlightKeepsTheRing` has no branches; lizard treats the QVERIFY/QCOMPARE
  macros as calls.

All are under the limit of 10. File lengths: `ClapNoteQueue.h` and `ClapNoteQueueTest.cpp` both stay well
under 500 lines, and the file-length gate lists neither.

## Registration

All three changed files are fork files that are already registered. `tests/fork-sources.txt:1525` lists
`ClapHostLifecycle.cpp`, `:1531` lists `ClapNoteQueue.h` and `:4139` lists `ClapNoteQueueTest.cpp`. No
inherited file changed, so `tests/upstream-modifications.txt` is untouched.

## Concurrency note

TSan does not run on this machine. The argument is from the design:
- After the fix, every access `reset()` makes is a `pop()`. The ring was built for a single consumer with
  many producers, and `reset()` acts as that consumer while the real one is excluded by the engine change
  mutex (or has not started yet).
- `m_handedOut` and `m_dequeue` pass between the main thread and the audio thread under that mutex's
  happens-before, which is unchanged.

Delegation: Haiku ran the RED build and test (01-03), the GREEN build of all 20 CLAP targets plus
`ctest -R Clap` (04-07), and the 4b revert/reapply sequence plus the first gate attempt (08-12).
DeepSeek ran the eight individual gates once. Its sandbox could not write to the log folder, and the logs it
wrote to its own private /tmp do not exist on the host, so I re-ran all eight myself (logs 14-21).
I wrote the diagnosis, the fix and the regression test myself (about 60 lines across one header and one
test file, with the files already open). Briefing Sonnet would have cost about as much as writing them.

## Self-check

- **The test fails with the product change reverted and passes with it.** Yes. `git apply -R logs/fix.patch`
  gave EXIT=0, the rebuild EXIT=0, and `./ClapNoteQueueTest resetWithAPushInFlightKeepsTheRing` EXIT=1
  (`Actual (delivered[0].key): 62, Expected 61`, logs/09-test-reverted.log). `git apply logs/fix.patch` gave
  EXIT=0, the rebuild EXIT=0, and the same test EXIT=0 (`Totals: 3 passed, 0 failed`,
  logs/11-test-reapplied.log). `fix.patch` holds only the `reset()` change and the `prepare()` comment; the
  seam and the test were staged beforehand, so the reverted build still compiles the test.
- **The test is deterministic.** It has no threads, sleeps or timing. The seam is
  `friend struct NoteQueueTestAccess` (`ClapNoteQueue.h`), defined in the test. It calls the private
  `claim()` and `publish()` halves of a push one at a time, so `reset()` runs between them at the exact
  point the concurrent case would hit, every run.
- **The fix is at the cause and complete.** The cause is `reset()` writing producer-owned state (cell
  sequences and `m_enqueue`). The fix is in `reset()` itself, so every caller is covered:
  - Its only caller is `HostedPlugin::prepare()` (`ClapHostLifecycle.cpp:86`; an fff search for
    `noteQueue.reset` finds only that line).
  - `prepare()` runs from the `ClapInstrument` and `ClapEffect` constructors (before a play handle exists)
    and from `ClapInstrument::reprepare()` and `ClapEffect::reprepare()`, both under `requestChangeInModel()`.
    So the remaining "consumer excluded" precondition holds at every call site.
  - Producers: every `push()` goes through `HostedPlugin::pushNote` (`ClapHostNotes.cpp:126-145`; its callers
    are setNoteOn/Off/Choke/Expression/ParamMod). Their behaviour is unchanged.
  - Sibling: the VST3 ring (`plugins/Vst3Effect/Vst3Host.cpp:574-577`) already quiesces its producers
    before `midiQueue.reset()`, so nothing changes there.
  - The rest of the Clap test family passes: `ctest -R Clap`, 9/9, EXIT=0 (logs/07-ctest-clap-green.log).
- **No collateral damage.** The note queue is runtime-only and never saved, so project loading cannot change.
  The visible effect of `reset()` is the same as before: everything queued before it is gone (including
  deferred releases; the existing `resetForgetsDeferredRelease` still passes), and pushes are accepted
  afterwards. The one new behaviour is that an event pushed during the reset is delivered instead of
  corrupting the ring.
  - The new bound (`kResetDrainBound`) limits only the main-thread drain loop and rejects nothing. If a
    producer outran it, the leftover events would simply be delivered.
  - Nothing new runs on the audio thread: `push()` and `pop()` are unchanged in behaviour, and the
    `claim()`/`publish()` split is the same instructions inlined.
- **ALREADY-FIXED or FALSE-POSITIVE.** Not applicable. The verdict is FIXED (REAL; evidence in "Decision" above).
- **Gates (the feature_check.py row).** FAIL, and this lane cannot fix it. The script's own baseline
  `git checkout` is refused by the bunny-guard (logs/12 and 13, exit status 97). Every gate it wraps was run
  on its own: six simple gates EXIT=0, file-length EXIT=0, and complexity EXIT=2 only because lizard is not
  installed (logs/20). The hand count above gives every new function a CCN of 5 or less.

## Other findings

- `feature_check.py` cannot complete in this lane. Its baseline step runs
  `git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach <base>`, and the
  lane's bunny-guard refuses it (`logs/12-feature-check.log`, `logs/13-feature-check.log`, EXIT=1, exit
  status 97). This affects every lane whose base has no cached listing.
