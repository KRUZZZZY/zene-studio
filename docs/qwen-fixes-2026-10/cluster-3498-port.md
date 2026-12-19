FIXED

3498-port: FIXED

## The defect (REAL on this branch)

`beginSession()` counted consecutive safe starts with a plain increment on the
counter's own type, `src/core/SafeStart.cpp:414` before the fix:

```cpp
if (s.safeStart) { s.safeStartRuns = s.previous.safeStartRuns + 1; }
```

The previous count comes straight from the marker file: `applyMarkerField`
stores `record.safeStartRuns = std::stoull(value)` (`src/core/SafeStart.cpp:197`
after the fix; `:196` before it). `std::stoull` accepts
`18446744073709551615` (`ULLONG_MAX`), so a hand-edited marker really does set
the field to the type's maximum, and `+ 1` then wrapped to `0`.

The zero is not cosmetic. `include/SafeStart.h:227-228` documents the count as
"0 when this one did not [start safe]", so the wrap turned a safe session into
one that reports "no safe start" while `safeStartActive()` said it did start
safe. The count is also published over the control surface:
`qint64(safeStartRunCount())` in `safestart.get_state`'s result
(`src/core/ControlCommandsSafeStart.cpp:219`) against schema
`control::integerProperty()` (`src/core/ControlCommandsSafeStart.cpp:271`).

