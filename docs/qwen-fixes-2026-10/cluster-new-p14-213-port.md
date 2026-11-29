FIXED

# Cluster new-p14-213-port: odd Patman sample lengths misalign later headers

Verdict: **FIXED** (the defect is live on this branch; the accepted fix for the
non-port cluster `new-p14-213` is *not* an ancestor of this branch).

## Decision: REAL

`PatmanInstrument::loadPatch()` reads a GF1 patch sample header (96 bytes), then
the sample payload, then the next header. The header's `data_length` is a byte
count, but the bank keeps whole frames only:

- `plugins/Patman/Patman.cpp:423-424` (before the fix it was one line,
  `frames = data_length / ((modes & MODES_16BIT) ? 2U : 1U)`),
- the two decoding loops read `frames * bytesPerFrame` bytes
  (`plugins/Patman/Patman.cpp:435-473`),
- the payload guard `hasSamplePayload()` (`plugins/Patman/Patman.cpp:94`, called
  at `:425`) validates that `data_length` bytes exist, but nothing consumes the
  remainder.

For a 16-bit sample whose `data_length` is odd, `frames * 2 == data_length - 1`,
so one byte of the declared payload stays in the stream and the **next** sample
header is parsed one byte early. In the regression's two-sample patch the
shifted header reads a `data_length` with no 16-bit bit and no payload, so
`hasSamplePayload()` refuses it and the whole file is rejected
(`LoadError::IO`, `setFile()` prints `Load error`,
`plugins/Patman/Patman.cpp:318-323`), leaving the bank empty: both notes render
silence. A patch whose shifted bytes happen to look plausible would load
garbage instead; the parser is equally wrong either way.

