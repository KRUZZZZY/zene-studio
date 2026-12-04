FIXED

# cluster new-p10-287 — Empty `toAbsolute()` input leaves the error result stale

## Verdict

REAL, and fixed at the cause. `lmms::PathUtil::toAbsolute()` returns through an
early exit for an empty input without writing its optional `bool* error`
out-parameter.

## Evidence (before the fix)

`src/core/PathUtil.cpp:169-172` on this branch:

```cpp
QString toAbsolute(const QString& input, bool* error /* = nullptr*/)
{
    if (input.isEmpty()) { return input; }   // <- no write to *error
```

The header states the contract the flag carries — `include/PathUtil.h:61-63`:

```cpp
//! Make this path absolute. If a pointer to boolean is given
//! it will indicate whether the path was converted successfully
QString LMMS_EXPORT toAbsolute(const QString& input, bool* error = nullptr);
```

Every other return in the function writes it: the absolute-path branch at
`src/core/PathUtil.cpp:184-188` sets `*error = false`, and the resolving branch
gets it from `baseLocation()`, which writes `*error = false` at its own entry
(`src/core/PathUtil.cpp:18-19`) and `true` only for an unresolvable
`Base::LocalDir` (`src/core/PathUtil.cpp:49-62`, the write at line 60). The empty return was the only
exit that left the caller's value in place, so the documented "indicate whether
the path was converted" could report the caller's stale `true`.

The empty-input *result* is already pinned by an existing case,
`tests/src/core/RelativePathsTest.cpp:62-67` ("Empty paths should stay empty":
`toAbsolute("") == ""`), so an empty input is a documented no-op, not a
resolution failure — hence the flag is cleared, matching
`baseLocation()`'s stated invariant "error is false unless something goes wrong".

## Fix

`src/core/PathUtil.cpp:171-178`:

```cpp
    // An empty path has nothing to resolve and stays empty, so the call is not a
    // failure. Clear the flag like every other return does, so a caller's stale
    // value is never reported as this call's outcome.
    if (input.isEmpty())
    {
        if (error) { *error = false; }
        return input;
    }
```

Only the empty branch changed. Non-empty inputs take exactly the same path as
before (the resolving branch overwrites the flag through `baseLocation()`, so
the added clear is not observable there).

## Completeness — callers and siblings

- Out-parameter family in `src/core/PathUtil.cpp`: `baseLocation()` (writes at
  entry, line 19), `baseQDir()` (writes `false` for `Base::Absolute`, otherwise
  delegates to `baseLocation()`), `toAbsolute()` (now every return writes it).
  `relativeOrAbsolute()`, `toShortestRelative()`, `oldRelativeUpgrade()`,
  `stripPrefix()`, `cleanName()` and `basePrefix()` take no error pointer.
- `relativeOrAbsolute()` declares `bool error;` uninitialised
  (`src/core/PathUtil.cpp:206`) but passes it to `baseQDir()`, which always
  writes it before the read at `src/core/PathUtil.cpp:210`; the
  `Base::Absolute` case returns before the read. Not part of this bug, left
  unchanged.
- Product callers: no in-tree product caller passes the error pointer today —
  `src/core/ConfigManager.cpp:634,639`, `src/core/ControlCommandsLibraryClips.cpp:406`,
  `src/gui/clips/SampleClipView.cpp:106`, `src/gui/modals/FileDialog.cpp:150`,
  `src/gui/tracks/SampleTrackView.cpp:242`. The flag is an API contract, so the
  regression test is its consumer. The only test-side caller,
  `RelativePathsTest::UnmatchedRelativePathsBecomeAbsolute`, still passes and
  still observes `false` on the resolving path.

## Regression tests

`tests/src/core/RelativePathsTest.cpp`:

- `EmptyPathClearsTheErrorFlag()` (lines 70-90) — the reported case: `error` is
  `true` before the call, `toAbsolute("", &error)` returns `""` and the flag is
  `false`; repeated with a stale `false`, and with the defaulted (null) pointer.
- `UnresolvableLocalBaseStillSetsTheErrorFlag()` (lines 92-104) — the failure
  path still reports `true` (`local:` with no project open; the test asserts
  `Engine::getSong() == nullptr` as its precondition, so it cannot silently
  become a different case). This is the guard against turning the flag off
  for everything, and it passed before the fix too.