This is the port of cluster 3498 (same title, "A maximum run count wraps to
zero"): that fix (commit `a8210ce5d0`, accepted in its review) was not on
this branch — a pre-fix search of this worktree found 0 matches for
`nextSafeStartRunCount` / `kMaxSafeStartRuns` and the plain increment at
`SafeStart.cpp:414`. The product change and the regression slot were ported
unchanged; only line numbers moved.

## The fix

`src/core/SafeStart.cpp` only (47-line product diff, `logs/fix.patch`):

- `#include <limits>` (`:61`).
- `kMaxSafeStartRuns` (`:311-312`) is `numeric_limits<long long>::max()`.
- `nextSafeStartRunCount(previous)` (`:320-323`) returns
  `previous >= kMaxSafeStartRuns ? kMaxSafeStartRuns : previous + 1`.
- The call site is `:434`.

The ceiling is the signed 64-bit maximum, not the counter type's own maximum,
because of the wider type the value flows into: the only consumer converts the
count to `qint64` (`src/core/ControlCommandsSafeStart.cpp:219`), so a count
above `INT64_MAX` could only be published as a negative number. Saturating one
step lower keeps every value the control surface can already carry, and every
count a real marker carries, unchanged.

Nothing else changed. The reader's tolerance is untouched: an unparseable count
still leaves the field at its default and the session still starts safe
(`src/core/SafeStart.cpp:197`, tolerant catch `:207-209`). The marker format is
unchanged (writer `:168`, reader `:197`). The three reset sites are untouched,
so a clean exit still zeroes the count: `install()`'s `resetInstall` lambda
(`:345`), the top of `beginSession()` itself (`:407`) and `endSession()`
(`:461`). The declared type and contract in `include/SafeStart.h:228` are
unchanged (no header change, so no wide rebuild was needed beyond relinking
the targets rebuilt here).

Siblings and callers checked: a search for `safeStartRuns` shows the counter
is incremented in exactly one place (the `:414` site, now `:434`); it is reset
at the three sites above; it is written to the marker by `markerText()`
(`:168`) and read only by the getter (`:474`→`safeStartRunCount()`) and by
`safestart.get_state` (`src/core/ControlCommandsSafeStart.cpp:219`). There is
no second path into `beginSession()` that does arithmetic on the count.

Realtime, undo, commands: this is start-up code (`main()` installs and begins
the session), never on the audio thread, so nothing new allocates, locks,
waits or logs there. No undo step is involved. No control command was added or
changed, so the `ControlCommandsSnapshot` canary is untouched.

## Regression test

`tests/src/core/SafeStartTest.cpp`, new slot
`aCountAtTheFieldsMaximumSaturatesInsteadOfWrappingToZero` (`:991`), with two
helpers in the file's anonymous namespace: `markerContents()` and
`plantMarker(const std::string&)` (added after `plantCrashedMarker()`,
`:272-280`), plus `MaxSafeStartRuns`.

Test matrix (the slot drives each row in order):

| Path | Assertion |
| --- | --- |
| Normal | `safe_start_runs=41` → `lastSession().safeStartRuns == 41`, count `42`, and the marker this session writes contains `safe_start_runs=42` |
| Failure (unparseable) | `safe_start_runs=18446744073709551616` → field stays `0`, count `1`, session still safe |
| Exhaustion | `safe_start_runs=18446744073709551615` → count is `9223372036854775807` (`INT64_MAX`), is not `0`, and `safestart.get_state` reports a positive `safe_start_runs` |
| Reconfiguration | the next `beginSession()` reads the ceiling back from the marker this session wrote and stays at it |
| Reset | `endSession()` → `0` |

Determinism: the test injects the marker text and the timestamps it carries,
then calls `beginSession()` / `endSession()` directly. No sleeps, no wall
clock, no threads, no child processes.

Audio-thread constraints: no audio code is involved. Platform: the slot and
its helpers sit outside the `#ifndef Q_OS_WIN` signal block, so they build on
MSVC and with Qt 5 as well; they use only `<limits>`, `QFile`, `QString` and
`QTemporaryDir`. Registration: both changed files were already registered
(`src/core/SafeStart.cpp` in `tests/fork-sources.txt:2305`,
`tests/src/core/SafeStartTest.cpp` in `tests/upstream-modifications.txt`);
no new product file was added, and the feature gate below passes unchanged.

## Commands and results

`W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3498-port`,
`L=/home/kruzzzzy/.config/kads/zene/state/runs/3498-port.r2/logs`. All logs are in `$L`.

| Step | Command | Result |
| --- | --- | --- |
| RED build (test only, no product change) | `cmake --build build --target SafeStartTest -j4 > $L/build-1-red.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| RED run | `cd $W/build/tests; ctest -R '^SafeStartTest$' --output-on-failure > $L/test-1-red.log 2>&1; echo EXIT=$?` | `EXIT=8`; `Totals: 25 passed, 1 failed`; `FAIL! : SafeStartTest::aCountAtTheFieldsMaximumSaturatesInsteadOfWrappingToZero() 'safeStartRunCount() != 0' returned FALSE` at `SafeStartTest.cpp(1024)` |
| GREEN build | `cmake --build build --target SafeStartTest zene -j4 > $L/build-2-green.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| GREEN run | `cd $W/build/tests; ctest -R '^SafeStartTest$' --output-on-failure > $L/test-2-green.log 2>&1; echo EXIT=$?` | `EXIT=0`; `100% tests passed out of 1` |
| Family (first attempt, targets not yet built) | `cd $W/build/tests; ctest -R 'SafeStart' --output-on-failure > $L/test-3-family.log 2>&1; echo EXIT=$?` | `EXIT=8` with `SafeStartLoadPathTest` / `SafeStartPromptTest` **Not Run** (executables not built) — not a test failure |
| Family build | `cmake --build build --target SafeStartLoadPathTest SafeStartPromptTest -j4 > $L/build-3-family.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| Family run | `cd $W/build/tests; ctest -R 'SafeStart' --output-on-failure > $L/test-4-family.log 2>&1; echo EXIT=$?` | `EXIT=0`; `100% tests passed out of 4` (`SafeStartTest`, `SafeStartLoadPathTest`, `SafeStartPromptTest`, `ControlSafeStartPrompt`) |

### Step 4b: the test catches the bug

| Step | Command | Result |
| --- | --- | --- |
| Save the product diff | `git diff -- src/core/SafeStart.cpp > $L/fix.patch` | `DIFF_EXIT=0`, 47 lines |
| Revert it | `git apply -R $L/fix.patch` | `REVERT_EXIT=0`; `git status --short` = ` M tests/src/core/SafeStartTest.cpp` only |
| Rebuild reverted | `cmake --build build --target SafeStartTest -j4 > $L/build-4-reverted.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| Run reverted | `cd $W/build/tests; ctest -R '^SafeStartTest$' --output-on-failure > $L/test-5-red-after-revert.log 2>&1; echo EXIT=$?` | `EXIT=8`; `Totals: 25 passed, 1 failed`; the one failure is the new slot |
| Reapply | `git apply $L/fix.patch` | `REAPPLY_EXIT=0` |
| Rebuild restored | `cmake --build build --target SafeStartTest zene -j4 > $L/build-5-restored.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| Run restored | `cd $W/build/tests; ctest -R '^SafeStartTest$' --output-on-failure > $L/test-6-green-after-reapply.log 2>&1; echo EXIT=$?` | `EXIT=0`; `100% tests passed out of 1` |

### Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W > $L/feature-check-1.log 2>&1; echo EXIT=$?`
→ `EXIT=0`, table `RESULT: PASS` (fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures,
complexity — no new item, file-length — no new item).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes: reverted `EXIT=8` (`test-5-red-after-revert.log`, 25 passed / 1 failed, the failure being the new slot at `SafeStartTest.cpp(1024)`), restored `EXIT=0` (`test-6-green-after-reapply.log`). The same pair was seen earlier in the opposite order: test-only `EXIT=8` (`test-1-red.log`) then fix-applied `EXIT=0` (`test-2-green.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).** The slot injects the marker file's contents (`safe_start_runs=41`, `18446744073709551616`, `18446744073709551615`, plus fixed `pid=` and `time_unix=` values) through `plantMarker()` and drives the module with direct `beginSession()` / `endSession()` calls. It reads back the marker it wrote with `markerContents()`. No sleeps, no threads, no children, no clock reads.
- **The fix is at the cause and complete: every caller and sibling checked.** The increment existed in exactly one place (pre-fix `SafeStart.cpp:414`, now `:434` calling `nextSafeStartRunCount`). The three reset sites (`install()`'s `resetInstall` lambda `:345`, top of `beginSession()` `:407`, `endSession()` `:461`) and the writer (`markerText()` `:168`) were left as they were, and the reader (`applyMarkerField` `:197`) still accepts any marker. The wider type was followed into the only consumer, `qint64(safeStartRunCount())` (`ControlCommandsSafeStart.cpp:219`), which is why the saturation ceiling is `INT64_MAX` and not `ULLONG_MAX`.
- **No collateral damage.** The marker format, the tolerant reader and the clean-exit reset are unchanged, so saved markers parse as before and old sessions behave the same; counts below the ceiling (every count a real marker can hold) are byte-for-byte unchanged. The only behaviour that changed is the one at the ceiling. The `ctest -R 'SafeStart'` family passes 4/4 with the fix (`test-4-family.log`, `EXIT=0`); its first attempt's two "Not Run" entries were unbuilt executables, fixed by building the two targets, not by the product change.
- **ALREADY-FIXED / FALSE-POSITIVE code citation.** Not applicable: the verdict is FIXED. The defect was present at `src/core/SafeStart.cpp:414` on this branch before the fix (plain `previous.safeStartRuns + 1`, no saturation helper anywhere in the tree), and the RED runs above are that code path wrapping to zero. This ports the accepted cluster-3498 fix (`a8210ce5d0`), which had never reached this branch.

## Other findings

- None. (The unbuilt-executable "Not Run" family entries during verification were a build-target omission in my first family run, resolved by building `SafeStartLoadPathTest` / `SafeStartPromptTest`; no product code was involved.)
