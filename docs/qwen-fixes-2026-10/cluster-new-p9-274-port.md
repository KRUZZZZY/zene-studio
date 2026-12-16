FIXED

# Cluster new-p9-274-port: Long MIDI delta times overwrite the variable-length buffer

## Verdict: REAL (ported fix)

The accepted fix for cluster new-p9-274 (`34cdd05a27`, "fix(midi-export): long MIDI
deltas and positions are refused, not written wrapped") was re-applied by hand to this
newer line, together with the `writeVarLength` / whole-track hardening from the sibling
`bab5efa906`. The defect is present on this branch before the change:

- `plugins/MidiExport/MidiFile.hpp:72-101` (`writeVarLength`, pre-fix) used `groups[5]`
  and had no limit check, so any `uint32_t` past `0x0FFFFFFF` was written as a five-byte
  variable-length quantity. An SMF delta time is at most four bytes; readers that obey
  the format stop after four and read the fifth as a status byte.
- `plugins/MidiExport/MidiFile.hpp:338-360` (pre-fix) `writeEventsToBuffer` accumulated
  deltas in `uint32_t` with no absolute-tick or gap check at all.
- `plugins/MidiExport/MidiExport.cpp:341` (pre-fix conductor) and `:357-360` (pre-fix
  notes) scaled LMMS ticks by ten in `uint32_t`, so a note at LMMS tick 429,496,730
  wrapped to file tick 4 before the encoder could see it, and export succeeded.

The intended contract is the one the other SMF writers already keep: `SmfInterchange`
refuses a delta above `SmfMaxDeltaTicks` (`0x0FFFFFFF`) and a position past
`SmfMaxFileTicks` (`0xFFFFFFFF`), and the clip-library writer refuses a VLQ past
`0x0FFFFFFF`. The MIDI export plugin was the remaining writer with neither rule.

## Fix (at the cause)

- `plugins/MidiExport/MidiFile.hpp:44-55`: `SmfMaxDeltaTicks = 0x0FFFFFFF` and
  `SmfMaxFileTicks = 0xFFFFFFFF`, beside `SmfMaxChunkBody`.
- `plugins/MidiExport/MidiFile.hpp:72-101`: `writeVarLength` refuses `val > SmfMaxDeltaTicks`
  before appending any byte (returns 0, output untouched); scratch array is `groups[4]`.
- `plugins/MidiExport/MidiFile.hpp:144-146`: `Event::time` is `uint64_t`; the `add*`
  tick parameters are `uint64_t` (`:282-330`). Event encoding narrows each already-checked
  delta in `Event::writeToBuffer` (`:161-228`).
- `plugins/MidiExport/MidiFile.hpp:332-360`: `writeEventsToBuffer` returns `bool`, walks
  in 64 bits, and validates the whole sorted track before appending any byte: absolute
  tick past `SmfMaxFileTicks`, gap past `SmfMaxDeltaTicks`, and track-name length past
  `SmfMaxDeltaTicks` all refuse the whole track with the output untouched.
  `writeToBuffer` (`:362-385`) propagates the refusal, which the existing `writeChunk`
  path turns into `Incomplete` and removes the temporary file.
- `plugins/MidiExport/MidiExport.cpp:337-344` and `:349-362`: conductor and note ticks
  are scaled in 64 bits so the true position reaches the encoder check instead of
  wrapping through `uint32_t`.

Every position and gap inside the format domain is written byte-identically to before.
The MIDI writer is not on the audio thread (export is command/export-path file I/O); no
allocation, lock, wait or log was added to a realtime path. No control command or undo
step changed.

## Regression test

New executable `tests/src/core/MidiExportRangeTest.cpp` (own target because
`MidiExportTest.cpp` is near the 500-code-line gate; registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, and `tests/all-sources.txt`). Six deterministic cases:

| Path | Case | Test |
| --- | --- | --- |
| failure: VLQ unit | `0x10000000` refused before any byte; `0x0FFFFFFF` is four bytes | `aVlqPastFourBytesIsRefusedBeforeAnyByteIsAppended` |
| failure: gap | delta one tick past `0x0FFFFFFF` refuses whole track; widest legal gap written in 4 bytes | `aGapTheFormatCannotCarryIsRefusedNotWrittenAsFiveBytes` |
| position boundary | 16 legal widest gaps write; 17th gap past `0xFFFFFFFF` refuses | `aPositionPastTheFileTickDomainIsRefused` |
| negative tick | negative scaled position refused for note and program events | `aNegativeTickIsRefusedNotWritten` |
| product, notes | note at LMMS tick 429,496,730 refused, no target file, temp path gone | `aLongNotePositionIsRefusedNotWrapped` |
| product, conductor | tempo-map event at tick 429,496,730 refused the same way | `aTempoEventPastTheFileTickDomainIsRefused` |

Normal paths, existing byte-exact cases and the zero-duration / zero-tempo /
time-signature guards are covered by `MidiExportTest` and `MidiExportTimeSignatureTest`
(both pass). Exhaustion of the track body limit is the existing
`aTrackBodyBeyondTheChunkLengthIsRefused` case. No timing, sleep, race or skip was added.

## Commands and EXIT codes (this session)

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-274-port.r3/logs/`.
Builds run from the worktree root; `ctest` from `build/tests`.

| Step | Command (log) | EXIT |
| --- | --- | ---: |
| Build new test pre-fix (stale Makefile, target not yet generated) | `cmake --build build --target MidiExportRangeTest -j4 > build-1-red.log` | 2 |
| Configure attempt | `cmake -S . -B build > configure-1.log` | 97 (bunny-guard refuses configuring; tree already configured) |
| Regenerate build system | `cmake --build build --target cmake_check_build_system -j4 > configure-2.log` | 0 |
| Build new test pre-fix (test compile issues) | `cmake --build build --target MidiExportRangeTest -j4 > build-2-red.log` | 2 (`-Werror=overflow` / `-Werror=unused-function` in the new test; fixed in the test) |
| RED build after test fix | `cmake --build build --target MidiExportRangeTest -j4 > build-3-red.log` | 0 |
| **RED test (unmodified product)** | `ctest -R '^MidiExportRangeTest$' --output-on-failure > test-1-red.log` | **8** — 2 passed, 6 failed; all six cases fail on the reported defect (`writeVarLength` returned 5; tracks written as five-byte deltas/wrapped ticks; both long-position exports succeeded) |
| GREEN build | `cmake --build build --target zene midiexport MidiExportRangeTest MidiExportTest MidiExportTimeSignatureTest -j4 > build-4-green.log` | 0 |
| **GREEN test** | `ctest -R '^(MidiExportRangeTest\|MidiExportTest\|MidiExportTimeSignatureTest)$' --output-on-failure > test-2-green.log` | **0** — 3/3 passed |
| 4b: save product diff and reverse-apply | `git diff -- plugins/MidiExport/MidiFile.hpp plugins/MidiExport/MidiExport.cpp > .../fix.patch && git apply -R .../fix.patch` | 0 |
| 4b: rebuild reverted product | `cmake --build build --target midiexport MidiExportRangeTest -j4 > build-5-reverted.log` | 0 |
| 4b: **test must fail** | `ctest -R '^MidiExportRangeTest$' --output-on-failure > test-3-reverted-red.log` | **8** — same 6 failures, 2 passed |
| 4b: restore product fix | `git apply .../fix.patch` | 0 |
| 4b: rebuild restored product | `cmake --build build --target zene midiexport MidiExportRangeTest MidiExportTest MidiExportTimeSignatureTest -j4 > build-6-restored.log` | 0 |
| 4b: **test must pass** | `ctest -R '^(MidiExportRangeTest\|MidiExportTest\|MidiExportTimeSignatureTest)$' --output-on-failure > test-4-restored-green.log` | **0** — 3/3 passed |
| Sibling family first run (binary not yet built in this tree) | `ctest -R '^(SmfInterchangeTest\|SmfInterchangeRoundTripTest)$' --output-on-failure > test-5-family.log` | 8 — Not Run, executables absent |
| Build sibling family | `cmake --build build --target SmfInterchangeTest SmfInterchangeRoundTripTest -j4 > build-7-smf-family.log` | 0 |
| Sibling family test | `ctest -R '^(SmfInterchangeTest\|SmfInterchangeRoundTripTest)$' --output-on-failure > test-6-smf-family.log` | **0** — 2/2 passed |
| all-sources recipe check | `bash tests/all-sources-reproduce.sh > gate-1-all-sources.log` | 0 (`REPRODUCES`) |
| **Gates** | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-2-feature-check.log` | **0** — all 8 rows PASS, `RESULT: PASS` |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-274-port > submit-check-1.log` | **0** — `RESULT: PASS - submit` (all six PASS rows, five ASK items answered below) |

Feature-check table (`gate-2-feature-check.log`):

```
feature-check kads-new-p9-274-port (base b3003349e, 7 changed files; logs in .../build/feature-check)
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

Registration: `tests/src/core/MidiExportRangeTest.cpp` is added to
`tests/fork-sources.txt`, `tests/all-sources.txt` (recipe reproduces), and
`tests/CMakeLists.txt` (target, plug-in discovery and `midiexport` dependency).
`tests/upstream-modifications.txt` gains reason lines for the two changed inherited
product files (`plugins/MidiExport/MidiFile.hpp`, `plugins/MidiExport/MidiExport.cpp`).

## Self-check

1. **Regression test fails with the product change reverted and passes with it.**
   4b: product-only `fix.patch` saved and reversed (EXIT 0), rebuilt (EXIT 0),
   `MidiExportRangeTest` EXIT 8 with the same six failures (`test-3-reverted-red.log`);
   patch restored (EXIT 0), rebuilt (EXIT 0), family EXIT 0 (`test-4-restored-green.log`).
   The initial RED on the untouched product was also EXIT 8 (`test-1-red.log`).
2. **Deterministic.** All inputs are literal tick values, fixed tempo-map ticks, and
   synchronous file writes in a `QTemporaryDir`; no clocks, sleeps, threads or skips.
   The negative-tick case reads a fixed literal `-10` through a local `volatile int`
   only to keep the pre-fix build from rejecting the narrowing at compile time; its value
   never varies.
3. **Fix at the cause and complete.** `writeVarLength` itself refuses a fifth byte before
   appending; `writeEventsToBuffer` validates every event (absolute tick, gap, track-name
   length) before writing; `writeToBuffer` returns false and the existing single caller
   (`writeChunk` in `MidiExport.cpp`) latches `chunkOk = false`. Both exporters (notes and
   conductor) scale in 64 bits; `addNote` remains the documented leftover (no product
   caller; note path uses `addNoteTicks`). Sibling writers (`SmfInterchange`, clip-library)
   already enforce the same limits and their tests pass (`test-6-smf-family.log`, 2/2).
4. **No collateral damage.** Limits fire only outside the format domain; boundary cases
   assert the widest legal gap and 16 legal gaps still write; all existing byte-exact
   `MidiExportTest` and `MidiExportTimeSignatureTest` cases pass unchanged. No saved data
   or project format changed; no limit added that a valid caller can exceed.
5. **Verdict FIXED, not ALREADY-FIXED/FALSE-POSITIVE.** The pre-fix code at the cited
   lines demonstrably wrote five-byte deltas and wrapped positions (RED logs above); the
   accepted ported fix is re-applied on this branch.
6. **Realtime, undo, commands.** Export runs on the command/export path only; no
   audio-thread code, no new allocation/lock/wait/log on realtime paths, no undo step or
   control command added, so `ControlCommandsSnapshot` is unchanged. No GUI file changed,
   so no screenshot or state-sequence artifact applies.
7. **Headers and targets.** `MidiFile.hpp` is header-only; rebuilt `zene`, `midiexport`,
   `MidiExportRangeTest`, `MidiExportTest`, `MidiExportTimeSignatureTest` (EXIT 0).

## Other findings

- `plugins/MidiExport/MidiFile.hpp:265-280` `addNote(pitch, volume, double, double)`
  still truncates its computed ticks to `uint32_t`; it has no product caller (notes use
  `addNoteTicks`). Left unchanged, as in the accepted fix.
- `plugins/MidiExport/MidiFile.hpp:118` `MIDIHeader` stores the track count in
  `uint16_t`; more than 65,535 tracks would wrap. Pre-existing, out of scope.
