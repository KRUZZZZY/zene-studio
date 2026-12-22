ALREADY-FIXED

# cluster new-p9-523 - loading Watsyn overwrites decoded-buffer pointers without freeing them

Verdict: **ALREADY-FIXED on this branch** by commit `dfff5c0f1c7819b1b4fa34478e2bcdcba2cef368`
("feat(plugins): load saved waveform data through one validating loader (Q050-486)").
`git merge-base --is-ancestor dfff5c0f1c HEAD` EXIT=0 (HEAD at time of writing
`be86a89e2f23dfaeef6f3a974ab828d89844673f`). This job changes no product file; it verifies the
fix, proves the existing regression test catches the old code (RED below), and records the evidence.

## Evidence

The finding names `plugins/Watsyn/Watsyn.cpp:558` (historical line) with the pre-fix pattern: one
`char* dst` overwritten by four `base64::decode()` calls, freed once after the fourth. That exact
hunk is what `dfff5c0f1c` removed from `WatsynInstrument::loadSettings`:

```diff
-	int size = 0;
-	char * dst = 0;
-	base64::decode( _this.attribute( "a1_wave"), &dst, &size );
-	a1_graph.setSamples( (float*) dst );
-	base64::decode( _this.attribute( "a2_wave"), &dst, &size );
-	a2_graph.setSamples( (float*) dst );
-	base64::decode( _this.attribute( "b1_wave"), &dst, &size );
-	b1_graph.setSamples( (float*) dst );
-	base64::decode( _this.attribute( "b2_wave"), &dst, &size );
-	b2_graph.setSamples( (float*) dst );
-	delete[] dst;
+	// load graphs: each from exactly GRAPHLEN finite saved values, else it keeps its wave (Q050-486)
+	waveform::loadGraph(_this, QStringLiteral("a1_wave"), a1_graph, QStringLiteral("Watsyn"));
+	waveform::loadGraph(_this, QStringLiteral("a2_wave"), a2_graph, QStringLiteral("Watsyn"));
+	waveform::loadGraph(_this, QStringLiteral("b1_wave"), b1_graph, QStringLiteral("Watsyn"));
+	waveform::loadGraph(_this, QStringLiteral("b2_wave"), b2_graph, QStringLiteral("Watsyn"));
```

Current code on this branch:

- `plugins/Watsyn/Watsyn.cpp:586-590` - four independent `waveform::loadGraph()` calls, one per
  wave (`a1_wave`, `a2_wave`, `b1_wave`, `b2_wave`). There is no shared `dst` pointer and no raw
  `base64::decode()` call left in this function.
