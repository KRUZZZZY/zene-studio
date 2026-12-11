FIXED

# Cluster new-p21-163: FileDataHolder move assignment drops the held handle

## Verdict

REAL. `FileDataHolder::operator=(FileDataHolder&&)` overwrote `this->data` without releasing the
handle it already held.

Before the fix (`plugins/SfzPlayer/sfizz/src/sfizz/FilePool.h:134-140`) the body was

```cpp
FileDataHolder& operator=(FileDataHolder&& other)
{
    this->data = other.data;   // the old this->data is dropped here
    other.data = nullptr;
    return *this;
}
```

The holder's contract is a reader reference on `FileData::readerCount`: the constructor from
`FileData*` increments it (`FilePool.h:146`), `reset()` decrements it and stamps
`lastViewerLeftAt` (`FilePool.h:148-156`), and `~FileDataHolder` releases it through `reset()`
(`FilePool.h:157-161`). Move assignment was the one mutating entry point that bypassed `reset()`,
so the count of the previously held file stayed incremented forever. That count is exactly what
`FilePool::garbageJob` tests before it may drop a streamed file's buffer
(`plugins/SfzPlayer/sfizz/src/sfizz/FilePool.cpp:677-678`, `if (data.readerCount != 0) return
false;`), so a leaked reference pins that `FileData::fileData` buffer for the lifetime of the
pool. The dropped pointer itself is never freed (the maps own the `FileData`), so the damage is the
stuck count, not a use-after-free: the "dangling" half of the finding is not what happens. The
`ASSERT(!data || data->readerCount > 0)` / `ASSERT(other.readerCount == 0)` invariants in
`FilePool.h:100` and `FilePool.h:159` are also defeated because they are compiled out of release
builds.

The call site that makes this reachable is `plugins/SfzPlayer/sfizz/src/sfizz/Voice.cpp:481`,
`impl.currentPromise_ = filePool.getFilePromise(region.sampleId);` — a move assignment onto a
member that outlives a note. `Synth::Impl::startVoice` resets the selected voice first
(`Synth.cpp:1313` -> `Voice::reset()` -> `Voice.cpp:1706 impl.currentPromise_.reset()`), so on
today's paths the target is usually empty and the bug is latent; the type still offers the
operator to every holder, and any holder that is assigned twice leaks a reference. Calling
`reset()` first is correct in both the empty and the non-empty case and is also safe under
self-move (`reset()` clears the pointer before it is re-read from `other`, which is `this`, so the
count is decremented exactly once).

Siblings checked and left unchanged:

- move constructor (`FilePool.h:129-133`): its target is a fresh object whose `data` is
  `nullptr` from the NSDMI at `FilePool.h:166`, so there is nothing to release; adding `reset()`
  there would be dead code.
- `FileDataHolder(FileData*)` (`FilePool.h:141`), `reset()` (`FilePool.h:148`) and the destructor:
  unchanged, and the destructor already released through `reset()`.
- the only assignment caller, `Voice.cpp:481`, needs no change: it becomes correct by the type no
  longer losing the reference.

## Fix

`plugins/SfzPlayer/sfizz/src/sfizz/FilePool.h:134-140` — one line, `reset();` before the pointer
is taken over:

```cpp
FileDataHolder& operator=(FileDataHolder&& other)
{
    reset();
    this->data = other.data;
    other.data = nullptr;
    return *this;
}
```

No allocation, no lock, no wait and no logging is added. `reset()` performs one atomic decrement
and one clock sample, which are the operations the destructor already performs; the operator runs
in `Voice::Impl::startVoice` on the audio thread and stays allocation-free like the code around
it.

## Regression test

`tests/src/plugins/SfzFilePoolTest.cpp` (existing sfizz file-pool test binary):

- `moveAssignmentReleasesPreviouslyHeldHandle` (`:176`) — the failure path: a holder of
  `first.wav` is move-assigned from a holder of `second.wav`; the old file's `readerCount` must
  return to 0, the new file keeps 1, the source is empty, and the new file's count returns to 0
  when the holder dies.
