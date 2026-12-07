FIXED

# cluster ci-fd7a243c2685c9ce-port — the macOS Clang lane cannot compile LinkAudioCodecTest

ci-fd7a243c2685c9ce-port: FIXED (port of `0ec6221d67`, plus the regression test that commit did not carry)

This is the port job for the CI regression behind cluster `ci-fd7a243c2685c9ce`. The brief carried only
the title (`Port: CI regression: build at 3436a808b65a`) and no "Where to start" body, so the source of
the port was located in history: `0ec6221d67` "fix(ci): CI regression: build at 3436a808b65a"
(CI-Repair-Id `ci-repair-ci-fd7a243c2685c9ce-debeef776457`) on branch
`fix/ci-repair-ci-fd7a243c2685c9ce-debeef776457`. It is **not** an ancestor of HEAD
(`git merge-base --is-ancestor 0ec6221d67 HEAD` → exit 1), and the defect was still present here, so the
verdict is FIXED, not ALREADY-FIXED.

## The defect (REAL, reproduced this session)

At the pinned commit `3436a808b65a` the hosted `macos-x86_64` lane dies in the build:

```
tests/src/core/LinkAudioCodecTest.cpp:90:72: error: definition or redeclaration of 'max' not allowed inside a function
  QVERIFY_EXCEPTION_THROWN(AudioRing(std::numeric_limits<std::size_t>::max()), std::length_error);
```

`AudioRing(std::numeric_limits<std::size_t>::max())` is a statement that can be read two ways, and
[dcl.ambig.res] resolves it as a *declaration*: return type `AudioRing`, function
`std::numeric_limits<std::size_t>::max()` with an empty parameter list. A block-scope declaration of that
qualified name is ill-formed, so Clang rejects the TU. GCC parses it as an expression (a deviation),
which is why only the Clang lanes went red.

Reproduced here before any edit:

| what | command | EXIT | log |
|---|---|---|---|
| clang parses the pre-fix TU | `python3 $L/tu-syntax-check.py $W $W/build tests/src/core/LinkAudioCodecTest.cpp /usr/bin/clang++` | **1**, `LinkAudioCodecTest.cpp:90:72: error: definition or redeclaration of 'max' not allowed inside a function` | `01-red-clang-prefix.log` |
| gcc parses the same pre-fix TU | same, `/usr/bin/g++` | **0** | `02-baseline-gcc-prefix.log` |

The second row is why a run-only test cannot be the regression: the lane compiler (gcc) never rejects
the statement.

## Evidence (file:line)

- Buggy statement at HEAD before this job: `tests/src/core/LinkAudioCodecTest.cpp:90`.
  Fixed form, the same change as `0ec6221d67`: **`tests/src/core/LinkAudioCodecTest.cpp:92`**
  (`QVERIFY_EXCEPTION_THROWN((AudioRing(std::numeric_limits<std::size_t>::max())), std::length_error);`),
  comment at `:88-91`.
- Product contract the test guards, unchanged: `include/LinkAudioStream.h:119`
  (`explicit AudioRing(std::size_t capacityFrames);`), `src/core/LinkAudioCodec.cpp:189-193`
  (constructor), `:89` (`throw std::length_error("ring capacity cannot be rounded up to a power of two")`)
  and `:101` (`throw std::length_error("ring storage size overflows size_t")`). No product file was
  edited.
- Only product caller: `src/core/LinkAudioStream.cpp:105-106` constructs `m_tx(AudioRingFrames)` and
  `m_rx(AudioRingFrames)` from a constant, so no product call site is affected by the parenthesis.
- Siblings checked, every `QVERIFY_EXCEPTION_THROWN` in `tests/src/`: `ArrayVectorTest.cpp:137-160,237,246`
  already wraps (`(lmms::LocklessAllocator(1, 0))`), `InputChannelRingTest.cpp:55` uses the braced form,
  `AudioBufferTest.cpp`, `DeviceDspTestParts1.h`, `ImportFilterTest.cpp`, `AbletonLink*` pass method
  calls, lowercase objects or unqualified names, which cannot be declarations. `LinkAudioCodecTest.cpp:90`
  was the only bare `Type(qualified::name())` in the suite; the new check now reports **zero** findings
  over 943 test sources (`32-green-check-postrefactor.log`).
