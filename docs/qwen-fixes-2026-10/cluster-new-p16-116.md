FIXED

# Cluster new-p16-116 — an unrecognized clock message is counted in a slot no reader can see

**Verdict: FIXED** (Luna patrol finding "BUG 2", `src/core/MidiClockTracker.cpp:167`, confidence medium,
tier `new:needs_context`).

## What was real, and what was not

The finding has two sentences, and only the second one is a defect:

1. **"`received()` may index past the counter array" — not real as stated.** The array is
   `std::array<std::atomic<quint32>, 7> m_messageCounts{}` (`include/MidiClock.h:204`) and the enum has
   exactly seven enumerators, `None = 0 … TimeCode = 6` (`include/MidiClock.h:78-87`). `None` therefore
   indexes slot 0, **inside** the array. No caller in the tree can produce a value outside the enum either:
   the only conversion from a byte is `midiClockMessageOfByte()` (`src/core/MidiClockTracker.cpp:94-107`),
   total, with `default: return MidiClockMessage::None`.
2. **"even if it includes a `None` slot, `messageCount(None)` hides the increment" — real, and it is the
   defect fixed here.** `received()` incremented a counter before it looked at the message, and
   `messageCount()` answered 0 for `None` unconditionally, so every `None` wrote a `quint32` no reader in
   the tree can reach. The header's own vocabulary says `None` "is the empty monitor slot, not a MIDI
   message" (`include/MidiClock.h:77`), and the sibling `MidiClock::emittedCount()` already bounded its own
   counter array (`src/core/MidiClock.cpp:640-643`) while the tracker did not.

`None` is reachable on the live path: `MidiClientRaw::parseData()` forwards **every** real-time byte
`>= 0xF8` through `midiClockMessageOfByte(c)` (`src/core/midi/MidiClient.cpp:173`), which maps `0xF9`
(tick), `0xFD` and `0xFE` (active sensing) to `None`; the system-common path does the same for a completed
`0xF3`/`0xF6`/`0xF7` (`src/core/midi/MidiClient.cpp:387`). `MidiAlsaSeq` guards the same call with
`!= MidiClockMessage::None` (`src/core/midi/MidiAlsaSeq.cpp:973-977`). A follower counting an
active-sensing byte is therefore real behaviour today, just invisible.

The RED run is what makes this a fix rather than a reading: with the product code unchanged the new test
fails with `an unrecognized message was counted in slot 0`.

## Files and lines (pre-fix HEAD `34b5e30a24`)

- `src/core/MidiClockTracker.cpp:164-187` — `received()`: the index was taken and the counter incremented
  (`:167`) before the message was examined, with no bound on the index.
- `src/core/MidiClockTracker.cpp:239-243` — `messageCount()`: the array's only reader, same enum-derived
  index, `None` special-cased to 0, no bound.
- `src/core/MidiClock.cpp:640-643` — sibling `MidiClock::emittedCount()` already guards its array.
- `include/MidiClock.h:78-87` (enum), `:204` (the 7-slot array), `:176-181` (the `LMMS_TESTING` friend seam).

## Fix

`src/core/MidiClockTracker.cpp` only:

- A file-local `counterSlot(message, slotCount)` returns the counter slot of a message, or `slotCount` when
  it has none — `None` (the empty monitor slot) and any value outside the enum, which would index past the
  array. Both sides of the counter go through it, so they cannot disagree.
- `received()`: `if (index == slotCount) { return; }` **before** the counter write.
- `messageCount()`: the same rule around the array read, so the only reader is total like
  `MidiClock::emittedCount()`.

The first shape put the two conditions inline in `received()`, which took it to CCN 11 and the complexity
ratchet flagged it (`build/feature-check/complexity.log`, quoted in `gates-1` discussion below); the helper
keeps `received()` at CCN 10 (measured: `gate-complexity-3-lizard.txt`). No control command, undo path,
header, persistence or audio-thread code changed.

## Test matrix

| Path | Case | Where |
| --- | --- | --- |
| normal | each of the six named messages increments exactly its own slot and the public `messageCount` | new slot, first loop |
| failure (the finding) | `received(None, 0x7F, 2000)` changes no slot, `messageCount(None) == 0`, and takes neither payload | new slot, second half |
| caller contract | `midiClockMessageOfByte(0xF9)` / `(0xFE)` really are `None`, so the parser does hand `None` over | new slot, first two assertions |
| exhaustion | no arithmetic added, counter type untouched; the sibling INT_MAX slot still passes in the family run | `stateCountersAboveInt32MaxAreNotNegative` |
| reconfiguration | `reset()` deliberately keeps the session counters (`src/core/MidiClockTracker.cpp:109-118`); the guard is independent of it, and the source-switch slots still pass | ctest `MidiClockSourceTest` |
| audio thread | `received()` runs on the MIDI reader thread, not the audio thread; the added code is two local comparisons, no allocation, lock, wait, log or signal; `noexcept` kept, no new atomic | diff |
| platforms | portable C++20 (`std::array::size()`, `std::size_t`, `noexcept`), no new Qt or POSIX API | diff |

