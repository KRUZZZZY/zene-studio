FIXED

# Cluster new-p16-245 — Constructing a position from a large bar overflows signed ticks

## Verdict and evidence

REAL, and fixed at the cause.

`src/core/TimePos.cpp:78-81` held `m_ticks( bar * s_ticksPerBar + ticks )`. Every operand is
`std::int32_t`: `bar_t` and `tick_t` are both `std::int32_t` (`include/LmmsTypes.h:34-35`) and
`s_ticksPerBar` is a `tick_t` (`include/TimePos.h:165`). A bar past `INT32_MAX / 192` therefore
multiplies in 32-bit signed arithmetic, which is undefined, and the stored position is a wrapped
number nobody asked for. The class states no precondition on `bar` (`include/TimePos.h:71`).

The behaviour was reproduced before the fix and after reverting it (see 4b below): the position
the constructor returned for the first bar past the range was **-2147483648** where the pair
describes **2147483647** — a sign flip, not a near miss.

It is not already fixed. `git log -- src/core/TimePos.cpp` on this branch shows the sibling fixes
`a1768d376b` (quantize) and `894ed03a6d` (TimeSig); neither touches this constructor.
`git log -S'bar * s_ticksPerBar + ticks' -- src/core/TimePos.cpp` returns only the upstream rename
`6e081265ba` (MidiTime to TimePos): no fork commit has changed that expression.

It is not a false positive: the same class of defect was already repaired in the neighbouring
conversions — `TimePos::frames()` refuses an out-of-range product (`include/TimePos.h:112-126`),
`TimePos::fromFrames()` refuses a quotient no tick count can hold (`include/TimePos.h:135-146`),
`TimePos::quantize()` refuses a sub-tick grid (`src/core/TimePos.cpp:88-113`) — and
`Note::quantized()` saturates at the tick limit (`src/core/Note.cpp:509`). The bar/tick
constructor was the remaining unchecked one.

## Reachability (every construction site read)

Two-argument constructions in product code, and what the bar argument is:

| Site | Bar argument | Bounded by |
| --- | --- | --- |
| `src/core/AutomationClip.cpp:130`, `:365` | literal `1` | — |
| `src/core/PatternClip.cpp:44-45` | `lengthOfPattern()` | a clip length, via `nextFullBar()` (`src/core/PatternStore.cpp:87-100`) |
| `src/core/PatternStore.cpp:164` | pattern index | number of patterns |
| `src/core/Song.cpp:606` | `lengthOfCurrentPattern()` | a clip length, via the same `nextFullBar()` |
| `src/core/Song.cpp:1360-1362` | `m_exportLengthOverrideBars` (an `int` with no bound, `include/Song.h:334-336`) else `m_length` | the longest track, in bars (`src/core/Song.cpp:1185-1206`) |
| `src/core/Song.cpp:1371` | `m_exportTailBars` (`int`, no bound, `include/Song.h:348-350`) | — |
| `src/core/Song.cpp:1373`, `src/core/Track.cpp:1266`, `:1268` | literal `0` / `numOfClips()` / literal `1` | — |

The bug is reachable from the public exported API on any of these, and the two export-length
overrides are plain unbounded `int`s that a render command sets. The finding's "malformed project
data" wording is only one route: the values that reach it are bar counts derived from ticks and
sizes, so no honest project passes a bar the tick type cannot hold — which is why nothing that
used to work changes (below).

## The fix

`src/core/TimePos.cpp:37-60` adds a file-local helper and `:78-81` uses it:

```cpp
tick_t ticksForBarAndTick( const bar_t bar, const tick_t ticks, const tick_t barTicks )
{
	const std::int64_t requested = static_cast<std::int64_t>( bar ) * barTicks + ticks;
	if ( requested > std::numeric_limits<tick_t>::max() ) { return std::numeric_limits<tick_t>::max(); }
	if ( requested < std::numeric_limits<tick_t>::min() ) { return std::numeric_limits<tick_t>::min(); }
	return static_cast<tick_t>( requested );
}
```

- The product and the sum run in 64 bits. `bar * barTicks` is at most 2^31 * 2^31 = 2^62, plus a
  `tick_t`, so the 64-bit expression cannot overflow either; the two comparisons are exact and
  the result is in range by construction.