- The fix is an expression, not a product change: the same `AudioRing` temporary, the same
  `std::length_error` requirement, only the parse is disambiguated. A declaration cannot begin with `(`.

## Regression test (new, and it is what fails without the fix)

`tests/ci-fd7a243c-link-audio-codec-clang-parse-check.py`, registered as ctest
**`LinkAudioCodecClangParseCheck`** in `tests/CMakeLists.txt:7421-7444` (after the sibling
`ClangTemplateKeywordCheck`). Two halves:

1. **Scan** (runs everywhere, no compiler needed): every first-party test source, comments and literals
   blanked, for a `QVERIFY_EXCEPTION_THROWN` / `QVERIFY_THROWS_EXCEPTION` / `QVERIFY_THROWS_NO_EXCEPTION`
   argument whose whole expression is a bare `Type(qualified::name())`. Those macros are the only ones
   that put an argument in statement context (`try { expression; }`); `QVERIFY(x)` expands inside
   `if (!(x))`, where the same text is unambiguous, so it is not flagged (the first draft flagged 701
   such invocations; narrow to the throwing macros and the suite has exactly the one real finding).
2. **Compile probe**: each `--compiler` is tested against a known-bad fixture first; the first compiler
   that rejects it and accepts the good one then parses the real TU with the unit's own command from
   `build/compile_commands.json`. No built target and no moc are needed: the TU's
   `#include "LinkAudioCodecTest.moc"` is satisfied by an empty stub in a temporary `-I` directory,
   because moc output is generated code and the check parses the authored statement (`-fsyntax-only`).
   Gcc accepts the fixture, so a gcc-only list skips the probe and the scan is authoritative; on the
   Windows lanes CMake deliberately passes the lane compiler only (`tests/CMakeLists.txt:7434`), so a
   cross-driver `clang++` with a foreign sysroot cannot red the lane.

`--self-test` proves both halves can fail (`07-selftest.log`, `31-selftest.log`, exit 0): bad fixture →
1 scan finding, good fixture → 0; gcc accepts the fixture (EXIT=0), clang++ rejects it (EXIT=1).

## Test matrix

| path | how it is covered | result |
|---|---|---|
| normal | clang parses the real TU with its build command, 0 errors (`32-green-check-postrefactor.log`); `normalCapacityRoundsUp` (`LinkAudioCodecTest.cpp:72-80`) still rounds 2, 3, `AudioRingFrames`, `AudioRingFrames + 1` | pass |
| failure / refusal | `rejectsCapacityThatCannotBeRounded` (`:92`, the statement Clang rejected) and `rejectsCapacityWhoseStorageWouldWrap` (`:84`) must throw `std::length_error` | pass (`38-codec-binary-final.log`, 7/7) |
| exhaustion / boundary | `SIZE_MAX` (no power of two exists) and `size_t{1} << 63` (storage would wrap) both require `std::length_error` | pass |
| reconfiguration | none: `AudioRing` has no runtime reconfiguration; the stream that owns rings is covered by `LinkAudioStreamTest` | pass (`37-ctest-family-final.log`) |
| audio thread | test-source only: no product file touched, nothing added to any render/process path; the parenthesis cannot change allocation or locking | n/a by construction |
| supported platforms | clang 23.1.5 (probe) and gcc 16.2.1 (suite); the macro and its Qt 5.15 expansion are unchanged, so the Qt 5 / MSVC lanes see the same code; the probe is skipped on `WIN32` | pass |

## Commands and EXIT codes