Both are deterministic: no clock, sleep, thread or random value; the flag is set
by the test itself and the only environment fact (no open project) is asserted
explicitly. `QVERIFY` is used, not `Q_ASSERT`.

## Commands and EXIT codes

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-287.r1/logs`,
worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-287`
(abbreviated `<WT>`/`<LOG>` below).

RED (test added, no product change):

```
cd <WT> && cmake --build build --target RelativePathsTest -j4 > <LOG>/build-1-red.log 2>&1; echo EXIT=$? >> <LOG>/build-1-red.log
    -> log build-1-red.log: EXIT=2  (first attempt only: compile error, 'Engine' has not been declared;
                                    fixed by writing lmms::Engine::getSong() in the test precondition)
cd <WT> && cmake --build build --target RelativePathsTest -j4 > <LOG>/build-2-red.log 2>&1; echo EXIT=$? >> <LOG>/build-2-red.log
    -> log build-2-red.log: EXIT=0
cd <WT>/build/tests && ctest -R RelativePathsTest --output-on-failure > <LOG>/test-1-red.log 2>&1; echo EXIT=$? >> <LOG>/test-1-red.log
    -> log test-1-red.log: EXIT=8
       FAIL!  : RelativePathsTest::EmptyPathClearsTheErrorFlag() '!error' returned FALSE. ()
          Loc: [../../tests/src/core/RelativePathsTest.cpp(82)]
       Totals: 6 passed, 1 failed, 0 skipped
```

GREEN (fix applied):

```
cd <WT> && cmake --build build --target RelativePathsTest -j4 > <LOG>/build-3-green.log 2>&1; echo EXIT=$? >> <LOG>/build-3-green.log
    -> log build-3-green.log: EXIT=0  (compiled src/CMakeFiles/lmmsobjs.dir/core/PathUtil.cpp.o)
cd <WT>/build/tests && ctest -R RelativePathsTest --output-on-failure > <LOG>/test-2-green.log 2>&1; echo EXIT=$? >> <LOG>/test-2-green.log
    -> log test-2-green.log: EXIT=0  (1/1 tests passed)
```

Family (every test that calls PathUtil, plus `zene` itself, rebuilt after the
product change so no stale binary is trusted):

```
cd <WT> && cmake --build build --target zene RelativePathsTest ControlProjectArchiveTest ControlBounceRenderTest SamplerTakeTest LegacyVst2ConversionTest PatmanLoadTest SamplerTakeGuiTest -j4 > <LOG>/build-4-family.log 2>&1; echo EXIT=$? >> <LOG>/build-4-family.log
    -> log build-4-family.log: EXIT=0
cd <WT>/build/tests && ctest -R "RelativePaths|ControlProjectArchive|ControlBounceRender|SamplerTake|LegacyVst2Conversion|PatmanLoad" --output-on-failure > <LOG>/test-3-family.log 2>&1; echo EXIT=$? >> <LOG>/test-3-family.log
    -> log test-3-family.log: EXIT=0  (7/7 passed: LegacyVst2ConversionTest, ControlBounceRenderTest,
       ControlProjectArchiveTest, SamplerTakeTest, PatmanLoadTest, RelativePathsTest, SamplerTakeGuiTest)
```

Step 4b — the test catches the bug (product patch reversed, then restored):

```
cd <WT> && git diff -- src/core/PathUtil.cpp > <LOG>/fix.patch
    -> DIFF_EXIT=0  (patch is the one hunk in src/core/PathUtil.cpp; tests excluded)
cd <WT> && git apply -R <LOG>/fix.patch
    -> REVERSE_APPLY_EXIT=0
cd <WT> && cmake --build build --target RelativePathsTest -j4 > <LOG>/build-5-reverted.log 2>&1; echo EXIT=$? >> <LOG>/build-5-reverted.log
    -> log build-5-reverted.log: EXIT=0
cd <WT>/build/tests && ctest -R RelativePathsTest --output-on-failure > <LOG>/test-4-reverted.log 2>&1; echo EXIT=$? >> <LOG>/test-4-reverted.log
    -> log test-4-reverted.log: EXIT=8  (FAIL! EmptyPathClearsTheErrorFlag, '!error' returned FALSE)
cd <WT> && git apply <LOG>/fix.patch
    -> REAPPLY_EXIT=0
cd <WT> && cmake --build build --target RelativePathsTest -j4 > <LOG>/build-6-restored.log 2>&1; echo EXIT=$? >> <LOG>/build-6-restored.log
    -> log build-6-restored.log: EXIT=0
cd <WT>/build/tests && ctest -R RelativePathsTest --output-on-failure > <LOG>/test-5-restored.log 2>&1; echo EXIT=$? >> <LOG>/test-5-restored.log
    -> log test-5-restored.log: EXIT=0  (1/1 tests passed)
```

