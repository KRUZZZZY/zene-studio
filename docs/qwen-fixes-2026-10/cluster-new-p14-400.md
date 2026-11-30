FIXED

# Cluster new-p14-400: a throwing element move during range insertion leaves live objects outside the vector's size

new-p14-400: FIXED

## The finding

BUG 5: `include/ArrayVector.h:~287` (`insert(It, It)`), "The method constructs inserted objects after the old end, then
calls `std::rotate` outside its cleanup handler. If rotation throws, `m_size` remains unchanged and those objects are
never destroyed; later insertion can construct over live objects. The fill-insert overload has the same pattern."

## Verdict: REAL, now FIXED

On the branch as found (base 34b5e30a2), both range-insert overloads constructed the new tail and then rotated it into
place *after* their cleanup handler had already gone out of scope:

- `include/ArrayVector.h:262-271` (fill insert, pre-fix): `std::uninitialized_fill_n(end(), count, value)` then
  `std::rotate(mutPos, end(), newEnd)` with no handler at all, then `m_size += count`. A throw from the rotation left
  `count` constructed objects past `end()` and `m_size` unchanged.
- `include/ArrayVector.h:273-293` (input-range insert, pre-fix): the `try` block ended after the construction loop; its
  `catch (...) { std::destroy(end(), end() + inserted); throw; }` covered only construction. `std::rotate` sat outside,
  followed by `m_size += inserted`.

`std::rotate` moves elements (`std::swap`/move assignment on every implementation); a `T` whose move throws therefore
reaches this path with the tail already constructed. `~ArrayVector` destroys only `[begin(), end())`
(`include/ArrayVector.h:127`), so the tail objects are never destroyed: they stay live, and the next `emplace_back` /
`insert` calls `std::construct_at(end(), ...)` on them (`include/ArrayVector.h:327`), constructing over live objects.

The intended contract is that of `std::vector`'s basic guarantee: after an exception the container is still valid and
owns every object it holds. The old code broke that.

## The fix (cause, not symptom)

`include/ArrayVector.h:262-279` (fill insert): keep `std::uninitialized_fill_n` outside the handler because the standard
already destroys what it constructed when it throws; wrap the rotation in a handler that destroys the fully constructed
tail `[end(), newEnd)` and rethrows before `m_size` changes.

`include/ArrayVector.h:281-300` (input-range insert): the rotation moved *inside* the existing handler, so the same
handler that cleans up a throwing construction also cleans up a throwing rotation; `m_size += inserted` now runs only
after both steps succeeded.

Siblings checked, deliberately unchanged:

- `emplace` (`include/ArrayVector.h:297-305`) calls `emplace_back` first, which already advanced `m_size`
  (`include/ArrayVector.h:323-330`), so its `std::rotate` can never leave a live object outside the size. No defect of
  this class, no edit.
- `insert(pos, const T&)`, `insert(pos, T&&)` delegate to `emplace`; `insert(pos, initializer_list)`
  (`include/ArrayVector.h:259-260`, `:295`) delegates to the fixed input-range overload, so both inherited the fix.
- Callers in the product: `ArrayVector` is used by `include/AudioBuffer.h:421` (`m_groups`, filled through
  `emplace_back`, `src/core/AudioBuffer.cpp:286`) and `plugins/Sf2Player/Sf2Player.h:192` (`fluidVoices`, filled through
  `emplace_back`, `plugins/Sf2Player/Sf2Player.cpp:1073`). No product caller of `insert` exists today, so nothing must be
  adapted; the fix restores the header's own contract for every future caller.
- No new allocation, lock, log or wait on any path: the non-throwing path gained a try/catch and one `m_size` update
  moved; `std::destroy` runs only on the exception path. Nothing on the audio thread changes.

## Test matrix

| path | case | test |
|---|---|---|
| normal | fill and range insertion into a healthy type still produce the expected sequence | `insertFillValueTest`, `insertRangeTest`, `insertInitializerListTest`, `insertValueTest` (existing) |
| failure | throwing move during the rotation after fill insertion | `throwingMoveDuringFillInsertTest` (new) |
| failure | throwing move during the rotation after input-range insertion | `throwingMoveDuringInputRangeInsertTest` (new) |
| failure reuse | a later insertion after that failure must not construct over the leaked objects | `reuseAfterThrowingMoveTest` (new) |
| exhaustion | insertion past capacity still throws `std::length_error` and leaves the vector intact | `oversizedFillInsertTest`, `oversizedInputRangeInsertTest`, `oversizedInitializerListConstructorTest` (existing, still pass) |
| reconfiguration | none: the container has a compile-time capacity `N` and no reconfiguration path | n/a |
| audio thread | no allocation/lock/log/wait added; handler is entered only on a throw | reasoned above, covered by `AudioBufferTest`, `RoutingGraphLiveTest`, `Sf2PlayerRealtimeTest` |
| platform build | header only, standard `<algorithm>`/`<memory>`/`<stdexcept>` already included; no Qt, no Qt6-only API | `zene`, `sf2player`, `receiver`, `vocoder` builds |