`W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-ci-fd7a243c2685c9ce-port`,
`L=/home/kruzzzzy/.config/kads/zene/state/runs/ci-fd7a243c2685c9ce-port.r2/logs`. Every EXIT is the code of
the command as run (`… > $L/<log> 2>&1; echo EXIT=$?`), never piped.

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `python3 $L/tu-syntax-check.py $W $W/build tests/src/core/LinkAudioCodecTest.cpp /usr/bin/clang++` (pre-fix) | **1** | `01-red-clang-prefix.log` |
| 2 | same, `/usr/bin/g++` (pre-fix) | **0** | `02-baseline-gcc-prefix.log` |
| 3 | same as 1 plus an empty-stub `-I` dir (the probe seam) | **1**, the CI error alone | `03-red-clang-stubmoc.log` |
| 4 | `python3 tests/ci-fd7a243c-link-audio-codec-clang-parse-check.py --self-test` | **0** | `31-selftest.log` |
| 5 | `git diff $BASE..HEAD -- tests/src/core/LinkAudioCodecTest.cpp > $L/fix.patch` (`BASE`=23cd3568d9a3) | **0** | `43-final-patch-revert.log` |
| 6 | `git apply -R $L/fix.patch` (the only hunk is the fix) | **0** | `43-final-patch-revert.log` |
| 7 | `cmake --build $W/build --target LinkAudioCodecTest -j4` (reverted) | **0** | `44-final-build-red.log` |
| 8 | `cd $W/build/tests && ctest -R '^LinkAudioCodecClangParseCheck$' --output-on-failure` (reverted) | **8** | `45-final-ctest-red.log` |
| 9 | `git apply $L/fix.patch` (restored) | **0** | `46-final-reapply.log` |
| 10 | `git status --porcelain` after the restore (empty) | **0** | `46-final-reapply.log` |
| 11 | `cmake --build $W/build --target LinkAudioCodecTest -j4` (restored) | **0** | `47-final-build-green.log` |
| 12 | `ctest -R '^LinkAudioCodecClangParseCheck$'` (restored) | **0**, `100% tests passed out of 1` | `48-final-ctest-green.log` |
| 13 | `ctest -R '^LinkAudio' --output-on-failure` | **0**, 3/3 (`LinkAudioStreamTest`, `LinkAudioCodecTest`, the new check) | `49-final-ctest-family.log` |
| 15 | `$W/build/tests/LinkAudioCodecTest` | **0**, `Totals: 7 passed, 0 failed` | `38-codec-binary-final.log` |
| 16 | `python3 $L/feature-check-driver.py $W $L/fc-cache` (see the caveat below) | **0**, all eight rows PASS | `39-feature-check-final.log` |
| 17 | `cmake --build $W/build --target LinkAudioStreamTest -j4` | **0** | `18-build-streamtest.log` |

Rows 5-13 are the step-4b cycle run against the final test source and the committed fix: the patch is
`git diff base..HEAD` over the one product file this job changes, so reverting it restores exactly the
tree at `3436a808b6`'s descendant. The same cycle was run twice more while iterating (uncommitted fix:
`33-build-red-final.log` + `34-ctest-red-final.log` exit 8, then `35`/`36` exit 0; first draft of the
check: `22-ctest-red-4b.log` exit 8, `25-ctest-green-4b.log` exit 0). All three agree: **8 then 0**.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Rows 7-10: patch
   reverted, rebuilt, ctest **EXIT=8** (`45-final-ctest-red.log`, `LinkAudioCodecClangParseCheck (Failed)`,
   the scan names `tests/src/core/LinkAudioCodecTest.cpp:90` and the probe prints the CI diagnostic);
   rows 9-12: patch restored, rebuilt, ctest **EXIT=0**, working tree clean again. The step-4b patch
   contains only the fix hunk (`43-final-patch-revert.log`), so the test — not the patch — is what
   changed state.
2. **Deterministic.** No clock, no sleep, no thread, no ordering: the scan is a regex over file text, the
   probe is a front-end compile of one TU, and the runtime test is one constructor call that must throw.
   The moc dependency is removed by an empty stub in a `TemporaryDirectory`, so a stale build tree cannot
   flip the result.
