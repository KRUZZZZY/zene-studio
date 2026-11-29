FIXED

# Cluster new-p9-239: LOMM's GUI read live audio-thread meter values without synchronization

new-p9-239: FIXED

## Verdict: REAL

- Writer (audio thread): `LOMMEffect::processImpl` stored `m_displayIn[j][i]` and
  `m_displayOut[j][i]` once per sample, as plain `float`s (`plugins/LOMM/LOMM.cpp:360-380` before the
  fix, `std::array<std::array<float, 2>, 3>` at `plugins/LOMM/LOMM.h:83-84`).
- Reader (GUI thread): `LOMMControlDialog::paintEvent` read the same fields through friendship
  (`plugins/LOMM/LOMMControlDialog.cpp:177-186` before the fix). The dialog repaints on the GUI
  thread while the effect processes, so a non-atomic write and a non-atomic read of the same object
  can run at the same time. That is a data race, which is undefined behaviour under the C++ memory model.
- The dialog read nothing else from the effect (fff search for `m_effect` in `plugins/LOMM/`: only
  these four lines, plus the controls' own pointer at `LOMMControls.h:71` and `LOMMControls.cpp:36`).

## Fix

- `plugins/LOMM/LOMM.h`: adds `m_publishedIn` and `m_publishedOut` (`std::array<std::array<std::atomic<float>, 2>, 3>`),
  guarded by `static_assert(std::atomic<float>::is_always_lock_free)`. Adds public
  `displayIn(band, channel)` and `displayOut(band, channel)`, which are relaxed loads. Removes
  `friend class gui::LOMMControlDialog`, so the compiler stops the dialog from reading the working
  levels again.
- `plugins/LOMM/LOMM.cpp`: `publishMeters()` makes 12 relaxed stores of the working levels into the
  snapshot. It is called at the end of `processImpl()`, just before the only `return`, and at the end of
  `changeSampleRate()`, after the reset. It does not allocate, lock, wait or log.
- `plugins/LOMM/LOMMControlDialog.cpp`: `paintEvent` reads `displayIn()` and `displayOut()`.
- The audio thread keeps its own working arrays, because the stereo-link path reads them back within
  the sample (`LOMM.cpp:375,380`). DSP output and saved data do not change: no model, no save field and
  no control command was touched.
- Relaxed ordering is enough: each level is drawn on its own, and nothing else is published with it. A
  repaint can combine levels from two adjacent periods. For a meter that is harmless, and it is the
  same approach the Compressor visualizer fix (cluster new-p15-300) took. The values are now published
  once per period instead of once per sample. That is the finest granularity the dialog's repaint can
  observe.
- Concurrency reasoning: local TSan does not run on this box. The absence of the race is argued from
  the types: every value the two threads share is now a lock-free `std::atomic<float>`.

## Regression test

Three slots were added to `tests/src/plugins/LommSampleRateTest.cpp`. That binary already compiles
the LOMM sources. The detection is SFINAE-based, so it compiles against the old header too.
- `theMeterSnapshotIsAtomic`: the snapshot elements are lock-free `std::atomic<float>`, and the accessors exist.
- `aPeriodPublishesItsFinalMeterLevels`: after a real `processImpl()` period, all 12 published levels
  equal the working levels at the end of the period. A sanity check first confirms that the period
  moved the levels off their reset value.
- `theSnapshotIsNotTheWorkingState`: a mid-period write to the working levels does not change what the
  dialog reads.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-239.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| save and revert fix | `git diff -- plugins/LOMM/LOMM.h plugins/LOMM/LOMM.cpp plugins/LOMM/LOMMControlDialog.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| RED build | `cmake --build build --target LommSampleRateTest lomm -j4 > logs/build-1-red.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R LommSampleRateTest --output-on-failure > logs/test-1-red.log 2>&1` | 8 |
| re-apply fix | `git apply logs/fix.patch` | 0 |
| GREEN build | `cmake --build build --target LommSampleRateTest lomm zene -j4 > logs/build-2-green.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R LommSampleRateTest --output-on-failure > logs/test-2-green.log 2>&1` | 0 |
| family | `cd build/tests && ctest -R "Lomm\|LOMM\|Mastering" --output-on-failure > logs/test-3-family.log 2>&1` | 8 (see below) |
| Mastering (loads the lomm module) | `cmake --build build --target MasteringSequenceTest -j4`, then `cd build/tests && XDG_CACHE_HOME=logs/xdgcache ctest -R '^MasteringSequenceTest$' --output-on-failure > logs/test-4-mastering.log 2>&1` | 0 / 0 |
| gates | `python3 .../feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 |

- RED log (`test-1-red.log`): `FAIL! : LommSampleRateTest::theMeterSnapshotIsAtomic()`,
  `FAIL! : ...aPeriodPublishesItsFinalMeterLevels() Compared values are not the same`, and
  `FAIL! : ...theSnapshotIsNotTheWorkingState()`. `Totals: 6 passed, 3 failed`. The 6 existing slots still pass.
- GREEN log (`test-2-green.log`): `100% tests passed out of 1`.
- Family run (`test-3-family.log`): `50% tests passed, 6 tests failed out of 12`. All 6 failures are
  `Not Run`, because the Mastering* test executables had not been built in this tree (MasteringTest,
  MasteringTestSourceMix, MasteringUndoFailureTest, MasteringSequenceTest, MasteringReleaseGuiTest,
  MasteringChoicesGuiTest). LommSampleRateTest and the ControlMastering* tests passed.
  MasteringSequenceTest depends on the `lomm` target, so I built it and ran it separately: it passed
  (`test-4-mastering.log`: `100% tests passed out of 1`). The other five were not built or run.
- Gates (`gates-1.log`): fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity and file-length all PASS. `RESULT: PASS`.

## Self-check

- Fails without the fix, passes with it: yes. With the product change reverted (`git apply -R logs/fix.patch`),
  `ctest -R LommSampleRateTest` gave EXIT=8, with the 3 new slots FAIL (`test-1-red.log`). With it
  re-applied (`git apply logs/fix.patch`) it gave EXIT=0 (`test-2-green.log`).
- Deterministic: yes. There is no thread, clock or sleep. One real `processImpl()` period runs on a
  fixed 16-frame buffer at a pinned 48 kHz rate (`setEngineRate`). The test then compares the
  published and working levels by value. The "mid-period write" is a direct store to the working array,
  which injects the audio thread's write without running a second thread. The race itself is ruled out
  by the types (`std::atomic<float>`, lock-free), not by timing.
- At the cause and complete: yes. See "Callers and siblings" below.
- No collateral damage: yes. No saved field, model, limit or check was added or changed. DSP output is
  unchanged: the working arrays and the per-sample math are untouched. The 6 existing
  LommSampleRateTest slots pass, and MasteringSequenceTest passes.
- ALREADY-FIXED or FALSE-POSITIVE evidence: not applicable, because the verdict is REAL and FIXED.
- Realtime: the only new audio-thread code is `publishMeters()`, 12 relaxed atomic stores per period
  on a lock-free type (enforced by `static_assert`). Nothing new allocates, locks, waits or logs.
- Undo, commands and saved data: nothing changed. No control command, model or save field was touched.
- Callers and siblings: `m_displayIn`/`m_displayOut` are written only in `LOMM.cpp` (`changeSampleRate`
  and `processImpl`, both of which now publish) and read cross-thread only by `paintEvent` (now via the
  snapshot). Dropping the friend declaration makes any future direct read a compile error.
- Registration: the three changed inherited files are listed in `tests/upstream-modifications.txt`
  with reasons. No new product file was added.
- No skips: the new slots use no `QSKIP` or `QEXPECT_FAIL`. The helper functions stay well under CCN
  10 (the complexity gate passed: "no new item in your files").
- GUI: the change is in `plugins/LOMM`, not `src/gui`. There was no GUI-harness run and no screenshot.
- Unverified: no TSan run (it is not available on this box), and five Mastering GUI and CLI tests were
  not built.

Delegation: Haiku ran the fix.patch revert, the RED and GREEN builds, the LommSampleRateTest runs and
the family ctest. DeepSeek built MasteringSequenceTest. Its sandbox could not write to the log folder
or to `~/.cache`, so I reran that test myself with a writable cache directory. Sonnet was unavailable,
so I wrote the fix and the test myself.

## Other findings

- In a sandbox where `~/.cache` is read-only, MasteringSequenceTest fails because it writes its
  document template there. This is an environment issue, not a code issue, and it was not changed here.
