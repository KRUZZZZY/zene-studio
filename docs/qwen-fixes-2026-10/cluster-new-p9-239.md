FIXED

# Cluster new-p9-239: LOMM's GUI read live audio-thread meter values without synchronization

new-p9-239: FIXED

## Verdict: REAL

- Writer (audio thread): `LOMMEffect::processImpl` stores the working meter levels
  `m_displayIn[j][i]` / `m_displayOut[j][i]` once per sample (`plugins/LOMM/LOMM.cpp`, the
  `m_displayIn[j][i] = yDbfs` / `m_displayOut[j][i] = ...` lines in the band loop and the stereo-link
  branch).
- Reader (GUI thread): before round 1, `LOMMControlDialog::paintEvent` read those plain floats through
  friendship (`plugins/LOMM/LOMMControlDialog.cpp:177-186` at base 34b5e30a2). That is a data race
  (undefined behaviour).

## Round 2: what the reviewer sent back, and what changed

Round 1 (f4972ae9a7) replaced the plain floats with 12 independent `std::atomic<float>`. That removed
the per-value race, but a paint that ran between two of the 12 stores drew levels from two different
periods. The finding asks for a *consistent* snapshot.

Round 2 publishes and reads one coherent set with a realtime-safe triple buffer:
- `plugins/LOMM/LOMM.h` `LommMeterLevels` is one set (`in`/`out`, `[band][channel]`).
- `plugins/LOMM/LOMM.h` `LommMeterMailbox` is a single-writer/single-reader triple buffer. It has three
  slots and one `std::atomic<std::uint8_t>`, which holds the middle slot's index and a "fresh" bit.
  - The writer fills `writeSlot()` (its back slot). `publish()` then swaps the back slot with the middle
    one in one `exchange(acq_rel)`.
  - The reader's `read()` swaps its front slot with the middle one only when the fresh bit is set, then
    returns its front slot.
  - Neither side ever touches a slot the other owns, so a reader sees a whole period or the previous
    whole period, never a mixture. Both sides are wait-free: no lock, no retry loop.
  - `static_assert(std::atomic<std::uint8_t>::is_always_lock_free)` enforces the lock-free requirement.
- Memory ordering: the writer's release exchange publishes the slot contents to the reader's acquire
  exchange. The reader's release exchange returns its old front slot, and the writer's next acquire
  exchange receives it, so the reader's reads of a slot happen-before the writer reuses it. This is the
  standard triple-buffer hand-off.
- `LOMMEffect::publishMeters()` copies the working levels into the write slot (two `std::array` copies
  of 6 floats each) and calls `publish()`. It runs at the end of `processImpl()` and at the end of
  `changeSampleRate()`, which runs while processing is stopped (the existing comment in
  `changeSampleRate`). It does not allocate, lock, wait or log.
- `LOMMEffect::meterSnapshot()` returns a copy of `m_meters.read()`. It is documented as GUI-thread only:
  the dialog's `paintEvent` is the one reader.
- `plugins/LOMM/LOMMControlDialog.cpp` `paintEvent` takes one
  `const LommMeterLevels levels = m_controls->m_effect->meterSnapshot();` before the drawing loop and
  draws all 12 lines from it.
- The dialog stays a non-friend of the effect, so it cannot read the working levels.
- Removed: the round-1 per-value atomics and `displayIn()`/`displayOut()`. Nothing else called them.
- Unchanged: DSP output, models, saved data and control commands. The working arrays are still the
  audio thread's own, because the stereo-link path reads them back within the sample.
- Concurrency reasoning: local TSan does not run on this box. The argument above is a design argument,
  and the interleaving test below checks it deterministically.

## Regression test

The new file is `tests/src/plugins/LommMeterSnapshotTest.cpp`. Its CMake block copies the
LommSampleRateTest pattern and compiles the real LOMM sources into the test. It is registered in
`tests/fork-sources.txt` and `tests/all-sources.txt`.

The file compiles against both the round-1 layout and the round-2 layout, using SFINAE traits and
`if constexpr`, so the same test runs in the red run.
- `aPaintDuringPublicationSeesOnePeriod` drives the interleaving. A real `processImpl()` period publishes
  period A. Then, for every k in 1..11, the writer is stopped after k of the 12 stores of period B, and
  the paint's read (`meterSnapshot()`, or, on the old layout, the per-value reads the old `paintEvent`
  made) must equal period A exactly. After the publication completes, the paint must show all of period
  B. On round 1 it fails at k = 1.
- `theWriterLappingTheReaderStillShowsOnePeriod` covers exhaustion: three publications with no paint in
  between, after which the paint shows the newest whole period. A partial fill of the slot the reader
  handed back stays invisible.
- `aPeriodPublishesItsFinalMeterLevels` checks the normal path: what is published equals the working
  levels at the end of the period.
- `theSnapshotIsNotTheWorkingState` checks that mid-period writes to the working levels do not reach the
  paint.
- `theRateResetPublishesOneSet` covers reconfiguration: after a sample-rate change, the paint shows the
  reset set.
- `theHandOffIsLockFree` checks that the mailbox exists and that its index atomic is always lock-free.
- The test has no thread, clock or sleep. The interleaving is the writer stopped after k stores.
- The round-1 slots (`theMeterSnapshotIsAtomic` and two siblings) were removed from
  `tests/src/plugins/LommSampleRateTest.cpp`. They asserted the round-1 per-value-atomic layout that
  this round replaces, and the new file covers their two behavioural checks in layout-independent form.
  The 6 pre-existing sample-rate slots are untouched.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-239.r2/logs)