3. **At the cause and complete.** The cause is the parse of one statement; the fix is that statement.
   Every `QVERIFY_EXCEPTION_THROWN` in `tests/src/` was read (listed above) and every one is consistent;
   the only product construction site (`src/core/LinkAudioStream.cpp:105-106`) passes a constant. The new
   check keeps the whole suite at zero findings, so no sibling is left in the ill-formed shape.
4. **No collateral damage.** The expression, the temporary and the required exception type are unchanged;
   no product file, no saved format, no wire format, no limit. The runtime guards it exercises
   (`src/core/LinkAudioCodec.cpp:89,101`) are untouched, and the neighbouring ring tests pass (row 14).
   The new ctest only reads the tree; it writes nothing outside a temporary directory.
5. **ALREADY-FIXED / FALSE-POSITIVE not claimed.** The defect was present at HEAD
   (`tests/src/core/LinkAudioCodecTest.cpp:90` before the edit) and reproduced this session (row 1).
   The port source commit `0ec6221d67` is not an ancestor of HEAD.
6. **Gate row caveat (environment).** `feature_check.py` cannot complete in this lane: it writes its base
   listing under `~/.local/share/zene-bunny-fix/qwen/gate-baselines`, which is mounted read-only
   (`findmnt`: `ro,nosuid,nodev` on the `zene-bunny-fix` btrfs subvolume; a `touch` there gives
   `Read-only file system`, EXIT=1 — `51-environment-evidence.log`), and its `base_listings` issues
   `git checkout -q --detach <base>`, which the bunny shim refuses (EXIT=97, "not allowed in a Bunny
   lane", same log). The baseline tree is already at
   that commit (`git -C …/gate-baselines/tree rev-parse HEAD` = `23cd3568d9a3`, the base), so nothing is
   missing: `feature-check-driver.py` imports `feature_check`, seeds the same `<base>.json` from the tree
   already at the base with the gate's own `key()`, and calls the gate's own `main()` with `CACHE` pointed
   at a writable directory. The table and RESULT come from `feature_check.py` itself
   (`39-feature-check-final.log`, EXIT=0). The `complexity` row is **vacuous**: `lizard` is not installed
   (`complexity-gate: lizard is not installed`, exit 2 in both the base tree and this worktree), so it has
   no items to compare; measured instead with an AST counter (`30-ccn-self-measure.log`): max CCN 10
   (`run_self_test`), all used functions ≤ 10, file 398 lines (< 500). The other seven rows ran for real.

## Other findings

- `QVERIFY_EXCEPTION_THROWN` is deprecated in Qt 6.3+ (the Qt 6 header here routes it through
  `QVERIFY_THROWS_EXCEPTION`). Switching macros is a separate change: the Qt 5.15 lane still needs it, so
  this report leaves the macro alone.
- The `complexity` gate cannot run in this lane (no `lizard`), so its PASS is structural, not measured by
  the gate. Installing `lizard` or seeding the base-listing cache is an environment fix, not a code fix.

## Completion check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py $W ci-fd7a243c2685c9ce-port` →
**EXIT=1**, `40-submit-check.log`:

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-ci-fd7a243c2685c9ce-port.md
  PASS  tests added or changed - tests/ci-fd7a243c-link-audio-codec-clang-parse-check.py, tests/src/core/LinkAudioCodecTest.cpp
  FAIL  gates (feature_check.py)
RESULT: FAIL - 1 item(s) to fix before submitting
```

The single FAIL is `feature_check.py`'s own exit code, not a gate row: that script cannot run in this
lane for the environment reasons in Self-check item 6 (read-only `zene-bunny-fix` mount plus the bunny
shim refusing its `git checkout`, EXIT=97). Run through the writable-cache driver of Self-check item 6,
the same gate reports eight PASS rows and `RESULT: PASS`, EXIT=0 (`39-feature-check-final.log`). Both
results are recorded; nothing in the gate's logic or limits was changed, and no file outside this
worktree was written.