## Regression test

`tests/src/core/MidiClockSourceTest.cpp` — new slot `unrecognizedClockMessageIsNotCounted()`, beside the
INT_MAX slot that already uses the same seam. It builds a local `MidiClockTracker` (no singleton, no
threads, no sleeps, no clock: timestamps are injected), so it is deterministic. The failure half reads the
counters through the existing `LMMS_TESTING` friend seam because no public accessor can expose a `None`
count — that is the defect.

## Commands run and exit codes

Log folder `new-p16-116.r1/logs`. "EXIT" is the unpiped status. Builds ran with
`CCACHE_TEMPDIR=$TMPDIR/ccache-p16-116` (ccache's default temp dir under `/run/user/1000` is not writable
from this lane).

| Step | Command (from the worktree unless stated) | Log | EXIT |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target MidiClockSourceTest -j4` | `build-1-red.log` | 0 |
| **RED run (first)** | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-1-red.log` | **1** |
| RED message | `FAIL!: ... 'tracker.m_messageCounts[i].load() == counts[i]' returned FALSE. (an unrecognized message was counted in slot 0)`, `Loc: ...MidiClockSourceTest.cpp(585)` | `test-1-red.log` | |
| GREEN build | `cmake --build build --target MidiClockSourceTest -j4` | `build-2-green.log` | 0 |
| GREEN run | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-2-green.log` | **0** |
| step 4b (first shape), save | `git diff -- src/core/MidiClockTracker.cpp > <logs>/fix.patch` (this file was later overwritten by the final diff; only the final one is cited as evidence) | `fix.patch` (first shape) | 0 |
| step 4b (first shape), reverse | `git apply -R <logs>/fix.patch` | — | 0 |
| step 4b (first shape) build | `cmake --build build --target MidiClockSourceTest -j4` | `build-3-4b-unfixed.log` | 0 |
| step 4b (first shape) RED | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-3-4b-red.log` | **1** |
| step 4b (first shape) reapply / build / run | `git apply <logs>/fix.patch`; `cmake --build ... -j4`; the slot | `build-4-4b-refixed.log`, `test-4-4b-green.log` | 0 / 0 / **0** |
| complexity gate, first shape | `python3 .../feature_check.py <worktree>` (complexity log in `build/feature-check/`) | `gates-1.txt` | 0 in that run, but the submit check re-ran it and reported `NEW: new function over target: lmms::MidiClockTracker::received (CCN 11)` — hence the helper |
| build after the restructure | `cmake --build build --target zene MidiClockSourceTest -j4` | `build-10-ccn-refactor.log` | 0 |
| CCN measured, final | `lizard -C 8 src/core/MidiClockTracker.cpp` → `received … CCN 10` | `gate-complexity-3-lizard.txt` | 1 (lizard's own threshold is 8; the gate's target is 10) |
| slot after restructure | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-13-ccn-green.log` | 0 |
| family after restructure | `cd build/tests && ctest -R MidiClock --output-on-failure` | `test-14-ccn-family.log` | **0**, `100% tests passed out of 6` |
| **gates, final** | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-3-final.txt` | **0** |
| step 4b (final), save | `git diff 34b5e30a24 -- src/core/MidiClockTracker.cpp > <logs>/fix.patch` (54 lines; the base-to-tree product diff, because an intermediate commit already held the first shape) | `fix.patch` | 0 |
| step 4b (final), reverse | `git apply -R <logs>/fix.patch` (tree then byte-identical to the base for that file: `git diff --stat 34b5e30a24 -- src/core/MidiClockTracker.cpp` printed nothing) | — | 0 |
| step 4b (final) build | `cmake --build build --target MidiClockSourceTest -j4` | `build-11-4b-unfixed.log` | 0 |
| **step 4b (final) RED** | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-15-4b-red.log` | **1** |
| step 4b (final), reapply / build | `git apply <logs>/fix.patch`; `cmake --build build --target zene MidiClockSourceTest -j4` | `build-12-4b-refixed.log` | 0 / 0 |
| **step 4b (final) GREEN** | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-16-4b-green.log` | **0** |
| family, first attempt | `cd build/tests && ctest -R MidiClock --output-on-failure` | `test-5-family.log` | 8 — only `MidiClockCaptureOutputTest (Not Run)`: `Could not find executable .../build/tests/MidiClockCaptureOutputTest` (target not built in this lane's tree) |
| build the missing binary | `cmake --build build --target MidiClockCaptureOutputTest -j4` | `build-6-captureoutput.log` | 0 |
| family | `cd build/tests && ctest -R MidiClock --output-on-failure` | `test-6-family.log` | **0**, `100% tests passed out of 6` |
| every includer rebuilt | `cmake --build build --target zene MidiClockTest MidiClockSourceTest MidiClockMenuTest -j4` | `build-5-zene-family.log` | 0 |
| live consumer | `cd build/tests && ctest -R "^ControlClockCommands$" --output-on-failure` | `test-17-controlclock-final.log` | 8 — pre-existing, see Other findings |
| same test, product hunks reversed | `git apply -R <logs>/fix.patch`; `cmake --build build --target zene -j4`; the same ctest | `build-7-unfixed-zene.log`, `test-10-controlclock-unfixed.log` | 0 / **8 with the same three checks** |

The gates table (`gates-3-final.txt`, unpiped EXIT 0):

```
feature-check kads-new-p16-116 (base 34b5e30a2, 4 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Final pair:
  `test-15-4b-red.log` EXIT **1** (`an unrecognized message was counted in slot 0`,
  `MidiClockSourceTest.cpp(585)`), `test-16-4b-green.log` EXIT **0**. The reverted tree was verified to be
  byte-identical to the base for the product file (`git diff --stat 34b5e30a24` printed nothing). The test
  file stays in both runs; removing it would prove nothing. The same pair was seen earlier on the first
  shape: `test-3-4b-red.log` EXIT 1, `test-4-4b-green.log` EXIT 0.
- **Deterministic: no wall-clock timing, sleeps or races.** The slot builds a local `MidiClockTracker` and
  injects its timestamps (`1000` for the named messages, `2000` for `None`); it starts no thread and reads
  no clock. The only seam is
  the existing `LMMS_TESTING` friend declaration on the tracker, already used by
  `stateCountersAboveInt32MaxAreNotNegative`.
- **At the cause and complete; every caller and sibling checked.** `received()` has one caller,
  `MidiClock::handleInputMessage` (`src/core/MidiClock.cpp:634`), fed by `MidiClient.cpp:173,387` and
  `MidiAlsaSeq.cpp:975`; none needs a change, and every named message is counted exactly as before. The
  array's only reader, `messageCount()`, now uses the same `counterSlot()` rule, and the sibling
  `MidiClock::emittedCount()` already bounded its own array the same way. Both dispatch switches still name
  `None` explicitly, which is now a defensive no-op rather than the only handling.
- **No collateral damage.** `stateJson()` reports the same six counters and never `None`, nothing about the
  tracker is persisted, so saved projects load and render as before. The guard refuses only `None` and
  values outside the enum, which no legitimate caller can pass; the six named messages keep incrementing
  and reporting. No control command, undo step, persistence format or audio-thread path changed.
- **Verdict FIXED, not ALREADY-FIXED/FALSE-POSITIVE:** the out-of-bounds half of the finding is *not*
  reachable (7-slot array, 7-value enum, `include/MidiClock.h:78-87,204`), but the second half — a `None`
  counted into a slot `messageCount(None)` hides — was present at the base and is red in
  `test-15-4b-red.log`. This item is therefore answered as not applicable: the fixed defect is the
  unreadable counter write and the unbounded index, not an out-of-bounds write on `None`.

## Other findings

- **`ControlClockCommands` is red on this branch before this change.**
  `ctest -R "^ControlClockCommands$"` exits 8 on the final tree (`test-17-controlclock-final.log`) **and**
  with the product hunks reversed and `zene` rebuilt (`test-10-controlclock-unfixed.log`), with the same
  three failed checks: `clock_sync with the master off is refused and names clock.master_set (error={})`,
  `the refused capture armed nothing`, `the capture is armed for its steps with the clock synced (busy: a
  take is already in hand)`. Those checks live in `tests/control_clock_capture_checks.py:34-40` and concern
  `session.record_slot` / `clock.master_set`, not this tracker. Not fixed here.
- The first `ctest -R MidiClock` run reported `MidiClockCaptureOutputTest (Not Run)` only because that
  binary had not been built in this lane's tree (`test-5-family.log`); after building the target the family
  is 6/6 (`test-6-family.log`).
- The first fix shape (`if (message == None || index >= size)`) failed the complexity ratchet at CCN 11
  (`build/feature-check/complexity.log` after the submit check; the earlier `gates-1.txt` run reported no
  new item, which the submit check's fresh run contradicted). The `counterSlot()` helper is the shape that
  passes, at CCN 10 (`gate-complexity-3-lizard.txt`). A first compile of the helper failed with exit 2
  (`build-9-ccn-refactor.log`) because `slots` is Qt's `slots` macro; the parameter is `slotCount`.