| Step | Command | EXIT |
|---|---|---|
| save and revert fix | `git diff -- plugins/LOMM/LOMM.h plugins/LOMM/LOMM.cpp plugins/LOMM/LOMMControlDialog.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| RED build | `cmake --build build --target LommMeterSnapshotTest LommSampleRateTest lomm -j4 > logs/build-1-red.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R "LommMeterSnapshotTest\|LommSampleRateTest" --output-on-failure > logs/test-1-red.log 2>&1` | 8 |
| re-apply fix | `git apply logs/fix.patch` | 0 |
| GREEN build | `cmake --build build --target LommMeterSnapshotTest LommSampleRateTest lomm zene -j4 > logs/build-2-green.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R "LommMeterSnapshotTest\|LommSampleRateTest" --output-on-failure > logs/test-2-green.log 2>&1` | 0 |
| GREEN verbose | `cd build/tests && ./LommMeterSnapshotTest > logs/test-3-green-verbose.log 2>&1` | 0 |
| Mastering (loads lomm) | `cmake --build build --target MasteringSequenceTest -j4 > logs/build-3-mastering.log 2>&1`, then `cd build/tests && XDG_CACHE_HOME=logs/xdgcache ctest -R '^MasteringSequenceTest$' --output-on-failure > logs/test-4-mastering.log 2>&1` | 0 / 0 |
| gates (before `git add` of the new test) | `python3 .../feature_check.py <worktree> > logs/gates-1.log 2>&1` | 1 |
| gates (after `git add`) | `python3 .../feature_check.py <worktree> > logs/gates-2.log 2>&1` | 0 |

- RED log (`test-1-red.log`):
  - `FAIL! : LommMeterSnapshotTest::aPaintDuringPublicationSeesOnePeriod() 'mixedAt == -1' returned FALSE. (a paint after 1 of 12 stores of the next period drew levels that are not period A's)`
  - `FAIL! : ...theWriterLappingTheReaderStillShowsOnePeriod() Compared values are not the same`
  - `FAIL! : ...theHandOffIsLockFree() 'HasMeterMailbox<lmms::LOMMEffect>::value' returned FALSE`
  - `Totals: 5 passed, 3 failed` and `50% tests passed, 1 tests failed out of 2`. LommSampleRateTest passed.
- GREEN: `test-2-green.log` reports `100% tests passed out of 2`. `test-3-green-verbose.log` reports
  `Totals: 8 passed, 0 failed, 0 skipped`.
- Mastering: `test-4-mastering.log` reports `100% tests passed out of 1`. The writable cache directory is
  needed because the test writes a document template under the cache directory.
- Gates: the first run failed `fork-sources` and `all-sources-reproduce`, because the manifests are
  derived from `git ls-files` and the new test was still untracked. After `git add` of the explicit
  paths, all gates passed (`gates-2.log`).

## Self-check

- Fails without the fix, passes with it: yes. With the round-2 product change reverted
  (`git apply -R logs/fix.patch`), ctest gave EXIT=8, with the 3 slots above failing. With it re-applied
  (`git apply logs/fix.patch`), it gave EXIT=0.
- Deterministic: yes. There is no thread, clock or sleep. The interleaving is injected: the test stores k
  of the 12 levels into the writer's publication area (the mailbox's write slot, or the round-1
  per-value atomics) and then runs the paint's read. The rate is pinned with `setEngineRate`, and the
  period is a fixed 16-frame buffer.
- At the cause and complete: yes. The writers of the published set are `publishMeters()` in
  `processImpl()` and `changeSampleRate()`, the only two places that change the working levels. The one
  reader is `paintEvent`, which takes one snapshot per paint. The fff search for `m_effect` in
  `plugins/LOMM/` finds no other reader of the effect from the dialog. The removed
  `displayIn()`/`displayOut()` had no other caller, and the build of `lomm`, `zene` and both tests
  passed.
- No collateral damage: yes. No model, save field, limit, check or control command changed. The DSP and
  the working arrays are untouched. LommSampleRateTest's 6 sample-rate slots and MasteringSequenceTest
  pass.
- Realtime: the audio thread adds two 24-byte array copies and one lock-free exchange per period. Nothing
  allocates, frees, locks, waits or logs.
- ALREADY-FIXED or FALSE-POSITIVE evidence: not applicable, because the verdict is REAL and FIXED.
- No skips (`QSKIP`/`QEXPECT_FAIL`) were added. The complexity and file-length gates report no new item.
  The new test file has 420 lines.
- GUI: the change is in `plugins/LOMM`, not `src/gui`. There was no GUI-harness run and no screenshot.
- Unverified: no TSan run (it is not available on this box).

Delegation: Sonnet implemented the triple-buffer product change, the new LommMeterSnapshotTest, its
CMake block and the source-list registrations, all to my design, and I reviewed the diff. I added the
writer-laps-reader slot and updated the upstream-modifications reasons. Haiku ran the red/green proof
(revert, the RED and GREEN builds, ctest, the verbose run, MasteringSequenceTest). DeepSeek was not
used this round.

## Other findings

- MasteringSequenceTest fails when the cache directory (`~/.cache`) is read-only, because it writes its
  document template there. This is an environment issue and was not changed here.
- No `Testing/` directory is present in this worktree now (`git status --short` before the commit
  listed only this change's files). Nothing was done about it.
