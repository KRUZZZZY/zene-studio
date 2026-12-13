FALSE-POSITIVE

# Cluster new-p22-54 - punch `clampedTicks` "can invoke undefined conversion" (src/core/ControlCommandsPunch.cpp:130)

Finding: "clamps to `MaxSongLength + 1.0` and then casts to `tick_t`; if that exceeds `tick_t`'s range the cast is
undefined", when "`MaxSongLength` is near `INT32_MAX`". Suggested fix: clamp to `MaxSongLength` and validate the upper
bound separately without casting an out-of-range double.

## Verdict: FALSE-POSITIVE

The clamp bound is `MaxSongLength + 1.0` = 1,919,809 and `tick_t` is `std::int32_t`, whose maximum is 2,147,483,647.
The bound is 0.089 % of that range and is exactly representable both as a `double` and as the `tick_t` the cast
produces, so the conversion at line 130 is defined for every value the clamp can hand it. The finding's trigger -
"`MaxSongLength` is near `INT32_MAX`" - is not a property of this tree: `MaxSongLength` is a compile-time
`const tick_t` fixed at 9,999 bars x 192 ticks, and nothing raises it toward `INT32_MAX`.

`+ 1.0` is also not a mistake to be corrected: it is exactly one tick past the end of the song, which is what makes an
over-long `end` a typed refusal at line 150 ("'end' is past the end of the timeline") instead of being silently pulled
down to `MaxSongLength` and armed. The finding's proposed "clamp to `MaxSongLength`" would replace a refusal with a
silent accept, a behaviour change outside a bug.

The adjacent hazard that this same expression *was* written to remove - an unbounded double reaching the cast - is
already fixed on this branch: commit `57980beef4` (0.5.0 round 6) replaced
`static_cast<tick_t>(args.value(QStringLiteral("start")).toDouble())` with `clampedTicks`. What the finding claims
about the clamp's own upper bound never happens, so there is no product change to make.

## Evidence (file:line)

| Fact | Where |
| --- | --- |
| the clamp-then-cast expression the finding quotes | `src/core/ControlCommandsPunch.cpp:128-131`, cast at `:130` |
| `tick_t` is 32-bit signed | `include/LmmsTypes.h:35` (`using tick_t = std::int32_t;`) |
| `MaxSongLength = 9999 * DefaultTicksPerBar` | `include/Song.h:81` |
| `DefaultTicksPerBar = 192` | `include/TimePos.h:39` |
| so `MaxSongLength = 1,919,808` and the clamp bound is `1,919,809` | product of the two lines above |
| a tick argument is clamped before the cast and then range-checked | `src/core/ControlCommandsPunch.cpp:142-150` |
| args are schema-validated before any handler runs | `src/core/ControlRegistry.cpp:255` (`validateArgs`), in `dispatch` (`:240`) |
| an `integer` arg must be a double equal to its floor, so NaN is refused | `src/core/ControlSchema.cpp:50-53` |
| handlers run on the UI thread, not the audio thread | `src/core/ControlRegistry.cpp:274` (`runOnUiThread`) |
| the clamp replaced the raw cast | `git show 57980beef4 -- src/core/ControlCommandsPunch.cpp` |

Arithmetic, checked by the compiler as well as by hand: the probe declares
`static_assert(MaxSongLength + 1 <= std::numeric_limits<tick_t>::max())` against the real `tick_t` header and compiles
(`ub-check-2.log`, `COMPILE_EXIT=0`), printing `tick_t max = 2147483647`, `MaxSongLength = 1919808`,
`clamp upper bound = 1919809`.

The conversion is exercised, not only reasoned about. The probe replays the exact production expression with the real
`include/LmmsTypes.h` under `-fsanitize=float-cast-overflow -fno-sanitize-recover=all` and converts `1e300`, `-1e300`,
`1e308`, `-1e308`, `DBL_MAX`, `DBL_LOWEST`, `+infinity`, `-infinity`, `1,919,809.5`, `1,919,808`, `4096`, `0`, `-0.5`,
`-1`. Every result lands inside `[-1, 1,919,809]`, no sanitizer trap fires, `failures=0`, `RUN_EXIT=0`
(`ub-check-2.log`). `+/-infinity` is included because `floor(inf) == inf` lets it past the schema's integer check;
`std::clamp` still pins it to the bound.