Proof that this is not already fixed here: the accepted fix commit
`a677484f98` ("Fix cluster new-p14-213: consume odd Patman sample payload
remainder") lives on `bugs/qwen-new-p14-213`, and
`git merge-base --is-ancestor a677484f98 HEAD` exited **1** this session, i.e. it
is not in this branch's history. The RED run below shows the same defect
observed on this branch.

## Fix (at the cause, one place)

```cpp
// plugins/Patman/Patman.cpp:423-424
const unsigned bytesPerFrame = (modes & MODES_16BIT) ? 2U : 1U;
const f_cnt_t frames = data_length / bytesPerFrame;
...
// plugins/Patman/Patman.cpp:475-479, after the whole frames are decoded
// The declared payload is data_length bytes, but the bank keeps whole
// frames only: a 16-bit sample with an odd length leaves one byte that
// no frame covers. Consume it, so the next sample's header is read
// where the file put it instead of one byte early, inside this payload.
SKIP_BYTES( data_length - frames * bytesPerFrame );
```

Consuming the remainder rather than rejecting an odd length, because a patch
whose **last** sample has an odd 16-bit length loads today (its stray byte is
never read); rejecting it would refuse a file that works now.

Callers and siblings checked:

- `loadPatch()` has one caller, `setFile()` (`plugins/Patman/Patman.cpp:318`);
  it loads into a temporary bank and swaps it in only on success, so a refused
  file still leaves the previous patch active - unchanged.
- The 8-bit sibling branch of the same loop (`plugins/Patman/Patman.cpp:458-473`)
  has `bytesPerFrame == 1`, so its remainder is always 0 and the added
  `SKIP_BYTES` is `fseek(fd, 0, SEEK_CUR)` - a no-op.
- `loop_start`/`loop_end` are still halved for 16-bit samples only
  (`plugins/Patman/Patman.cpp:453-454`); the stray byte is not a frame and takes
  no part in them, nor in the `MaxPatchSampleFrames` accounting
  (`plugins/Patman/Patman.cpp:426`).
- `hasSamplePayload()` (`plugins/Patman/Patman.cpp:94-103`) still runs first and
  proves `data_length` bytes exist from the current position, so the skip always
  lands at or before EOF.
- The change is in the file-loading path only (`setFile`), not in
  `playNoteImpl`, `selectSample` or any per-period code: nothing new allocates,
  frees, locks, waits or logs on the audio thread; no undo step and no control
  command is involved.

## Regression tests

`tests/src/plugins/PatmanLoadTest.cpp` (existing file for the area):

- `PatmanLoadTest::oddSixteenBitSampleLengthKeepsTheNextSampleHeaderAligned`
  (`tests/src/plugins/PatmanLoadTest.cpp:313`, declaration at `:174`). Builds a
  two-sample patch in memory: first sample 16-bit with `data_length` 3 (one
  whole frame plus one byte no frame covers) at 220 Hz, second sample 16-bit
  with `data_length` 4 at 440 Hz, headers placed exactly where the declared
  lengths put them. Loads through the public `loadFile()`, then renders one
  period per note via the engine's SRC setting: Patman's voice is tuned, the
  patch declares the engine's own output rate, and each note sits on the
  selected sample's own frequency, so `Sample::play` takes its ratio-1.0 branch
  (`src/core/Sample.cpp:100`, unity branch at `:132`) and writes the source
  frames themselves. The
  test asserts the patch's own data: second sample frame 0 = -16384/32767,
  frame 1 = 8192/32767, first (odd-length) sample frame 0 = 16384/32767.
- `PatmanLoadTest::trailingOddSixteenBitSampleStillLoads`
  (`tests/src/plugins/PatmanLoadTest.cpp:345`, declaration at `:176`) is the
  no-collateral guard: the same odd-length sample as the file's only sample
  (the declared payload ends the file) must still load and render its frame.
  It passes before and after the fix, as intended - it pins behaviour that the
  fix must not change.
- Fixtures used by both: `writePatchBytes()` (`:77`),
  `makePatchWithOddSixteenBitPayload()` (`:90`), `renderNote()` (`:132`) and
  `requireSampleFrame()` (`:146`).

Test matrix:

| Path | Covered by |
| --- | --- |
| Normal (even lengths, one or more samples) | existing fixtures `makePatch()` (`tests/src/plugins/PatmanTestSupport.h:89`) via `patmanPatchLoadWaitsForTheRenderPeriodToReleaseTheModel`, `qualityChangeKeepsHeldPatmanSlotsAtTheNewMode`, `patmanVoiceUsesPreparedConverterOnRenderPath`, and `ControlDeviceCatalogueTest`, all green |
| Failure (odd 16-bit length followed by a sample) | the new regression: RED without the fix, GREEN with it |
| Failure (declared payload truncated) | `rejectsHugeTruncatedSampleWithoutAllocating`, unchanged, green in RED and GREEN runs |
| Exhaustion (odd length is the last payload) | `trailingOddSixteenBitSampleStillLoads` |
| Reconfiguration (loading a second patch) | `patmanPatchLoadWaitsForTheRenderPeriodToReleaseTheModel`, green in both runs |
| Audio thread | no per-period code touched; `patmanVoiceUsesPreparedConverterOnRenderPath` and `overPolyphonyKeepsEverySincBestBlockAudible` still observe 0 realtime converter allocations, green in both runs |
| Supported platforms | no platform-specific code: the skip uses the file's existing `SKIP_BYTES` macro over `fseek`, the arithmetic is unsigned, and the tests use only `outputSampleRate()` and Qt 5/6 public API |

## Commands and EXIT codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-213-port.r2/logs`.
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-213-port`.

| Step | Exact command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (test added, no product change) | `cmake --build build --target PatmanLoadTest -j4` | 0 | `build-1-red.log` |
| RED run | `ctest -R '^PatmanLoadTest$' --output-on-failure` (from `build/tests`) | 8 | `test-1-red.log`: 10 passed, 1 failed; `Load error`; `oddSixteenBitSampleLengthKeepsTheNextSampleHeaderAligned ... frame 0 played 0, expected -0.500015` |
| GREEN build | `cmake --build build --target zene patman PatmanLoadTest -j4` | 0 | `build-2-green.log` |
| GREEN run | `ctest -R '^PatmanLoadTest$' --output-on-failure` | 0 | `test-2-green.log`: 1/1 passed |
| Family build | `cmake --build build --target AudioPluginTest ControlDeviceCatalogueTest -j4` | 0 | `build-3-family.log` |
| Family run | `ctest -R '^(PatmanLoadTest\|AudioPluginTest\|ControlDeviceCatalogueTest)$' --output-on-failure` | 0 | `test-3-family.log`: 3/3 passed |
| 4b patch export | `git diff -- plugins/Patman/Patman.cpp > .../logs/fix.patch` | 0 | `revert-1.log` (`DIFF_EXIT=0`, 27 lines) |
| 4b revert | `git apply -R .../logs/fix.patch` | 0 | `revert-1.log` (`REVERT_EXIT=0`, only the test file left modified) |
| 4b rebuild without the fix | `cmake --build build --target patman PatmanLoadTest -j4` | 0 | `build-4-reverted.log` |
| 4b RED | `ctest -R '^PatmanLoadTest$' --output-on-failure` | 8 | `test-4-red-after-revert.log`: `Totals: 10 passed, 1 failed` |
| 4b reapply | `git apply .../logs/fix.patch` | 0 | `reapply-1.log` (`REAPPLY_EXIT=0`, 9 insertions in Patman.cpp) |
| 4b rebuild with the fix | `cmake --build build --target zene patman PatmanLoadTest -j4` | 0 | `build-5-green.log` |
| 4b GREEN | `ctest -R '^PatmanLoadTest$' --output-on-failure -V` | 0 | `test-5-green-verbose.log`: `Totals: 11 passed, 0 failed, 0 skipped`; `oddSixteenBitSampleLengthKeepsTheNextSampleHeaderAligned` PASS |
| Gates (before registration) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log`: `RESULT: PASS` |
| Gates (final, after registration) | same command | 0 | `gate-2.log`: `RESULT: PASS`, all 8 rows PASS |

## Files in the commit

- `plugins/Patman/Patman.cpp` - the fix.
- `tests/src/plugins/PatmanLoadTest.cpp` - the regression and its guard
  (already listed in `tests/fork-sources.txt`).
- `tests/upstream-modifications.txt` - the cluster's reason for the inherited
  file change.
- `docs/qwen-fixes-2026-10/cluster-new-p14-213-port.md` - this report.

## Other findings

- `AudioPluginTest` and `ControlDeviceCatalogueTest` are registered but were not
  built in this worktree; a family `ctest` run before building them reports
  `Not Run`, which is not a code failure. They were built before the family run
  above.
- Nothing else was changed; no unrelated defect was touched.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it (exit codes).** `git diff -- plugins/Patman/Patman.cpp > logs/fix.patch`
  EXIT=0; `git apply -R logs/fix.patch` EXIT=0; `cmake --build build --target
  patman PatmanLoadTest -j4` EXIT=0; `ctest -R '^PatmanLoadTest$'
  --output-on-failure` EXIT=8 (`test-4-red-after-revert.log`,
  `Totals: 10 passed, 1 failed`, the failure is
  `oddSixteenBitSampleLengthKeepsTheNextSampleHeaderAligned`, `frame 0 played
  0, expected -0.500015`). Then `git apply logs/fix.patch` EXIT=0;
  `cmake --build build --target zene patman PatmanLoadTest -j4` EXIT=0;
  `ctest -R '^PatmanLoadTest$' --output-on-failure -V` EXIT=0
  (`test-5-green-verbose.log`, `Totals: 11 passed, 0 failed, 0 skipped`). The
  same RED was observed before the fix was written at all
  (`test-1-red.log`, EXIT=8, `Load error`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The
  patch is built byte for byte in memory
  (`makePatchWithOddSixteenBitPayload`,
  `tests/src/plugins/PatmanLoadTest.cpp:90`); there is no thread, no sleep and
  no clock. The sample rate is `Engine::audioEngine()->outputSampleRate()` and
  each note sits on the selected sample's own frequency (the track's base note
  for the 440 Hz sample, `baseNote - 12` for the 220 Hz one), so `Sample::play`
  takes its ratio-1.0 branch and writes the source frames themselves
  (`src/core/Sample.cpp:100`, unity branch at `:132`). The observation is a
  value, not a duration:
  a refused load leaves the bank empty, which renders exact zeros
  (`zeroSampleFrames`), so the assertion separates the two outcomes with no
  timing.
- **The fix is at the cause and complete.** `loadPatch()`'s only caller is
  `setFile()` (`plugins/Patman/Patman.cpp:318`); the 8-bit sibling of the read
  loop has a zero remainder; the 16-bit loop-point shift and the
  `MaxPatchSampleFrames` accounting still count whole frames only; the payload
  guard still runs before anything is read (see "Fix" above for the line
  references). `test-3-family.log` shows `PatmanLoadTest`, `AudioPluginTest` and
  `ControlDeviceCatalogueTest` all passing (3/3, EXIT=0).
- **No collateral damage.** For every even 16-bit length and every 8-bit sample
  the remainder is 0, so the added `SKIP_BYTES` is `fseek(fd, 0, SEEK_CUR)`, a
  no-op; a patch whose last sample has an odd length still loads (it loaded
  before) because the skip lands exactly at EOF -
  `trailingOddSixteenBitSampleStillLoads` passes in the RED run
  (`test-1-red.log`, `test-4-red-after-revert.log`) and in the GREEN run
  (`test-5-green-verbose.log`), so the fix neither rejects it nor changes what
  it renders. The truncated-payload refusal
  (`rejectsHugeTruncatedSampleWithoutAllocating`) and the model-change guard
  regression (`patmanPatchLoadWaitsForTheRenderPeriodToReleaseTheModel`) pass in
  both runs, and the SRC realtime regressions
  (`qualityChangeKeepsHeldPatmanSlotsAtTheNewMode`,
  `lazyRenderPathConversionIsDetected`,
  `overPolyphonyKeepsEverySincBestBlockAudible`) still observe 0 realtime
  converter allocations and deletions. Saved projects are untouched: only the
  parser changed.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable - the verdict is FIXED,
  and the RED runs above show the defect on this branch before the product
  change. (The accepted fix exists on `bugs/qwen-new-p14-213` as commit
  `a677484f98`, and `git merge-base --is-ancestor a677484f98 HEAD` exited 1,
  so this branch does not have it.)