- `include/WaveformData.h:66-77` - `waveform::Decoded` owns its storage:
  `std::unique_ptr<float[]> samples;` ("Owning, float-aligned storage of exactly `count` finite
  values; null unless status is Ok").
- `src/core/WaveformData.cpp:81-88` - `decode()` allocates that storage with
  `std::make_unique<float[]>(result.count)` and moves it into the returned `Decoded`.
- `src/core/WaveformData.cpp:123-130` - `loadGraph()` holds `const Decoded decoded` as a stack
  local, copies the validated values into the graph via `graph.setSamples(decoded.samples.get(),
  decoded.count)` on success, and the `unique_ptr` frees the decoded buffer when `loadGraph`
  returns - once per wave, per load. Nothing is overwritten.

Sibling check (same pattern elsewhere): an fff grep for `base64::decode` over the worktree finds
no remaining product plug-in using the overwritten-`dst` pattern. The only product uses are
`src/core/base64.cpp:37-56` (a single decode into a local `dst`, copied into a `QByteArray` and
freed with `delete[] dst` at line 54 - one buffer, one free) and the `QVariantList` overload used
at `src/core/DataFile.cpp:1716-1718`, which returns a `QVariant` by value and owns no raw pointer
at the call site. The remaining raw-pointer hits are under `tests/reference/` (reference
snapshots, not built product code) and `tests/src/plugins/PluginPortsMigrationTest.cpp:2619-2623`
and `:5634-5639`, both of which free/read their single buffer correctly. The other plug-ins the
finding's era affected (MultitapEcho had the identical four-into-one pattern) were migrated in
the same commit `dfff5c0f1c`, whose message lists Watsyn, MultitapEcho, WaveShaper, FreeBoy,
Vibed, BitInvader, Xpressive and DynamicsProcessor.

## Existing regression coverage

`tests/src/plugins/GraphWaveformLoadTest.cpp` (added by the fixing commit) covers this exact bug:

- `:4-8` - "Watsyn and MultitapEcho leaked every decoded buffer but the last".
- `:84` - the subjects table includes `{"watsyn", "Watsyn", false, {"a1_wave", "a2_wave",
  "b1_wave", "b2_wave"}, ...}`.
- `:473-511` - `repeatedLoadsLeaveNothingBehind()`: restores a valid saved Watsyn 50 times, then
  runs `__lsan_do_recoverable_leak_check()` and requires 0 (line 499, comment at 497: "Valid files
  first: the pre-Q050-486 Watsyn and MultitapEcho leaked on every one of these"); then 50 rounds of
  truncated+valid restores and a second leak check (line 507).

The test is an AddressSanitizer/LeakSanitizer build on Linux (`tests/CMakeLists.txt` per the
commit), and the direct run below shows `Totals: 3 passed, 0 failed, 0 skipped`, i.e. the
LeakSanitizer branch of `repeatedLoadsLeaveNothingBehind()` actually ran on this machine rather
than taking its `QSKIP` fallback for non-ASan builds.

## Test matrix

| path | how it is covered | result |
| --- | --- | --- |
| normal | valid saved Watsyn waves load bit-for-bit (`watsynWaves` cases) and 50 valid restores leave no leak (`repeatedLoadsLeaveNothingBehind`, `GraphWaveformLoadTest.cpp:497-500`) | PASS (`test-1.log`, `test-5-green.log`, EXIT=0) |
| failure | empty/absent/invalid/truncated/excessive/NaN payloads per graph keep the current wave and report one diagnostic (`watsynWaves` data rows; loader refusals in `WaveformDataTest::refusals`) | PASS (`test-1.log`; `WaveformDataTest` EXIT=0, `test-6.log`) |
| exhaustion / oversized | encoded text longer than `maxEncodedLength(maxCount)` is refused before allocating (`src/core/WaveformData.cpp:54-59`); huge-payload cases in `WaveformDataTest::aHugePayloadIsRefusedWithBoundedMemory` | PASS (`test-6.log`) |
| reconfiguration / repeated load | the finding's trigger: repeatedly opening/loading projects with Watsyn - 50 valid + 50x(truncated+valid) restores under LeakSanitizer (`GraphWaveformLoadTest.cpp:498-508`) | PASS with the fix (EXIT=0); FAIL without it (EXIT=1, 132000 bytes in 150 allocations leaked - see RED below) |
| audio thread | `loadSettings` is main-thread only (`include/WaveformData.h:34-35`); this job changes no product file and adds nothing to any audio path - no allocation, lock, wait or logging added anywhere | by inspection |
| platforms | `GraphWaveformLoadTest` is ASan/LSan on Linux; on MSVC the leak-check function skips by design (pre-existing, not added by this job). The product code (`std::unique_ptr<float[]>`, `QByteArray::fromBase64Encoding`) is portable C++20/Qt with no platform-specific API added here | by inspection of `src/core/WaveformData.cpp` and the test's `#ifdef` guards (`GraphWaveformLoadTest.cpp:45-48`) |

## RED / GREEN proof (test catches the bug)

To prove the existing test catches this finding, the `loadSettings` hunk of
`plugins/Watsyn/Watsyn.cpp` was temporarily edited back to the exact pre-`dfff5c0f1c` form
(single `char* dst`, four `base64::decode()` calls, one `delete[] dst`), rebuilt, and run:

- RED (whole test): `ctest -R GraphWaveformLoadTest` EXIT=8 (`test-3-red.log`) - the old code also
  trips an ASan heap-buffer-overflow on the empty-payload case, as expected for the pre-fix code.
- RED (leak-specific): `./GraphWaveformLoadTest repeatedLoadsLeaveNothingBehind` EXIT=1
  (`test-4-red-leak.log`) - `FAIL! ... 'loading a valid watsyn leaked memory'` with
  `SUMMARY: AddressSanitizer: 132000 byte(s) leaked in 150 allocation(s)` = 3 leaked buffers x 50
  loads, exactly the finding's "first three buffers leak on every load".
- The temporary edit was then reversed exactly; `git status --porcelain` and `git diff --stat`
  both empty (EXIT=0), so the tree again holds the `dfff5c0f1c` code byte-for-byte.
- GREEN: rebuilt (`build-3-green.log`, EXIT=0) and `ctest -R GraphWaveformLoadTest` EXIT=0
  (`test-5-green.log`, 1/1 passed). `WaveformDataTest` also built and passed (EXIT=0,
  `build-4.log`, `test-6.log`).

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-523.r1/logs`)

| step | command | EXIT |
| --- | --- | --- |
| ancestry of fixing commit | `git merge-base --is-ancestor dfff5c0f1c7819b1b4fa34478e2bcdcba2cef368 HEAD` | 0 |
| build test at HEAD | `cmake --build build --target GraphWaveformLoadTest -j4 > logs/build-1.log 2>&1` | 0 |
| test at HEAD | `ctest -R GraphWaveformLoadTest --output-on-failure > logs/test-1.log 2>&1` (from `build/tests`) | 0 (1/1 passed, 13.89 s) |
| leak-check function directly | `./GraphWaveformLoadTest repeatedLoadsLeaveNothingBehind > logs/test-2.log 2>&1` | 0 (`Totals: 3 passed, 0 failed, 0 skipped` - LSan branch ran, not skipped) |
| RED build (old leaky hunk temporarily restored) | `cmake --build build --target GraphWaveformLoadTest -j4 > logs/build-2-red.log 2>&1` | 0 |
| RED test | `ctest -R GraphWaveformLoadTest --output-on-failure > logs/test-3-red.log 2>&1` | 8 |
| RED leak-specific | `./GraphWaveformLoadTest repeatedLoadsLeaveNothingBehind > logs/test-4-red-leak.log 2>&1` | 1 (132000 bytes leaked in 150 allocations) |
| restore check | `git status --porcelain`; `git diff --stat` | 0; 0 (both empty) |
| GREEN build | `cmake --build build --target GraphWaveformLoadTest -j4 > logs/build-3-green.log 2>&1` | 0 |
| GREEN test | `ctest -R GraphWaveformLoadTest --output-on-failure > logs/test-5-green.log 2>&1` | 0 (1/1 passed) |
| loader family build/test | `cmake --build build --target WaveformDataTest -j4 > logs/build-4.log 2>&1`; `ctest -R WaveformDataTest --output-on-failure > logs/test-6.log 2>&1` | 0; 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1` | 0 (`RESULT: PASS`, 8/8) |

Note on procedure 4b: this job's own diff contains no product file (the fix predates it on this
branch), so there is no job-owned product patch to reverse-apply. The RED runs above instead
restore the exact pre-fix hunk from commit `dfff5c0f1c` (shown in the diff quoted under
Evidence), rebuild, and observe the test fail; restoring the hunk and rebuilding makes it pass.
That is the same revert/apply cycle, performed by edit because the surrounding file has moved on
since `dfff5c0f1c` (e.g. parameter handoff), and the restored tree was verified byte-identical by
an empty `git diff`.

## Self-check

Answers to the pre-submit check's ASK items, in its order:

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  There is no job-owned product change to revert (the fix is already on this branch), so the exact
  pre-fix hunk from `dfff5c0f1c` was temporarily restored instead: RED `./GraphWaveformLoadTest
  repeatedLoadsLeaveNothingBehind` EXIT=1 (`test-4-red-leak.log`, 132000 bytes leaked in 150
  allocations) and RED `ctest -R GraphWaveformLoadTest` EXIT=8 (`test-3-red.log`); restored and
  rebuilt, GREEN `ctest -R GraphWaveformLoadTest` EXIT=0 (`test-5-green.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses).** `repeatedLoadsLeaveNothingBehind` restores fixed saved DOM elements 50 times
  and asserts `__lsan_do_recoverable_leak_check() == 0` (`GraphWaveformLoadTest.cpp:498-500`); the
  seam is LeakSanitizer's recoverable leak check, not any clock. No sleeps, threads or timing.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent.** `loadGraph`/`decode` in `src/core/WaveformData.cpp:50-130` is the single
  cause-level loader; its caller in the finding's file is `WatsynInstrument::loadSettings`
  (`plugins/Watsyn/Watsyn.cpp:586-590`), and the sibling plug-ins with the identical pattern
  (MultitapEcho above all) were migrated in the same commit and are looped by the same leak test
  (`GraphWaveformLoadTest.cpp:479`). Remaining product `base64::decode` uses were checked and do
  not share the pattern (`src/core/base64.cpp:37-56`, `src/core/DataFile.cpp:1716-1718`).
- **No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it.** This job adds no limit or
  check and changes no product file; valid saved waves load bit-for-bit and malformed ones keep
  the current wave, as the green `GraphWaveformLoadTest`/`WaveformDataTest` runs above show
  (`test-5-green.log`, `test-6.log`, both EXIT=0).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** ALREADY-FIXED: `plugins/Watsyn/Watsyn.cpp:586-590` (no shared `dst`;
  four `waveform::loadGraph` calls), `include/WaveformData.h:66-77` (`Decoded` owns
  `std::unique_ptr<float[]> samples`), `src/core/WaveformData.cpp:81-88` (allocation into the
  owning `Decoded`), `src/core/WaveformData.cpp:123-130` (stack-local `Decoded` freed per wave per
  load), fixing commit `dfff5c0f1c` an ancestor of HEAD (`git merge-base --is-ancestor` EXIT=0).

Detail behind those answers:

1. **Verdict evidence.** ALREADY-FIXED: `plugins/Watsyn/Watsyn.cpp:586-590` (four `loadGraph`
   calls, no shared `dst`), `include/WaveformData.h:70` (`unique_ptr<float[]>` ownership),
   `src/core/WaveformData.cpp:81-88` (allocation into the owning `Decoded`) and `:123-130`
   (stack-local `Decoded` freed per wave per load), fixing commit `dfff5c0f1c` confirmed an
   ancestor of HEAD (EXIT=0).
2. **Regression test fails without the fix, passes with it.** Existing
   `GraphWaveformLoadTest::repeatedLoadsLeaveNothingBehind` (`GraphWaveformLoadTest.cpp:474-511`):
   with the pre-fix hunk temporarily restored, EXIT=1 and LeakSanitizer reports 132000 bytes in
   150 allocations leaked (3 buffers x 50 loads) with the message "loading a valid watsyn leaked
   memory" (`test-4-red-leak.log`); with the current code, EXIT=0 (`test-2.log` totals 3 passed /
   0 skipped; `test-5-green.log` 1/1). No new test was needed - the fixing commit already added
   this exact coverage, and a duplicate test would prove nothing more.
3. **Deterministic.** The test restores saved DOM elements 50 times and calls
   `__lsan_do_recoverable_leak_check()`; no timing, sleeps, threads or wall-clock are involved in
   the assertion.
4. **Complete / siblings.** Every other plug-in that saved a drawn waveform was checked: the
   fixing commit migrated Watsyn, MultitapEcho (which had the identical pattern), WaveShaper,
   FreeBoy, Vibed, BitInvader, Xpressive and DynamicsProcessor to the same loader, and the
   repeated-loads leak check loops over all of those subjects (`GraphWaveformLoadTest.cpp:479`).
   The remaining product `base64::decode` uses (`src/core/base64.cpp:37-56`,
   `src/core/DataFile.cpp:1716-1718`) do not share the overwritten-pointer pattern (see Evidence).
5. **No collateral damage.** This job changes no product file (`git status` clean apart from this
   report): saved projects load through the same `loadGraph` path as before this job, valid data
   bit-for-bit, malformed data keeping the current wave - all asserted by the green runs above.
   No limit or check was added by this job.
6. **Realtime / undo / commands.** Nothing was added to the audio thread, no undo path was touched
   (no honest-step concern), and no control command was added (`ControlCommandsSnapshot` canary
   unmoved). The loader itself is main-thread-only (`include/WaveformData.h:34-35`).
7. **Gates.** `feature_check.py` EXIT=0, `RESULT: PASS` 8/8 (`feature-check-1.log`); it reports
   "0 changed files" for product code, so complexity/file-length gates have no new items from this
   job.
8. **Registration.** No product or test file was added or changed, so `tests/fork-sources.txt` and
   `tests/upstream-modifications.txt` need no entry from this job; the fixing commit already
   registered `WaveformData.cpp`/`WaveformDataTest.cpp` there.

## Other findings

None. The `tests/reference/` snapshots still contain the old overflowing decode patterns, but
they are reference copies used as migration baselines, not built product code, and changing them
is outside this finding.