The new tests use a `ThrowingMove` type (`tests/src/core/ArrayVectorTest.cpp:102-125`) whose move constructor and move
assignment throw on demand and which counts live objects (`alive`). No sleep, no wall clock, no timing: the failure is
injected by setting `ThrowingMove::throwOnMove`, and the assertion is the live-object count, which is deterministic.

## Commands and results (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-400.r1/logs`)

Baseline before any edit:

```
cmake --build build --target ArrayVectorTest -j4                 -> EXIT=0   (build-1-baseline.log)
cd build/tests && ctest -R ArrayVectorTest --output-on-failure  -> EXIT=0   (test-0-baseline.log)
```

RED, test added and product code untouched:

```
cmake --build build --target ArrayVectorTest -j4                 -> EXIT=0   (build-2-red.log)
cd build/tests && ctest -R ArrayVectorTest --output-on-failure  -> EXIT=8   (test-1-red.log)
FAIL!  : ArrayVectorTest::throwingMoveDuringFillInsertTest()  Actual (ThrowingMove::alive): 4  Expected: 2
FAIL!  : ArrayVectorTest::throwingMoveDuringInputRangeInsertTest()  Actual: 6  Expected: 4
FAIL!  : ArrayVectorTest::reuseAfterThrowingMoveTest()  Actual: 7  Expected: 5
```

GREEN, with the fix:

```
cmake --build build --target ArrayVectorTest -j4                 -> EXIT=0   (build-3-green.log)
cd build/tests && ctest -R ArrayVectorTest --output-on-failure  -> EXIT=0   (test-2-green.log)
```

Step 4b, final product files (patch captured from `git diff -- include/ArrayVector.h`, cycle recorded in
`proof-cycle.log`):

```
git diff -- include/ArrayVector.h > .../logs/fix.patch   -> DIFF_EXIT=0
git apply -R .../logs/fix.patch                          -> REVERT_EXIT=0
cmake --build build --target ArrayVectorTest -j4         -> BUILD_REVERTED_EXIT=0   (build-10-proof-revert.log)
cd build/tests && ctest -R ArrayVectorTest --output-on-failure -> TEST_REVERTED_EXIT=8  (test-7-proof-red.log)
git apply .../logs/fix.patch                             -> REAPPLY_EXIT=0
cmake --build build --target ArrayVectorTest -j4         -> BUILD_REAPPLIED_EXIT=0  (build-11-proof-reapply.log)
cd build/tests && ctest -R ArrayVectorTest --output-on-failure -> TEST_REAPPLIED_EXIT=0  (test-8-proof-green.log)
cmake --build build --target zene -j4                    -> BUILD_ZENE_EXIT=0       (build-12-zene-final.log)
```

The reverted run fails with the three new slots only (all pre-existing slots still pass in `test-7-proof-red.log`).

Every target that includes the changed header was rebuilt after the final edit (only `ArrayVector.h` includers
recompiled; `build/src/CMakeFiles/lmmsobjs.dir/core/AudioBuffer.cpp.o` is newer than the header and `build/zene` links
it):

```
cmake --build build --target zene -j4                    -> EXIT=0  (build-12-zene-final.log)
for t in sf2player receiver vocoder AudioBufferTest RackTest SidechainInputsTest ReceiverEffectTest \
         RoutingGraphLiveTest RoutingGraphScheduleTest PatcherCommandsTest AudioPluginTest; do
    cmake --build build --target $t -j4; done            -> EXIT=$t=0 for every one  (build-8-includers.log)
cmake --build build --target WasmSandboxTest -j4         -> EXIT=2
   make: *** No rule to make target 'WasmSandboxTest'.  Stop.   (target absent from this configured tree; see Other findings)
cmake --build build --target Sf2PlayerRealtimeTest -j4   -> EXIT=0  (build-9-sf2.log)
```

Family run from the build test directory, final tree:

```
cd build/tests && ctest -R "^(ArrayVectorTest|AudioBufferTest|RackTest|SidechainInputsTest|ReceiverEffectTest|RoutingGraphLiveTest|RoutingGraphScheduleTest|PatcherCommandsTest|AudioPluginTest|Sf2PlayerRealtimeTest)$" --output-on-failure
                                                         -> EXIT=0, 10/10 passed  (test-9-final-family.log)
```

Refused command (recorded, not a failure of the change): `cmake --build build -j4` was refused by the build guard with
`bunny-guard: build a named target` and `EXIT=97` (`build-6-all-targets.log`); named targets were built instead.

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>  -> EXIT=0  (gates-2.log)
  PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
       doc-figures, complexity (no new item in your files), file-length (no new item in your files)
  RESULT: PASS