- `moveAssignmentFromEmptyHolderReleasesPreviouslyHeldHandle` (`:202`) — the normal/empty-source
  path: assigning an empty holder onto a held one must release the held file.

Both use the `FilePoolTestAccess` friend already in the header/`tests/.../SfzFilePoolTest.cpp:25`
to map two `FileData` objects into the pool, so no file I/O, no sleeping, no wall clock and no
thread timing is involved; the seam is the reader count itself. `FilePoolTestAccess::addMappedFile`
gained a name parameter (`:27`) and the old signature now forwards to it (`:33`), so the existing
`clearDrainsQueuedFilePointers` case is untouched.

Test matrix:

- normal path: move-assign from an empty holder (`:202`); move-assign a real handle over a real
  handle and read both counts (`:176`).
- failure path (the bug): the old file's count stuck at 1 without the fix — see the RED run.
- exhaustion: not applicable; `FileDataHolder` has no capacity and no queue, only one pointer.
- reconfiguration: `FilePool::clear()` and `setRamLoading()` do not use this operator; their
  existing regressions in the same binary (`clearDrainsQueuedFilePointers`,
  `clearWaitsForLoadingJobsBeforeFreeingFileData`) still pass.
- audio thread: see the allocation note above; `SfzRenderThreadGate` still passes.
- platforms: header-only change in portable C++, no new source file, no platform API. Rebuilt
  `sfzplayer_sfizz`, `sfzplayer`, `zene` and every test target that includes the header.

Nothing is skipped: no `QSKIP`, `QEXPECT_FAIL` or equivalent was added.

## RED (before the fix), logs in the run log folder

```
cmake --build build --target SfzFilePoolTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R SfzFilePoolTest --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$?
EXIT=8
```

`test-1-red.log`:

```
FAIL!  : SfzFilePoolTest::moveAssignmentReleasesPreviouslyHeldHandle() Compared values are not the same
   Actual   (first->readerCount.load()): 1
   Expected (0)                        : 0
   Loc: [../../tests/src/plugins/SfzFilePoolTest.cpp(195)]
FAIL!  : SfzFilePoolTest::moveAssignmentFromEmptyHolderReleasesPreviouslyHeldHandle() Compared values are not the same
   Actual   (first->readerCount.load()): 1
   Expected (0)                        : 0
   Loc: [../../tests/src/plugins/SfzFilePoolTest.cpp(215)]
Totals: 6 passed, 2 failed, 0 skipped, 0 blacklisted, 13ms
```

## GREEN (with the fix), and the header's other targets rebuilt

```
cmake --build build --target zene sfzplayer sfzplayer_sfizz SfzFilePoolTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R SfzFilePoolTest --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$?
EXIT=8      # SfzFilePoolTest itself Passed; the -R Sfz family also matched unbuilt siblings
cmake --build build --target SfzPlayerTest SfzPlayerRealtimeTest SfzEffectBusViewTest \
  SfzDistoBuffersTest SfzSimdHelperAlignmentTest SfzEQPoolExhaustionTest \
  SfzFlexEnvelopeZeroStageTest SfzGateStereoLinkTest SfzCompressorStereoLinkTest \
  SfzFilterEqDescriptionTest -j4 > .../logs/build-3-sibling-sfz-tests.log 2>&1; echo EXIT=$?
EXIT=0
cmake --build build --target SfzSimdGainAVXTest -j4 > .../logs/build-4-simd-avx.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R Sfz --output-on-failure > .../logs/test-4-sfz-family-full.log 2>&1; echo EXIT=$?
EXIT=0
```

`test-4-sfz-family-full.log`: `100% tests passed out of 13` — SfzPlayerTest, SfzPlayerRealtimeTest,
SfzFilePoolTest, SfzEffectBusViewTest, SfzDistoBuffersTest, SfzSimdHelperAlignmentTest,
SfzEQPoolExhaustionTest, SfzFlexEnvelopeZeroStageTest, SfzGateStereoLinkTest,
SfzCompressorStereoLinkTest, SfzFilterEqDescriptionTest, SfzSimdGainAVXTest and
SfzRenderThreadGate all `Passed`.

## 4b proof: the test fails without the product change