(`<LOG>/step4b.log` holds DIFF_EXIT=0, REVERSE_APPLY_EXIT=0, REAPPLY_EXIT=0 as
written by the three commands above.)

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <WT> > <LOG>/gates-1.log 2>&1; echo EXIT=$? >> <LOG>/gates-1.log
    -> log gates-1.log: EXIT=0
       PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
            no-tautology / doc-figures / complexity (no new item in your files) /
            file-length (no new item in your files); RESULT: PASS
```

## Files changed

- `src/core/PathUtil.cpp` — the fix (product, upstream-inherited; ledger entry added).
- `tests/src/core/RelativePathsTest.cpp` — the two regression cases (upstream-inherited; ledger entry added).
- `tests/upstream-modifications.txt` — one line per changed inherited file, both tagged
  `cluster new-p10-287`.
- `docs/qwen-fixes-2026-10/cluster-new-p10-287.md` — this report.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with
   it.** Reverted: `test-4-reverted.log` EXIT=8, `FAIL! EmptyPathClearsTheErrorFlag
   '!error' returned FALSE`; restored: `test-5-restored.log` EXIT=0. The original
   RED on the unmodified product code is `test-1-red.log`, EXIT=8.
2. **Deterministic.** No wall-clock timing, sleeps or threads. The test writes
   the flag itself (`bool error = true`), the empty result is a literal
   comparison, and the one environment fact (`local:` needs no open project) is
   asserted with `QVERIFY2(lmms::Engine::getSong() == nullptr, ...)` instead of
   assumed. `-R RelativePathsTest` takes 0.04-0.17 s and produced the same verdict
   on every run above.
3. **Fix at the cause and complete.** The empty return now writes the flag, like
   the absolute-path branch at `src/core/PathUtil.cpp:186`; the resolving branch
   already gets it from `baseLocation()`. All the out-parameter siblings were
   checked (see "Completeness" above): `baseLocation()`, `baseQDir()`,
   `relativeOrAbsolute()` (writes before read via `baseQDir()`), and the
   functions without an error pointer are unaffected. The failure path is
   covered by `UnresolvableLocalBaseStillSetsTheErrorFlag`.
4. **No collateral damage.** The patch touches only the `input.isEmpty()` branch,
   so no non-empty input changes route and no saved-project data is read
   differently (no serializer consults the flag; no in-tree product caller passes
   it). Any limit/check added: none. The family run above
   (`test-3-family.log`, EXIT=0, 7/7) includes the project-asset reader
   (`ControlProjectArchiveTest`), bounce/render paths
   (`ControlBounceRenderTest`), sampler takes (`SamplerTakeTest`,
   `SamplerTakeGuiTest`), VST2 path conversion (`LegacyVst2ConversionTest`) and
   `PatmanLoadTest`, which compare resolved paths against expectations.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — the verdict is
   FIXED. The pre-fix code is quoted above from `src/core/PathUtil.cpp:169-172`,
   and `test-4-reverted.log` shows the flag still stale when that code is
   restored, so it was not already fixed on this branch.

## Other findings

- `src/core/PathUtil.cpp:206` — `relativeOrAbsolute()` declares `bool error;`
  without an initialiser. It is safe today (always written by `baseQDir()` before
  the read) but fragile if that call order changes. Not part of this bug; left
  unchanged.
- `src/core/PathUtil.cpp:16-68` — `baseLocation()` has no `case Base::Absolute`,
  so it falls to `default: return QString("")` without writing the flag; the
  entry write at line 19 covers it. Left unchanged.