```

## Collateral-damage checks

- Saved data and old projects: untouched. The change only affects what happens when a `T` move throws during `insert`;
  no format, serialisation, ID, limit or validation code is touched.
- No limit or check added, so no other caller can be newly rejected: `checkAdditionalSize` and the in-loop capacity
  test are unchanged, and the same `std::length_error` is thrown from the same places.
- Undo and commands: no command, no handler and no `ControlCommandsSnapshot` entry changed. Undo behaviour is
  unaffected.
- Realtime: the changed header is included by `AudioBuffer.h`; the new handler runs only on an exception. No
  allocation, free, lock, wait or log was added to the non-throwing path.

## Self-check

Answers to the five ASK items from `submit_check.py` (`submit-1.log`), in order:

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Proven twice.
   First: `test-1-red.log` EXIT=8 (test added, product untouched) → `test-2-green.log` EXIT=0 (fix applied). Final,
   against the committed product files: `proof-cycle.log` records `REVERT_EXIT=0`, `BUILD_REVERTED_EXIT=0`,
   `TEST_REVERTED_EXIT=8` (`test-7-proof-red.log`), then `REAPPLY_EXIT=0`, `BUILD_REAPPLIED_EXIT=0`,
   `TEST_REAPPLIED_EXIT=0` (`test-8-proof-green.log`). In the red run exactly the three new slots fail with
   `Actual (ThrowingMove::alive): 4 / 6 / 7` against `Expected: 2 / 4 / 5`; every pre-existing slot still passes.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is `ThrowingMove::throwOnMove`
   (`tests/src/core/ArrayVectorTest.cpp:102-125`), a static flag set for exactly the duration of the call under test; the
   failure is injected at the next move, not timed. The assertion is `ThrowingMove::alive`, a count of constructor minus
   destructor calls, and every expectation is an exact integer (`2`, `4`, `5`, `0`). No sleep, no clock, no thread, no
   random, no iteration over a container of unknown order.
3. **The fix is at the cause and complete; every caller and sibling was checked.** The cause is "rotation runs after the
   handler"; the rotation of both overloads is now covered by the destruction of `[end(), end() + inserted)` /
   `[end(), newEnd)` and `m_size` is only advanced after it, `include/ArrayVector.h:262-300`. Siblings:
   `emplace`/`emplace_back` (`:297-305`, `:323-330`) already advance `m_size` before rotating, so they cannot leak and
   were left alone; the delegating `insert` overloads (`:259-260`, `:295`) route through the two fixed functions and
   inherited the fix. Callers: `include/AudioBuffer.h:421` (`m_groups`, only `emplace_back`, `src/core/AudioBuffer.cpp:286`)
   and `plugins/Sf2Player/Sf2Player.h:192` (`fluidVoices`, only `emplace_back`,
   `plugins/Sf2Player/Sf2Player.cpp:1073`); no product caller of `insert` exists, so none needed adapting. All includers
   of the header were rebuilt (`build-8-includers.log`, `build-9-sf2.log`, `build-12-zene-final.log`, all EXIT=0) and
   their ctests pass (`test-9-final-family.log`, EXIT=0, 10/10).
4. **No collateral damage; old data still loads and no limit or check hits other callers.** The change touches only the
   exception path of `insert`; no serialisation, project format, schema, ID, capacity or validation code was edited, so
   saved projects and their data load exactly as before. No limit or check was added: `checkAdditionalSize`
   (`include/ArrayVector.h:264`) and the in-loop `inserted == N - m_size` test (`:289`) are unchanged and still throw the
   same `std::length_error` from the same places, which the existing oversized-insert tests still verify. Undo is
   untouched (no command, handler or `ControlCommandsSnapshot` entry changed), and the non-throwing path adds no
   allocation, free, lock, wait or log. Behaviour outside the throw is identical: `insertFillValueTest`,
   `insertRangeTest`, `insertInitializerListTest`, `insertValueTest` pass unchanged.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED because the pre-fix code at
   `include/ArrayVector.h:262-271` and `:273-293` is the code the finding describes (rotation outside the handler) and the
   red run shows the leak it predicts (`test-7-proof-red.log`). The code lines quoted above are the evidence for REAL.

Additional gates:

- Any skip added? None. No `QSKIP`, `QEXPECT_FAIL` or disabled test was introduced; the diff on the test file adds only
  the `ThrowingMove` helper and the three slots.
- Registration: `tests/upstream-modifications.txt` gained one line for `include/ArrayVector.h` and one for
  `tests/src/core/ArrayVectorTest.cpp`, both naming cluster new-p14-400, and the file still ends with a newline.
- Complexity and file length: `feature_check.py` reports "no new item in your files" for both gates.

## Other findings

- `cmake --build build -j4` (a full build) is refused in this lane (`EXIT=97`, build-6-all-targets.log); named targets are
  the supported route, so the includer list above was rebuilt target by target.
- `WasmSandboxTest` exists in `tests/` sources and includes `AudioBuffer.h`, but is not configured as a target in this
  build tree (`make: *** No rule to make target 'WasmSandboxTest'`, EXIT=2). It was not built or run; unrelated to this
  change and not fixed here.
- `ArrayVector::swap`, `ArrayVector::operator=` and `erase` move elements without a rollback path; a throwing move
  leaves an element moved-from but keeps `m_size` correct, so no object is left outside the size. Not the reported
  defect, left as is.