```
git diff -- plugins/SfzPlayer/sfizz/src/sfizz/FilePool.h > .../logs/fix.patch; echo $?
0
git apply -R .../logs/fix.patch; echo $?
0
cmake --build build --target SfzFilePoolTest -j4 > .../logs/build-5-reverted.log 2>&1; echo EXIT=$?
EXIT=0        # rebuilt FilePool.cpp, Synth.cpp, Voice.cpp, ... and the test binary
cd build/tests && ctest -R SfzFilePoolTest --output-on-failure > .../logs/test-5-red-without-fix.log 2>&1; echo EXIT=$?
EXIT=8
git apply .../logs/fix.patch; echo $?
0
cmake --build build --target SfzFilePoolTest -j4 > .../logs/build-6-reapplied.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R SfzFilePoolTest --output-on-failure > .../logs/test-6-green-with-fix.log 2>&1; echo EXIT=$?
EXIT=0
```

`test-5-red-without-fix.log` shows the two new cases at `1` vs `0` again; `build-5-reverted.log`
and `build-6-reapplied.log` each contain `Building CXX object
plugins/SfzPlayer/CMakeFiles/sfzplayer_sfizz.dir/sfizz/src/sfizz/*.cpp.o` plus
`tests/CMakeFiles/SfzFilePoolTest.dir/src/plugins/SfzFilePoolTest.cpp.o`, so the binary really was
rebuilt on both sides of the revert. `cmake --build build --target zene sfzplayer -j4 >
.../logs/build-7-zene-reapplied.log 2>&1; echo EXIT=$?` → `EXIT=0` puts the application and the
plugin back on the fixed header.

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-163 \
  > .../logs/gates-1.log 2>&1; echo EXIT=$?
EXIT=0
```

```
feature-check kads-new-p21-163 (base 34b5e30a2, 3 changed files; ...)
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

## Registration

- `plugins/SfzPlayer/sfizz/src/sfizz/FilePool.h` was already registered in
  `tests/upstream-modifications.txt`; its reason line now names this cluster and the regression
  file.
- No new product file and no new test file, so `tests/fork-sources.txt` and
  `tests/all-sources.txt` are unchanged (`tests/src/plugins/SfzFilePoolTest.cpp` was already
  listed in both).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `test-5-red-without-fix.log`, `ctest` EXIT=8, both new cases `Actual 1 / Expected 0`.
  With the fix: `test-6-green-with-fix.log`, `ctest` EXIT=0. The same RED appears in the initial
  `test-1-red.log` (EXIT=8) written before the product file was touched.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It drives
  `FileDataHolder` directly through the `FilePoolTestAccess` friend that maps two `FileData`
  objects into `FilePool::preloadedFiles` and then reads `FileData::readerCount`, an atomic
  counter that changes only inside the holder's constructor/`reset()`. No thread, timer or file
  is involved; the pool's background threads are idle and are joined at the end of the test.
- **The fix is at the cause and complete: every caller and sibling checked.** Callers of the
  operator: `Voice.cpp:481` (unchanged, fixed by the type). Siblings: move constructor (fresh
  target, `data` null from `FilePool.h:166`), `FileDataHolder(FileData*)`, `reset()`, destructor —
  all already release or increment correctly and are unchanged. Details above.
- **No collateral damage.** The change is confined to one operator body in a header; saved
  projects, SFZ files and the sample-loading code paths are untouched. No limit or check was
  added, so no caller can be newly rejected. `clear()`/`setRamLoading()` behaviour is unchanged
  and their regressions pass in the same binary; the whole Sfz family (13 tests, including
  SfzPlayerTest and the render-thread gate) passes.
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so the file:line evidence rule for
  those verdicts does not apply; the defect site and its consequences are cited at the top
  (`FilePool.h:134-140`, `FilePool.h:148-156`, `FilePool.cpp:677-678`, `Voice.cpp:481`).
- **Nothing skipped or weakened.** No test, gate, baseline or ratchet was modified; the new cases
  contain no skip. The only test-file edit besides the two cases is the name parameter on
  `FilePoolTestAccess::addMappedFile`, whose old signature forwards to it.

## Other findings

None observed in this scope.