## Callers and siblings (checked; nothing inconsistent)

- `clampedTicks` is file-static in an anonymous namespace (`:128`) with one caller, `parsePunchRange` (`:142-143`);
  `parsePunchRange` has one caller, `punchSet` (`:189`).
- The other path to the same cast is the recorded inverse: `punchInverseFor` (`:157-168`) builds a
  `transport.punch_set` whose arguments return through the registry, so they meet the same schema check and the same
  clamp.
- `punchSet` is reachable only as the `transport.punch_set` handler (`:263`) through `ControlRegistry::dispatch`
  (`ControlRegistry.cpp:240,255`); in-process `ControlRegistry::invoke` (`:238`) takes the same path.
- The GUI punch band, its handles and the toolbar arm/clear drive the same command with integer ticks
  (`tests/src/gui/ArrangerTakePunchTest.cpp:216-217`, `:310-311`).
- Sibling: `src/core/ControlBounceSupport.cpp:59-65` is the same clamp-then-cast with the same `MaxSongLength + 1.0`
  bound, in range for the same reason. The two stay consistent; neither needs a change.

## Test matrix

| Path | Behaviour | How it is established |
| --- | --- | --- |
| normal | `start`/`end` inside `[0, MaxSongLength]` | unchanged code; `grep` hit `transport.punch_set` in `ProvenanceSectionTest` and `ArrangerTakePunchTest` (not rebuilt - no product change) |
| failure | negative `start`, inverted or empty range, `end > MaxSongLength` | refusals at `ControlCommandsPunch.cpp:144-150`; declared expectations in `tools/crashbot/scenarios/transport-punch-gate.json:21-23` (including `end: 1919809`) |
| exhaustion / boundary | `1e300`, `+/-infinity`, `DBL_MAX`, `1,919,809`, `1,919,809.5` | probe `ub-check-2.log`: conversion defined for all (`RUN_EXIT=0`); refusal at `:150` by reading |
| audio thread | none - the handler runs under `runOnUiThread` (`ControlRegistry.cpp:274`) | no code changed; `clampedTicks` is not on the process/render path |
| platforms | `std::int32_t` is 32-bit signed on every supported target; `std::clamp` is C++17 | no platform-specific code; `<algorithm>` already included (`:46`) |

## Tests

No product code changed, so there is no fix for a regression test to prove (procedure step 2 goes to step 6). I added
no test and weakened none. `NoteEditRangeTest` was built and run as independent corroboration that the production
constant is `9999 * DefaultTicksPerBar` in a real build (it asserts exactly that at
`tests/src/core/NoteEditRangeTest.cpp:131`); it passes (`test-1.log`, `CTEST_EXIT=0`).