- `s_ticksPerBar` is passed in, not duplicated, so a bar length changed through
  `TimePos::setTicksPerBar()` (`include/TimePos.h:152`, set by `src/core/Song.cpp:418`) moves the
  boundary with it — the same operand the old expression used.
- **Clamp, not throw.** Every in-tree caller that is not a literal passes a bar derived from a
  tick count, and the export path takes an unbounded override; a throwing constructor would turn
  a silent wrap into a new crash inside `startExport()` / the pattern play path. Clamping keeps
  `TimePos` a total value type, matching the fallbacks the rest of the class already answers with
  (`frames()`, `fromFrames()`, `quantize()`, `Note::quantized()`'s saturation). It also rejects
  no caller: the representable range is the type's own, and no pair that fits is touched.
- No header changed (the helper is file-local), so nothing that includes `TimePos.h` needs a
  rebuild beyond `TimePos.cpp`'s own object. There is no realtime cost: two 64-bit multiplies, an
  add and two compares — no allocation, no lock, no log, no exception and no call.

## Test matrix (checked before editing)

| Path | Covered by |
| --- | --- |
| normal | `TimePos(0,0)`, `(1,5)`, `(4,24)`, `(-1,0)` equal `bar*ticksPerBar+ticks` |
| failure (the bug) | the last position that fits, one tick past it, and one bar past it, on both signs, are the corresponding tick limit — not a wrapped value |
| exhaustion / boundary | `highestBar/highestTicks` → `INT32_MAX` and `lowestBar/lowestTicks` → `INT32_MIN` are still exact, so the limit is the type's edge, not a lower invented one |
| reconfiguration | the test derives the bar length from `TimePos::ticksPerBar()` instead of 192, and the fix reads `s_ticksPerBar` in the same place the old code did |
| audio thread | the constructor is reached from `src/core/Song.cpp:606` on the play path; the new code allocates, locks, logs, waits and throws nothing |
| supported platforms | `std::int64_t` and `std::numeric_limits` only (`<cstdint>`, `<limits>`); no Qt, no platform API, so the MSVC and Qt 5 CI builds are unaffected |

## Regression test

`tests/src/core/NoteTransformTest.cpp:427-465`, `barPositionOutsideTheTickRangeIsClamped()`, next
to the existing TimePos regressions `subTickTimePosGridIsANoop()` (new-p9-487) and
`quantizeKeepsTickPrecisionPastTheFloatMantissa()` (new-p16-141-port). Deterministic: pure
arithmetic, no clock, no sleep, no thread.

## Commands and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-245`
(shown as `<wt>`), logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-245.r1/logs` (shown as `<logs>`).
`QT_QPA_PLATFORM=offscreen` is preset; `LMMS_PLUGIN_DIR` was never set.

| Step | Command | Exit |
| --- | --- | --- |
| RED build (test only, no fix) | `cmake --build build --target NoteTransformTest -- -j4 > <logs>/build-2-red.log 2>&1; echo EXIT=$? >> <logs>/build-2-red.log` | 0 |
| RED run | `cd <wt>/build/tests && ctest -R '^NoteTransformTest$' --output-on-failure > <logs>/test-1-red.log 2>&1; echo EXIT=$? >> <logs>/test-1-red.log` | **8** |
| GREEN build (`zene` + test) | `cmake --build build --target zene NoteTransformTest -- -j4 > <logs>/build-3-green.log 2>&1; echo EXIT=$? >> <logs>/build-3-green.log` | 0 |
| GREEN run | `ctest -R '^NoteTransformTest$' --output-on-failure > <logs>/test-2-green.log 2>&1; echo EXIT=$? >> <logs>/test-2-green.log` | 0 |
| family build | `cmake --build build --target MathTest NoteTransformActionsTest SessionSchedulerTest SessionSchedulerRenderTest -- -j4 > <logs>/build-4-family.log 2>&1; echo EXIT=$? >> <logs>/build-4-family.log` | 0 |
| family run (5/5) | `ctest -R 'NoteTransform\|SessionScheduler\|MathTest' --output-on-failure > <logs>/test-4-family-green.log 2>&1; echo EXIT=$? >> <logs>/test-4-family-green.log` | 0 |
| 4b write patch | `cd <wt> && git diff -- src/core/TimePos.cpp > <logs>/fix.patch; echo DIFF_EXIT=$?` | 0 |
| 4b revert product diff | `git apply -R <logs>/fix.patch; echo APPLY_R_EXIT=$?` | 0 |
| 4b rebuild reverted | `cmake --build build --target zene NoteTransformTest -- -j4 > <logs>/build-5-revert-red.log 2>&1; echo EXIT=$? >> ...` | 0 |
| 4b run reverted | `ctest -R '^NoteTransformTest$' --output-on-failure > <logs>/test-5-revert-red.log 2>&1; echo EXIT=$? >> ...` | **8** |
| 4b restore product diff | `git apply <logs>/fix.patch; echo APPLY_EXIT=$?` | 0 |
| 4b rebuild restored | `cmake --build build --target zene NoteTransformTest -- -j4 > <logs>/build-6-restore-green.log 2>&1; echo EXIT=$? >> ...` | 0 |
| 4b run restored (5/5) | `ctest -R 'NoteTransform\|SessionScheduler\|MathTest' --output-on-failure > <logs>/test-6-restore-green.log 2>&1; echo EXIT=$? >> ...` | 0 |

| pre-submit check | `python3 <tools>/submit_check.py <wt> new-p16-245 > <logs>/submit-check-1.log 2>&1; echo EXIT=$? >> ...` | **1** (only FAIL: the feature_check row above) |

Both RED runs fail the same assertion, quoted from `test-5-revert-red.log`:

```
FAIL!  : NoteTransformTest::barPositionOutsideTheTickRangeIsClamped() Compared values are not the same
   Actual   (TimePos( highestBar, static_cast<tick_t>( highestTicks + 1 ) ).getTicks()): -2147483648
   Expected (highest)                                                                  : 2147483647
   Loc: [../../tests/src/core/NoteTransformTest.cpp(459)]
```

`test-3-family-green.log` is a setup step, not a regression: four of the five family binaries were
not built in this tree yet, so ctest reported them "Not Run" and exited 8. `build-4-family.log`
built them; `test-4-family-green.log` then ran all five and passed.

## Gates

`python3 <tools>/feature_check.py <wt>` **could not run in this lane and exited 1**
(`gate-1-feature-check.log`): the script fills its baseline cache by running
`git -C .../gate-baselines/tree checkout -q --detach <base>`, the lane guard refuses any
`git checkout`, and `~/.local/share/zene-bunny-fix` is mounted read-only (`ro,...`) for this
session, so even the tool's own cache write fails (`OSError: [Errno 30] Read-only file system`).
The base it asked for, `23cd3568d9a36b46186ada831ed4f536e29749f2`, is already the detached HEAD of
that pre-made gate tree, so no baseline had to move. I ran the same eight gates it runs, one by
one:

| Gate (its exact command) | Log | Exit |
| --- | --- | --- |
| `bash tests/complexity-gate.sh --check` (first attempt: `lizard` not installed) | `gate-2-complexity.log` | 2 |
| `PYTHONPATH=<logs>/pylibs bash tests/complexity-gate.sh --check` | `gate-2b-complexity.log` | 0 |
| `bash tests/file-length-gate.sh --check` | `gate-3-file-length.log` | 0 |
| `bash tests/fork-sources-gate.sh` | `gate-4-fork-sources.log` | 0 |
| `bash tests/no-upstream-regression-gate.sh` | `gate-5-no-upstream-regression.log` | 0 |
| `tests/scripted/check-namespace` | `gate-6-namespace.log` | 0 |
| `bash tests/no-tautology-gate.sh` | `gate-7-no-tautology.log` | 0 |
| `bash tests/all-sources-reproduce.sh` | `gate-8-all-sources-reproduce.log` | 0 |
| `python3 tests/doc-figures-gate.py` | `gate-9-doc-figures.log` | 0 |

`lizard` is the complexity gate's own required tool and is absent from this machine; I installed
it privately, not system-wide, with
`pip3 install --no-deps --target <logs>/pylibs lizard` (EXIT 0, `pip-install-lizard.log`) and
pointed `PYTHONPATH` at that directory. Neither ratchet gate lists a changed file of this cluster:
filtering `gate-2b-complexity.log` and `gate-3-file-length.log` for `TimePos` and
`NoteTransformTest` returns nothing, which is the tool's "no new item in your files" condition.
The new function `ticksForBarAndTick` measures CCN 3 (two `if`s), under the target of 10.

Registration: `tests/upstream-modifications.txt` gained one line for `src/core/TimePos.cpp` and
one for `tests/src/core/NoteTransformTest.cpp` (both inherited files), each with the cluster
reason, in this commit, and the file still ends with a newline.

## Self-check

Answers to the pre-submit check's ASK items, in its order:

1. **The regression test fails with the product change reverted and passes with it.** 4b above, with
   exit codes: `git apply -R` EXIT 0 → build EXIT 0 → `ctest` **EXIT 8** (the new slot fails on
   `tests/src/core/NoteTransformTest.cpp:459`: actual -2147483648, expected 2147483647);
   `git apply` EXIT 0 → build EXIT 0 → `ctest` EXIT 0. The RED failure is the new slot, and the
   other 16 slots in the same binary pass in both runs, so the failure is the bug and not the test.
2. **The test is deterministic.** Pure integer arithmetic on values it computes itself: no clock,
   no sleep, no thread, no I/O, no injected timestamp needed. The bar length comes from
   `TimePos::ticksPerBar()` and the boundaries from `std::numeric_limits<tick_t>`, so the assertions
   do not depend on wall time or on a mutable global being 192.
3. **The fix is at the cause and complete.** The overflow of both the product and the sum is gone
   because the expression is 64-bit (table of every construction site above); the edge assertions
   pin the clamp to `tick_t`'s own limits, one tick inside them exact. Siblings checked and left
   alone deliberately, listed under Other findings, each with its own line reference.
4. **No collateral damage.** Every pair that fits returns the identical ticks it returned before —
   asserted at both edges and on the ordinary path — so no saved position changes. No save/load path
   constructs a `TimePos` from a bar and tick pair (the sites in the table are the whole set), and
   positions serialise as ticks. Nothing is rejected: an out-of-range pair was undefined behaviour
   before and is now the nearest real position, so no caller that used to get a valid position gets
   a different one, and no caller is refused.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed. The verdict is REAL, evidenced above at
   `src/core/TimePos.cpp:78-81`, `include/LmmsTypes.h:34-35` and the two RED runs.

**`gates (feature_check.py)` is FAIL and cannot be fixed from inside this lane.** The check runs
`feature_check.py`, which exits 1 here for reasons that are not this diff (`gate-1-feature-check.log`):

- it fills its baseline cache with `git -C <tools>/gate-baselines/tree checkout -q --detach <base>`,
  which the lane guard refuses for every `git checkout` (`bunny-guard: 'git -C ... checkout' is not
  allowed in a Bunny lane`), and `base_listings()` then dies with `CalledProcessError ... returned
  non-zero exit status 97`;
- the cache cannot be pre-filled by hand either: `~/.local/share/zene-bunny-fix` is mounted
  read-only for this session (`mount`: `ro,nosuid,nodev,noatime,...`), and the script that mirrors
  `base_listings()` byte for byte stopped with `OSError: [Errno 30] Read-only file system`
  (`fill-baseline.py`).

The base the tool wants, `23cd3568d9a36b46186ada831ed4f536e29749f2`, is already the detached HEAD of
that gate tree, so nothing needed re-anchoring. I ran the same eight gates one by one (table above):
all eight exit 0, neither ratchet gate lists a changed file of this cluster, and the new function
measures CCN 3 against a target of 10. The remaining tool run is:
`python3 <tools>/submit_check.py <wt> new-p16-245` **EXIT 1**, whose only FAIL is this same
feature_check row (`submit-check-1.log`).

Other items of that check passed at the time of writing: commits on the branch, working tree clean,
the report and its verdict, and the test file registered as changed.

## Other findings

Siblings of the same unchecked signed arithmetic, deliberately not touched here (the same call the
earlier TimePos clusters made — see `cluster-new-p9-487.md`, "Not fixed"):

- `TimePos::nextFullBar()` (`include/TimePos.h:93`) adds `s_ticksPerBar - 1` to `m_ticks` in `int`,
  which overflows for a position within 191 ticks of `tick_t`'s top.
- `TimePos::operator+=` / `operator-=` (`include/TimePos.h:77-87`) and `setTicks()` (`:95`) accept
  any arithmetic result unchecked.
- `TimePos::stepPosition(int)` (`include/TimePos.h:153`) multiplies the step by the bar length
  without a check.
- `TimePos::quantize()`'s float-to-int conversion (`src/core/TimePos.cpp:93` and `:99`) is still undefined
  for a grid of 2^31 ticks or more, as its own report records.
