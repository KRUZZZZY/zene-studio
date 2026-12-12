FIXED

# Cluster new-p23-169: Mixer project channel index off-by-one

## Verdict evidence

REAL, now fixed. `countDescribedChannels` returns a COUNT of distinct
`num` values (`src/core/Mixer.cpp:104-116`, `return indices.size();`), so
the valid range is `0..describedChannels-1`. Before the fix both gates
used `<=`:

- `isSupportedProjectMixerIndex`: `index >= 0 && index <= describedChannels`
  (was `src/core/Mixer.cpp:126`, now `:128` `index < describedChannels`)
- `parseProjectChannelIndex`: `value > describedChannels` refused
  (was `:144`, now `:146` `value >= describedChannels`)

`allocateChannelsTo` (`src/core/Mixer.cpp:2947-2961`) grows the channel
vector while `num >= size`, so accepting `num == describedChannels`
created one channel no `<mixerchannel>` element describes, and the same
bound guards every sibling path in `loadSettings`
(`src/core/Mixer.cpp:2975`): the bus pre-pass (`:3003`), the channel
`num` (`:3039`), `<send channel>` (`:3121`), `<sidechain-send channel>`
(`:3167`) and the VCA `<member channel>` (`:3294`). All of them go through
the two functions above, so fixing the bound there fixes every path.

## No collateral damage

The application writes one `<mixerchannel num="i">` per channel for
`i = 0..size-1` (`src/core/Mixer.cpp:2778-2804`), so every app-saved
project has `describedChannels == size` and max index `size-1`,
inside the corrected bound. The existing 513-channel round-trip and
legacy (Phase C) fixtures still load — see test-2.log
(`ROUND_TRIP_512 channels=513`, `LEGACY_LOADED channels=4`,
`aChannelTheApplicationCanCreateSurvivesSaveAndLoad` PASS,
`legacyProjectLoadsWithIdenticalRouting` PASS). No header changed, no
control command added, and the change is comparison-only on the load
(control) path: nothing new allocates, locks or logs on the audio thread.

The "outside the range this project describes (0-%3)" message
(`src/core/Mixer.cpp:2980-2984`) now prints the highest valid index
`describedChannels-1` (clamped at 0 for a file describing no channels,
where the old text already printed `0-0`). One intended side effect: a
VCA `<member channel="0">` in a file with no `<mixerchannel>` elements
(`describedChannels == 0`) is now reported as out of range instead of
being silently skipped; the application never writes such a member
(members are non-master channels of a described project).

## Regression test

`tests/src/core/MixerRoutingBackwardCompatTest.cpp`:
`aProjectIndexTheMixerCannotAddressIsRefusedAndReported` gained six
`index == describedChannels` cases (send target, sidechain target,
lone channel `num="1"`, lone bus `num="1"`, sparse `num="2"` with
described=2, VCA member), each expecting no extra channel and a
reported load error. The seven pre-existing sender fixtures that used
a lone `num="1"` (a shape the application never writes — the corrected
bound is exactly what makes it invalid, described=1) now carry the
master `num="0"` element the application always writes; their expected
channel counts, offending values and reported flags are unchanged, so
their intent (the SEND/sidechain target is refused) is preserved.

RED (test-1.log, test-5.log): with the product fix absent the first
new case fails — `Actual (mixer->numChannels()): 3 / Expected: 2` at
`MixerRoutingBackwardCompatTest.cpp:256` — the extra undescribed
channel was allocated. GREEN (test-2.log, test-6.log): pass.

## Commands and exit codes (this session; logs in the run logs folder)