## Commands run and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-54.r1/logs`.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `g++ -std=c++20 -O1 -g -fsanitize=float-cast-overflow -fno-sanitize-recover=all -I <worktree>/include <logs>/punch-clamp-ub-check.cpp -o $TMPDIR/new-p22-54/punch-clamp-ub-check` | 0 (`COMPILE_EXIT=0`) | `ub-check-2.log` |
| 2 | `$TMPDIR/new-p22-54/punch-clamp-ub-check` | 0 (`RUN_EXIT=0`, `failures=0`) | `ub-check-2.log` |
| 3 | `cmake --build build --target NoteEditRangeTest -j4` (from the worktree) | 0 | `build-1.log` |
| 4 | `ctest -R '^NoteEditRangeTest$' --output-on-failure` (from `build/tests`) | 0 (`1/1 Passed`) | `test-1.log` |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the report existed, 0 changed files) | 0 (`RESULT: PASS`) | `gates-1.log` |
| 6 | same `feature_check.py` with this report present (1 changed file) | 0 (`RESULT: PASS`) | `gates-2.log` |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-54` at commit `b47d0d1fbd` | 0 (`RESULT: PASS - submit`) | `submit-check-1.log` |

Probe source: `logs/punch-clamp-ub-check.cpp` (evidence only; not in the repository).

## Self-check

Answers to the five completion-check ASK items. No product change, so the two regression-test items are answered as
not applicable, with the reason.

- **The regression test FAILS with the product change reverted and PASSES with it:** not applicable - there is no
  product change and no fix to revert (procedure step 2 closes the item as FALSE-POSITIVE). The equivalent evidence is
  the probe and the code: `ControlCommandsPunch.cpp:128-131` clamps into `[-1, 1,919,809]` before the cast,
  `include/LmmsTypes.h:35` makes `tick_t` `int32`, and `ub-check-2.log` shows every conversion defined
  (`RUN_EXIT=0`, `failures=0`).
- **The test is deterministic:** no test was added. The probe takes a fixed list of constants (no clock, sleep, random
  or thread) and `NoteEditRangeTest` is the existing deterministic suite; both exit codes above are repeatable.
- **The fix is at the cause and complete (callers and siblings):** not applicable - no fix. The callers
  (`parsePunchRange` at `:142-143`, `punchSet` at `:189`, the handler at `:263`), the inverse replay path
  (`punchInverseFor` at `:157-168`) and the sibling `ControlBounceSupport.cpp:59-65` were all checked and need no
  change; none of them can feed the cast a value outside the clamp.
- **No collateral damage:** holds by construction - no source, header, test or data file is touched, so projects,
  saved data and every other caller behave exactly as before and no new limit exists to reject them.
- **Verdict evidence (file:line):** `ControlCommandsPunch.cpp:130` (cast after clamp),
  `include/LmmsTypes.h:35` (`tick_t = std::int32_t`), `include/Song.h:81` + `include/TimePos.h:39`
  (`MaxSongLength = 1,919,808`), `ControlRegistry.cpp:255` + `ControlSchema.cpp:50-53` (only schema-validated integers
  reach the handler; NaN refused), `ub-check-2.log` (no conversion outside `tick_t`'s range for any input, including
  `1e300` and `+/-infinity`), and `git show 57980beef4 -- src/core/ControlCommandsPunch.cpp` (the clamp itself arrived
  as the fix for the neighbouring, previously reported hazard).

## Completion check result (`submit_check.py`, log `submit-check-1.log`, EXIT 0)

At commit `b47d0d1fbd`, the command printed `RESULT: PASS - submit` with every mechanical row PASS:

```
PASS  commits on the branch
PASS  working tree clean
PASS  report docs/qwen-fixes-2026-10/cluster-new-p22-54.md
PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
PASS  gates (feature_check.py)
RESULT: PASS - submit
```

The five ASK items it lists are answered in `## Self-check` above (the first, second and third as not applicable to a
claim-only closure, with the reason and the substitute evidence). The section you are reading was added after that
run, so the same command was run once more on the commit that carries it; that run's log is `submit-check-2.log`.

## Other findings

- The clamp bound `MaxSongLength + 1.0` is safe only while `MaxSongLength` stays below `tick_t`'s maximum. If a future
  change raised `DefaultTicksPerBar` or the bar count toward `2^31`, the bound would have to be derived from
  `std::numeric_limits<tick_t>::max()` instead of from `MaxSongLength`. Today a `static_assert` would catch that at
  compile time (the probe carries one); I did not add it to product code because nothing is wrong with the code as it
  stands and the brief forbids fixing what is not broken.
- `transport.punch_set`'s schema declares `start`/`end` as unbounded `integerProperty()` (`:250-251`), so an enormous
  value is refused by the handler at `:150` rather than by the schema. The refusal is typed and documented in the
  command description; left as it is.
