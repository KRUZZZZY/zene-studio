FIXED

# Cluster 2287-port: Two-byte octave-scale tuning accumulates bytes across notes

## Verdict

REAL, and fixed. The vendored MTS-ESP client's two-byte scale/octave SysEx
parser (formats 6 and 9, `eScaleOctTwoByte` / `eScaleOctTwoByteExt`) never
cleared its `sysex_value` accumulator between the 12 detune pairs, unlike the
bulk and single-note branches in the same switch. Every pair after the first
therefore decoded from the accumulated bits of all previous pairs: the
`& 16383` mask happened to keep the current pair's low 14 bits, but the
divisor branch `sysex_value > 8192` was almost always true (negative detunes
were divided by 8191 instead of 8192), and the unmasked accumulator overflowed
signed `int` after a few pairs (undefined behaviour). The fix clears the
accumulator after each pair, exactly as the two sibling branches do.

## Evidence (file:line, read this session)

- `thirdparty/mts-esp/libMTSClient.cpp:799-811` (before the fix): the
  two-byte branch shifts `(sysex_value << 7) | b` per byte and, every second
  byte (`!(sysex_ctr & 1)`), computes the detune and calls `updateTuning` —
  but never resets `sysex_value`.
- Siblings that do reset: bulk at `:772` (`sysex_value = 0;` after each
  3-byte entry), single-note at `:787` (after each 4-byte entry).
- `thirdparty/mts-esp/libMTSClient.cpp:805` (before the fix): the divisor
  test reads the unmasked accumulator, so accumulation flips negative
  detunes to the positive divisor.
- `thirdparty/mts-esp/libMTSClient.cpp:839-850` (`updateTuning`): the detune
  is applied per pitch class across all 128 notes (`for j = note; j < 128;
  j += 12`), so one corrupted pair mistunes every note of that pitch class.
- Entry points: `MTS_ParseMIDIDataU` / `MTS_ParseMIDIData`
  (`thirdparty/mts-esp/libMTSClient.cpp:928-929`) are the only wrappers into
  `parseMIDIData`; both formats 6 and 9 share the one branch fixed here.
  The one-byte scale/octave branch (`:792-798`) carries no accumulator and
  is unaffected.

## Fix

One line at `thirdparty/mts-esp/libMTSClient.cpp:808` (after the fix):
`sysex_value = 0;` immediately after the `updateTuning` loop for the pair,
mirroring the bulk (`:772`) and single-note (`:787`) branches. Nothing else
changed: no allocation, lock, wait, log or control command; the parser runs
on the MIDI-input side, never on a render path.

## Test matrix

| Path | Case | Cover |
| --- | --- | --- |
| normal | format 6 dump decodes 12 independent detunes (0, +0.5, -0.5, +0.25, -1.0 extremes) | `localMtsTwoByteScaleOctaveDoesNotAccumulateAcrossNotes` format-6 loop |
| failure (the bug) | pairs after the first: negative detune at pitch class 2 read with the wrong divisor (and later pairs from an overflowing accumulator) | same slot; RED log: `format 6 pitch class 2: got 8.9157 Hz, expected 8.9158 Hz` |
| sibling | format 9 (extended two-byte) decodes independently too | same slot, format-9 loop |
| reconfiguration | second octave of pitch class 0 (note 60) follows the same detune | same slot, note-60 assert |
| exhaustion | not applicable: fixed 12-pair message, no allocation; null/short buffers already covered by `localMtsParseIgnoresNullUnsignedBuffer` / `...NullSignedBuffer` (still green) | existing slots |
| audio thread | not applicable: `parseMIDIData` is MIDI-input only; the change is one integer assignment | — |
| platform | plain C++ integer assignment, no Qt/platform API; test uses QtTest only, as neighbouring slots do | — |

## Regression test

