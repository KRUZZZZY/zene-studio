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
   the byte parser's only conversion is `midiClockMessageOfByte()` (`src/core/MidiClockTracker.cpp:94-107`),
   total, with `default: return MidiClockMessage::None`.
2. **"even if it includes a `None` slot, `messageCount(None)` hides the increment" — real, and it is the
   defect fixed here.** `received()` incremented a counter before it looked at the message, and
   `messageCount(None)` answers 0 unconditionally (`src/core/MidiClockTracker.cpp:246-252` before the fix),
   so every `None` wrote a `quint32` that no reader in the tree can reach. The header's own vocabulary says
   `None` "is the empty monitor slot, not a MIDI message" (`include/MidiClock.h:77`).

`None` is reachable on the live path: `MidiClientRaw::parseData()` forwards **every** real-time byte
`>= 0xF8` through `midiClockMessageOfByte(c)` (`src/core/midi/MidiClient.cpp:173`), which maps `0xF9`
(tick), `0xFD` and `0xFE` (active sensing) to `None`; the system-common path does the same for a completed
`0xF3`/`0xF6`/`0xF7` (`src/core/midi/MidiClient.cpp:387`). `MidiAlsaSeq` guards the same call with
`!= MidiClockMessage::None` (`src/core/midi/MidiAlsaSeq.cpp:973-977`). So a follower counting an active-sensing
byte is a real, if invisible, behaviour today.

The RED run below is what makes this a fix rather than a reading: with the product code unchanged the new
test fails with `an unrecognized message was counted in slot 0`.

## Files and lines (pre-fix HEAD `34b5e30a2`)

- `src/core/MidiClockTracker.cpp:164-187` — `received()`: the index was taken and the counter incremented
  (`:167`) before the message was examined, and there was no bound on the index.
- `src/core/MidiClockTracker.cpp:239-243` — `messageCount()`: the array's only reader, same enum-derived
  index, `None` special-cased to 0, no bound.
- `src/core/MidiClock.cpp:640-643` — the sibling `MidiClock::emittedCount()` *does* bound its counter array
  (`if (index >= m_emittedCounts.size()) { return 0; }`). The tracker now matches it.
- `include/MidiClock.h:78-87` (enum), `:204` (the 7-slot array), `:176-181` (the `LMMS_TESTING` friend seam
  that lets `MidiClockSourceTest` read the counters).

## Fix

`src/core/MidiClockTracker.cpp`, two hunks, at the cause:

- `received()`: compute the index into a local, then `if (message == MidiClockMessage::None ||
  index >= m_messageCounts.size()) { return; }` **before** the counter write. `None` no longer writes a
  dead slot, and an index outside the enum can no longer run past the array.
- `messageCount()`: the same guard around the array read, so the only reader of that array is total like
  its sibling `MidiClock::emittedCount()`. `messageCount(None)` still answers 0, and every named message
  still reports its own slot.

Nothing else changed: no control command, no undo path, no header, no persistence, no allocation.

## Test matrix

| Path | Case | Where |
| --- | --- | --- |
| normal | each of the six named messages increments exactly its own slot and the public `messageCount` | new slot, first loop |
| failure (the finding) | `received(None, 0x7F, 2000)` changes no slot, `messageCount(None) == 0`, and takes neither payload | new slot, second half |
| caller contract | `midiClockMessageOfByte(0xF9)` and `(0xFE)` really are `None`, i.e. the parser does hand `None` over | new slot, first two assertions |
| exhaustion | no arithmetic added and the counter type is untouched; the sibling INT_MAX slot still passes in the family run | `stateCountersAboveInt32MaxAreNotNegative`, ctest `MidiClockSourceTest` |
| reconfiguration | `reset()` deliberately keeps the session counters (`src/core/MidiClockTracker.cpp:109-118`); the guard is independent of it, and the source-switch slots still pass | ctest `MidiClockSourceTest` |
| audio thread | `received()` runs on the MIDI reader thread, not the audio thread; the added code is two comparisons on locals, no allocation, lock, wait, log or signal; `noexcept` kept, no new atomic | diff |
| platforms | portable C++20 (`std::array::size()`, `std::size_t`), no new Qt or POSIX API | diff |