- `cmake --build build --target MixerRoutingBackwardCompatTest -j4 > build-1.log 2>&1` EXIT=0
- `ctest -R MixerRoutingBackwardCompatTest --output-on-failure > test-1.log 2>&1` EXIT=8 (RED)
- `cmake --build build --target MixerRoutingBackwardCompatTest -j4 > build-2.log 2>&1` EXIT=0
- `ctest -R MixerRoutingBackwardCompatTest --output-on-failure > test-2.log 2>&1` EXIT=0 (GREEN)
- `cmake --build build --target zene -j4 > build-3.log 2>&1` EXIT=0
- `cmake --build build --target ControlVcaCommandsTest MixerBusFreezeTest -j4 > build-4.log 2>&1` EXIT=0
- `ctest -R ControlVcaCommandsTest --output-on-failure > test-3.log 2>&1` EXIT=0
- `ctest -R MixerBusFreezeTest --output-on-failure > test-4.log 2>&1` EXIT=0
- Step 4b: `git diff -- src/core/Mixer.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0;
  rebuild `> build-5.log` EXIT=0; `ctest -R MixerRoutingBackwardCompatTest > test-5.log` EXIT=8 (FAIL without fix);
  `git apply logs/fix.patch` EXIT=0; (comment-indent tidy in the error-message hunk, whitespace only)
  rebuild `> build-6.log` EXIT=0; `ctest -R MixerRoutingBackwardCompatTest > test-6.log` EXIT=0 (PASS with fix);
  `cmake --build build --target zene -j4 > build-7.log` EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > feature-check-1.log 2>&1` EXIT=0
  — all gates PASS (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length: RESULT: PASS).
  `src/core/Mixer.cpp` was already registered in `tests/upstream-modifications.txt`;
  no new product file, so no list change was needed and `fork-sources` passes.

## Other findings

None.

## Self-check

- The regression test FAILS with the product change reverted and PASSES
  with it (exit codes): step 4b — `git diff -- src/core/Mixer.cpp >
  logs/fix.patch && git apply -R logs/fix.patch` EXIT=0, rebuild
  (build-5.log) EXIT=0, `ctest -R MixerRoutingBackwardCompatTest`
  (test-5.log) EXIT=8 with `Actual (mixer->numChannels()): 3 /
  Expected: 2`; then `git apply logs/fix.patch` EXIT=0, rebuild
  (build-6.log) EXIT=0, same ctest (test-6.log) EXIT=0. The initial
  RED/GREEN pair is test-1.log EXIT=8 / test-2.log EXIT=0.
- Deterministic, no timing/sleeps/races: the test loads fixed XML
  strings through `Mixer::loadSettings` and compares channel counts,
  route receivers and collected load errors. No timestamps, sleeps,
  threads or wall clock are involved; the seam is the existing
  `RefusedIndexCase` fixture table in
  `tests/src/core/MixerRoutingBackwardCompatTest.cpp:95-122`.
- Fix at the cause, complete: both bound sites changed
  (`isSupportedProjectMixerIndex` `src/core/Mixer.cpp:128` and
  `parseProjectChannelIndex` `:146`), the error-range message updated
  to match (`:2980-2984`), and every caller checked — bus pre-pass
  (`:3003`), channel `num` (`:3039`), `<send>` (`:3121`),
  `<sidechain-send>` (`:3167`), VCA `<member>` (`:3294`) all route
  through those two functions; `allocateChannelsTo` (`:2947`) is the
  only other consumer and already delegates to
  `isSupportedProjectMixerIndex`. A search for `describedChannels` in
  `Mixer.cpp` shows no remaining `<=`/`>` bound.
- No collateral damage: app-saved projects write contiguous indices
  `0..size-1` (`Mixer.cpp:2778-2804`), inside the corrected bound;
  the 513-channel round-trip, legacy Phase C fixture, Phase D
  round-trip, `ControlVcaCommandsTest` (test-3.log EXIT=0) and
  `MixerBusFreezeTest` (test-4.log EXIT=0) all still pass. The only
  behaviour change outside the bug paths is the degenerate
  `describedChannels == 0` VCA-member reporting noted above, which no
  app-saved project can contain. No product header changed, no new
  control command, nothing added to the audio thread (comparison-only
  change on the load path).
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable — verdict
  is FIXED; the bug was reproduced RED before the fix (test-1.log:
  `numChannels()` 3 vs expected 2 for a file describing 2 channels).