`tests/src/core/SessionTuningTest.cpp`: helpers `twoByteDetuneValue` /
`twoByteDetuneBytes` / `decodedTwoByteDetune`,
`localMtsScaleOctaveTwoByteDump` (format 6) and
`localMtsScaleOctaveTwoByteExtDump` (format 9, which the parser reads
straight after the 3 channel-bitmap bytes — no name field, per
`libMTSClient.cpp:744-759`), and slot
`localMtsTwoByteScaleOctaveDoesNotAccumulateAcrossNotes`. Deterministic:
fixed SysEx byte vectors into a fresh `MTSClient` via `MTS_ParseMIDIDataU`,
frequencies read back via `MTS_NoteToFrequency`; no threads, sleeps or
wall clock. Expected frequencies are derived from the encoded 14-bit values
(the format's own quantisation), not copied from the implementation.

## Commands and EXIT codes (copied from the logs)

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/2287-port.r2/logs`.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target SessionTuningTest -j4` (test written, product unpatched) | `build-1-red.log` | 0 |
| 2 | `cd build/tests && ctest -R SessionTuningTest --output-on-failure` (RED: new slot FAILs at pitch class 1) | `test-1-red.log` | 8 |
| 3 | `cmake --build build --target SessionTuningTest -j4` (fix applied) | `build-2-green.log` | 0 |
| 4 | same ctest (still FAIL: test expected unquantised detunes) | `test-2-green.log` | 8 |
| 5 | `cmake --build build --target SessionTuningTest -j4` (test quantisation corrected; format 9 layout corrected) | `build-3-green.log`, `build-4-green.log` | 0 |
| 6 | same ctest (GREEN) | `test-4-green.log` | 0 |
| 7 | `git diff -- thirdparty/mts-esp/libMTSClient.cpp > .../logs/fix.patch` | — | 0 (`DIFF_EXIT=0`) |
| 8 | `git apply -R .../logs/fix.patch` (4b revert) | — | 0 (`APPLY_REVERSE_EXIT=0`) |
| 9 | `cmake --build build --target SessionTuningTest -j4` | `build-5-red4b.log` | 0 |
| 10 | `ctest -R SessionTuningTest --output-on-failure` (4b RED: pitch class 2) | `test-5-red4b.log` | 8 |
| 11 | `git apply .../logs/fix.patch` | — | 0 (`APPLY_EXIT=0`) |
| 12 | `cmake --build build --target zene SessionTuningTest -j4` | `build-6-green4b.log` | 0 |
| 13 | `ctest -R SessionTuningTest --output-on-failure` (4b GREEN) | `test-6-green4b.log` | 0 |
| 14 | `cmake --build build --target SessionTuningPublicationTest SessionTuningMenuTest -j4` + `ctest -R SessionTuning --output-on-failure` (3/3) | `build-7-family.log`, `test-7-family.log` | 0 |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (8/8 PASS) | `gates-1.log` | 0 |

Note on step 4: the first GREEN attempt still failed because the test
compared against ideal detunes (0.5) instead of the detunes the 14-bit
encoding actually carries (4096/8191 ≈ 0.50006). The test was corrected to
derive expectations from the encoded values; the product fix was not changed
for this. Step 5 also corrected the format-9 fixture: the parser enters
`tuning data` directly after the channel bitmap, so a name field would have
been parsed as detune bytes.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES
   with it.** Reverted (`git apply -R fix.patch`, EXIT 0) + rebuild
   (`build-5-red4b.log`, EXIT 0) + `ctest -R SessionTuningTest` = EXIT 8,
   failing at `format 6 pitch class 2: got 8.9157 Hz, expected 8.9158 Hz`
   (`test-5-red4b.log`). Restored (`git apply fix.patch`, EXIT 0) + rebuild
   (`build-6-green4b.log`, EXIT 0) + same ctest = EXIT 0 (`test-6-green4b.log`).
2. **Deterministic.** Fixed SysEx byte vectors are pushed through
   `MTS_ParseMIDIDataU` into a fresh client; assertions read
   `MTS_NoteToFrequency`. No clock, sleep, thread or random value; each slot
   allocates its own client. The seam is the public parser API itself.
3. **At the cause and complete.** The missing reset is added in the one
   branch that lacked it (`thirdparty/mts-esp/libMTSClient.cpp:808`),
   covering formats 6 and 9, which share the branch. Both wrappers
   (`MTS_ParseMIDIDataU`, `MTS_ParseMIDIData`) funnel into `parseMIDIData`.
   Siblings checked: bulk (`:772`) and single-note (`:787`) already reset;
   one-byte scale/octave (`:792-798`) has no accumulator. `updateTuning`
   itself is untouched.
4. **No collateral damage.** Only the parser's per-pair state reset changed;
   no serialisation, project loading, command, undo or model code is touched
   (`git diff --stat`: the vendored parser, the test, the registration list,
   this report). A legal dump decodes exactly as intended; the reset cannot
   reject any caller — it removes accumulated garbage. Old projects are
   unaffected: the parser sees only live SysEx bytes at runtime.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — verdict is
   FIXED; the buggy branch is quoted at `thirdparty/mts-esp/libMTSClient.cpp:799-811`
   (pre-fix) above.

Gates: `feature_check.py` exits 0, 8/8 PASS (`gates-1.log`); the one-line
addition does not move the file-length ratchet for this vendored file
("no new item in your files").

## Other findings

- None beyond this finding. (The cluster-5090 report already records two
  pre-existing parser observations — a stray `0xF0` inside `eTuningData`
  being shifted into `sysex_value`, and the train-wide file-length flag on
  this vendored file; neither is touched here.)