## Regression test

`tests/src/core/MidiClockSourceTest.cpp` — new slot
`unrecognizedClockMessageIsNotCounted()`, beside the INT_MAX slot that already uses the same seam. It
constructs a local `MidiClockTracker` (no singleton, no threads, no sleeps, no clock: timestamps are
injected), so it is deterministic. The failure half reads the counters through the `LMMS_TESTING` friend
seam because no public accessor can expose a `None` count — that is the defect.

## Commands run and exit codes

Log folder `new-p16-116.r1/logs`. "EXIT" is the unpiped status of the command as shown.

| Step | Command (from the worktree unless stated) | Log | EXIT |
| --- | --- | --- | --- |
| RED build | `CCACHE_TEMPDIR=$TMPDIR/ccache-p16-116 cmake --build build --target MidiClockSourceTest -j4` | `build-1-red.log` | 0 |
| **RED run** | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-1-red.log` | **1** |
| RED message | `FAIL!: ... 'tracker.m_messageCounts[i].load() == counts[i]' returned FALSE. (an unrecognized message was counted in slot 0)`, `Loc: [../../tests/src/core/MidiClockSourceTest.cpp(585)]` | `test-1-red.log` | |
| GREEN build | `cmake --build build --target MidiClockSourceTest -j4` (same `CCACHE_TEMPDIR`) | `build-2-green.log` | 0 |
| **GREEN run** | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-2-green.log` | **0** |
| step 4b, save the product hunks | `git diff -- src/core/MidiClockTracker.cpp > <logs>/fix.patch` | `fix.patch` (35 lines) | 0 |
| step 4b, reverse | `git apply -R <logs>/fix.patch` | — | 0 |
| step 4b build, unfixed | `cmake --build build --target MidiClockSourceTest -j4` | `build-3-4b-unfixed.log` | 0 |
| **step 4b RED** | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-3-4b-red.log` | **1** |
| step 4b, reapply | `git apply <logs>/fix.patch` | — | 0 |
| step 4b build, fixed | `cmake --build build --target MidiClockSourceTest -j4` | `build-4-4b-refixed.log` | 0 |
| **step 4b GREEN** | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-4-4b-green.log` | **0** |
| every includer rebuilt | `cmake --build build --target zene MidiClockTest MidiClockSourceTest MidiClockMenuTest -j4` | `build-5-zene-family.log` | 0 |
| family, first attempt | `cd build/tests && ctest -R MidiClock --output-on-failure` | `test-5-family.log` | 8 — only `MidiClockCaptureOutputTest (Not Run)`: `Could not find executable .../build/tests/MidiClockCaptureOutputTest` (that target was not built in this lane's tree) |
| build the missing binary | `cmake --build build --target MidiClockCaptureOutputTest -j4` | `build-6-captureoutput.log` | 0 |
| **family** | `cd build/tests && ctest -R MidiClock --output-on-failure` | `test-6-family.log` | **0**, `100% tests passed out of 6` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.txt` | **0** |
| final slot run (fixed tree) | `cd build/tests && ./MidiClockSourceTest unrecognizedClockMessageIsNotCounted` | `test-11-final-slot.log` | 0 |
| final family run (fixed tree) | `cd build/tests && ctest -R MidiClock --output-on-failure` | `test-12-final-family.log` | 0, `100% tests passed out of 6` |
| live consumer, fixed tree | `cd build/tests && ctest -R "^ControlClockCommands$" --output-on-failure` | `test-9-controlclock.log` | 8 — pre-existing, see Other findings |
| live consumer, product hunks reversed | `git apply -R <logs>/fix.patch` then `cmake --build build --target zene -j4` then the same ctest | `build-7-unfixed-zene.log`, `test-10-controlclock-unfixed.log` | build 0, ctest **8 with the same three checks** |
| restored | `git apply <logs>/fix.patch` then `cmake --build build --target zene MidiClockSourceTest -j4` | `build-8-refixed-zene.log` | 0 |

The gates table (`gates-1.txt`, unpiped EXIT 0):

```
feature-check kads-new-p16-116 (base 34b5e30a2, 2 changed files; logs in .../build/feature-check)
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

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `test-3-4b-red.log`, EXIT 1, `an unrecognized message was counted in slot 0`,
  `MidiClockSourceTest.cpp(585)`. Restored: `test-4-4b-green.log`, EXIT 0. The reversal patch is
  `fix.patch` = `git diff -- src/core/MidiClockTracker.cpp`; the test file is kept in both runs, because
  removing it would prove nothing. The same pair appears from the very first RED/GREEN run
  (`test-1-red.log` EXIT 1, `test-2-green.log` EXIT 0).
- **Deterministic: no wall-clock timing, sleeps or races.** The slot builds a local `MidiClockTracker` and
  injects its own timestamps (`1000`, `2000`); it starts no thread and reads no clock. The only "seam" is
  the existing `LMMS_TESTING` friend declaration on the tracker, which `MidiClockSourceTest` already uses
  for `stateCountersAboveInt32MaxAreNotNegative`.
- **At the cause and complete; every caller and sibling checked.** `received()` has one caller,
  `MidiClock::handleInputMessage` (`src/core/MidiClock.cpp:634`), fed by `MidiClient.cpp:173,387` and
  `MidiAlsaSeq.cpp:975`; none of them needs a change, and the guard leaves every named message untouched.
  The array's only reader, `messageCount()`, was guarded the same way, and the family's sibling
  `MidiClock::emittedCount()` already used that pattern. Both dispatch switches still handle `None`
  explicitly, which is now a defensive no-op rather than the only handling.
- **No collateral damage.** `stateJson()` reports the same six counters and never `None`, and nothing about
  the tracker is persisted, so saved projects load and render as before. The guard rejects only `None` and
  values outside the enum, which no legitimate caller can pass; every named message keeps incrementing and
  reporting. No limit was added to any caller's inputs; no control command, undo step or audio-thread path
  changed.
- **Verdict FIXED, not ALREADY-FIXED/FALSE-POSITIVE:** the out-of-bounds half of the finding is *not*
  reachable (7-slot array, 7-value enum, `include/MidiClock.h:78-87,204`), but the second half — a `None`
  counted into a slot `messageCount(None)` hides — was present at HEAD and is red in `test-3-4b-red.log`.
  This item is therefore answered as "not applicable": the defect fixed is the unreadable counter write and
  the unbounded index, not an out-of-bounds write on `None`.

## Other findings

- **`ControlClockCommands` is red on this branch before this change.**
  `ctest -R "^ControlClockCommands$"` exits 8 on the fixed tree (`test-9-controlclock.log`) **and** with the
  product hunks reversed and `zene` rebuilt (`test-10-controlclock-unfixed.log`), with the same three
  failed checks: `clock_sync with the master off is refused and names clock.master_set (error={})`,
  `the refused capture armed nothing`, `the capture is armed for its steps with the clock synced (busy: a
  take is already in hand)`. The checks live in `tests/control_clock_capture_checks.py:34-40` and concern
  `session.record_slot` / `clock.master_set`, not this tracker. Not fixed here.
- The first `ctest -R MidiClock` run reported `MidiClockCaptureOutputTest (Not Run)` only because that
  binary had not been built in this lane's tree (`test-5-family.log`); after building the target the family
  is 6/6 (`test-6-family.log`).
- Every build in this lane ran with `CCACHE_TEMPDIR=$TMPDIR/ccache-p16-116`, because ccache's default temp
  dir under `/run/user/1000` is not writable from here. No repository file changed for this.
