FIXED

# Cluster new-p22-57: metronome level NaN bypasses the 0..2 range check

## Verdict: the range-check hole is REAL; the consequence the finding describes is not

REAL. `src/core/ControlCommandsRecordTools.cpp:82` (the finding's `:76`, moved by the includes and
the comment added here) compared the requested level with `< 0.0` / `> 2.0` only. NaN is false
against both, so a NaN `level` passed the check. Measured with the product change reverted
(`test-3.log`, EXIT=1):

```
FAIL!  : RecordToolsTest::aNonFiniteMetronomeLevelIsRefused() Compared values are not the same
   Actual   (run(QStringLiteral("transport.metronome_options"), {{QStringLiteral("level"), std::numeric_limits<double>::quiet_NaN()}}).errorKind): 0
   Expected (ControlErrorKind::InvalidArgs)                                                                                                      : 3
   Loc: [../../tests/src/core/RecordToolsTestParts1.h(263)]
```

`{"level": 3.0}` answers `InvalidArgs` (3) on the same handler, so a NaN was the one out-of-range
value the command accepted.

The finding's stated consequence is a **false positive**: `metronomeoptions::setOptions` does not
store NaN. It stores `boundedLevel(next.level)` (`src/core/MetronomeOptions.cpp:129`), and
`boundedLevel` (`src/core/MetronomeOptions.cpp:82`) maps NaN to `1.f` before the clamp. So the click
level was never NaN. What a NaN request really did, and what this fix stops:

- answered **success** where every other out-of-range level is refused, and
- overwrote the caller's stored level with the default `1`: the accepted call reached
  `setOptions(next)` with `next.level` = NaN, and `boundedLevel` maps NaN to `1.f`
  (`src/core/MetronomeOptions.cpp:82`, stored at `:129`). The new test asserts the stored level is
  still `0.5` straight after the `errorKind` check; QTest stops a function at its first failing
  comparison, so the RED run (`test-3.log`) reports only the `errorKind` mismatch and the level
  clause is the one proved in the GREEN direction (`test-4.log`), and
- recorded an undo step for that change, because `changed` is true when `next.level` (NaN) differs
  from `before.level` (`ControlCommandsRecordTools.cpp:90-94`).

The handler's own check is the only place that can catch this: the pre-handler schema cannot.
`control::numberProperty()` declares no bounds (`src/core/ControlVocabulary.cpp:80`), and
`checkRange` (`src/core/ControlSchema.cpp:84`) compares with `<` / `>` too, so a NaN argument also
passes `ControlRegistry::validateArgs` (`src/core/ControlRegistry.cpp:255`). That is the registry's
general contract - a handler owns its own numeric domain - so the fix belongs in this handler and
not in the schema (see "Callers and siblings").

## The fix

`src/core/ControlCommandsRecordTools.cpp:82-86` (`<cmath>` added at `:31`):

```cpp
const double requestedLevel = args.value(QStringLiteral("level")).toDouble(before.level);
// NaN is neither < 0 nor > 2, so the range alone let it through and the command stored a level the
// caller never asked for (setOptions bounds NaN to 1) and recorded an undo step for it. A level is a
// real number in 0..2: anything else is refused, with nothing written.
if (!std::isfinite(requestedLevel) || requestedLevel < 0.0 || requestedLevel > 2.0)
{
	return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'level' is 0..2"));
}
```

Every finite value behaves exactly as before: `0..2` still passes, `-1` / `3.0` / `2.00000001` are
still refused, and an absent `level` still defaults to the stored level (finite - `boundedLevel`
guarantees it). Only NaN changes, from "accepted as success" to `InvalidArgs` with nothing written.

No new control command, no header change, no audio-thread code: this handler runs on the control
thread (`ControlRegistry::runOnUiThread`) and the click reads the level as an atomic in
`metronomeoptions::click`. No save, project or config format changed; the config file still stores
`level` as a plain number.

## Callers and siblings checked

- **The other path into `metronomeoptions::setOptions`**: fff grep for `metronomeoptions::setOptions`
  finds only this file (`ControlCommandsRecordTools.cpp:93`, the undo/redo closures at `:94`) and
  three test calls. The GUI has no direct setter - `src/gui/RecordLaunchMenus.cpp:134` runs
  `transport.metronome_options` itself - and `transport.set_metronome`
  (`src/core/ControlCommandsProjectLifecycle.cpp:501`) only takes `enabled`, no level.
- **The wider type the value flows into**: `Options::level` is `float`
  (`include/MetronomeOptions.h:47`) and `setOptions` already bounds it (`boundedLevel`,
  `MetronomeOptions.cpp:82`, used at `:129`), including NaN and both infinities. This fix narrows
  only the argument domain, so the stored type keeps its own defence.
- **Siblings in this file**: `transport.punch_here` (`edge` enum, `:104`), `record.route_source`
  (`route`/`tap`/`side` enums and a mixer-channel lookup, `:241`), `record.remaining` (no args,
  `:184`). None takes a free `double`, so none shares this hole.
- **The command's other arguments**: `accent` and `record_only` are booleans, `sound` is an enum
  string (`:281-282`) - no other double to make non-finite-safe.
- **Not touched: `ControlRegistry::validateArgs` / `checkRange`**. Rejecting non-finite there would
  change every command's accepted arguments registry-wide (a canary of its own) for one command's
  bug; the finding's own fix line ("reject non-finite values before the range check") is satisfied at
  the check it names.

## Test matrix

| path | covered by | evidence |
|---|---|---|
| normal: a finite level in range is stored and undone as one step | `RecordToolsTest::theMetronomesOptions()` (unchanged, still PASS) and the first/last clauses of the new test | `test-2.log`, `test-5.log` |
| failure: NaN is refused, stored level untouched, no undo step recorded | `RecordToolsTest::aNonFiniteMetronomeLevelIsRefused()` | RED `test-3.log` EXIT=1, GREEN `test-4.log` EXIT=0 |
| failure: both infinities stay refused (already were; pinned so a future "simplification" cannot let them in) | same test | `test-4.log` |
| exhaustion: none - the handler takes no resource (no route, buffer, file or queue); the only side effect is one config write | inspection of `metronomeOptions` (`ControlCommandsRecordTools.cpp:74-93`) | - |
| reconfiguration: a refused call does not disturb the next real change's undo step | same test, last clause (`control.undo` returns to `0.5`) | `test-4.log` |
| audio thread: nothing added - the handler is control-thread code; the click path is unchanged | `metronomeoptions::click` (`MetronomeOptions.cpp:151-173`) untouched | diff |
| supported platforms: `std::isfinite` is C++11 `<cmath>` (not `isfinite` from `<math.h>`, no `_finite`), so MSVC, Qt 5.15 builds and macOS take the same path; no Qt API added | `#include <cmath>` at `ControlCommandsRecordTools.cpp:31` | `build-2.log` / `-4.log` (GCC 16.2.1, Qt 6.12.0) |

There is no wall-clock, sleep or race in the test: it injects the value (`quiet_NaN`,
`infinity`) through the in-process registry call the command already accepts, and asserts on
`metronomeoptions::options()` and `control.undo`. The NaN cannot be written as JSON text, which is
why the finding names the in-memory path - `RecordToolsTest` calls
`ControlRegistry::instance()->invoke(id, args)` directly (`RecordToolsTest.cpp:64-67`).

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-57.r1/logs`. Every build and test
command was run from the worktree root or `build/tests` as shown, with its output redirected to the
named log; each `EXIT=` is the captured exit code of the command, appended by the same shell.

| Phase | Command | EXIT | Log |
|---|---|---:|---|
| RED build (test only, product untouched) | `cmake --build build --target RecordToolsTest -j4` | 0 | `build-1.log` |
| RED, family (`ctest`) | `ctest -R '^RecordToolsTest$' --output-on-failure` (from `build/tests`) | 8 | `test-1.log`: 26 passed, 2 failed - the new NaN test and the pre-existing `theRemainingRecordTime` |
| fixed build | `cmake --build build --target zene RecordToolsTest -j4` | 0 | `build-2.log` |
| GREEN, family | `ctest -R '^RecordToolsTest$' --output-on-failure` | 8 | `test-2.log`: 27 passed, 1 failed (only the pre-existing environmental one) |
| reversal proof, patch out | `git diff -- src/core/ControlCommandsRecordTools.cpp > .../fix.patch` | 0 | `reversal-1.log` |
| reversal proof, patch out | `git apply -R .../fix.patch` | 0 | `reversal-1.log` |
| reversal build | `cmake --build build --target zene RecordToolsTest -j4` | 0 | `build-3.log` |
| **RED proof** | `ZENE_CONTROL_CHECK_RESULTS=1 ./RecordToolsTest aNonFiniteMetronomeLevelIsRefused` (from `build/tests`) | **1** | `test-3.log` |
| reversal proof, patch back | `git apply .../fix.patch` | 0 | `reversal-2.log` |
| restored build | `cmake --build build --target zene RecordToolsTest -j4` | 0 | `build-4.log` |
| **GREEN proof** | `ZENE_CONTROL_CHECK_RESULTS=1 ./RecordToolsTest aNonFiniteMetronomeLevelIsRefused` | **0** | `test-4.log`: 3 passed, 0 failed |
| family after restore | `ctest -R '^RecordToolsTest$' --output-on-failure` | 8 | `test-5.log`: 27 passed, 1 failed (same pre-existing one) |
| gates wrapper | `python3 .../qwen/feature_check.py <worktree>` | 1 | `gate-1.log` (blocked - see Gates) |

The one remaining family failure is the pre-existing `RecordToolsTest::theRemainingRecordTime()`:

```
FAIL!  : RecordToolsTest::theRemainingRecordTime() 'left.ok' returned FALSE. (cannot measure the volume holding '/home/kruzzzzy/Documents/Zene Studio')
   Loc: [../../tests/src/core/RecordToolsTestParts1.h(317)]
```

It failed in `test-1.log`, which ran **before the product change existed** (only the new test was in
the tree), and it is purely environmental: the sandbox has no `~/Documents/Zene Studio`, the default
recovery directory the test measures - `ls -d '/home/kruzzzzy/Documents/Zene Studio'` exits 2
(`evidence-1.log`: "No such file or directory"). Nothing this cluster changed reaches that path.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` cannot run in
this lane. It computes the base listings for `23cd3568d9a36b46186ada831ed4f536e29749f2` (the branch
base, also the tip of `050/m0-train-54`) by checking out that commit in its baseline tree, and both
the cache entry and the checkout are unavailable here (`gate-1.log`, EXIT=1):

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
...
subprocess.CalledProcessError: Command '[... 'checkout', '-q', '--detach', '23cd...']' returned non-zero exit status 97.
```

There is no `23cd*.json` in `qwen/gate-baselines/` (no listing for this base), and that directory is
on a read-only mount (`touch .../gate-baselines/writetest` exits 1, "Read-only file system"), so the
wrapper cannot be made to run without a `git checkout` outside this worktree, which this lane's rules
forbid. Its eight constituent gates were therefore run directly, from the worktree root, each with
its own log and its captured exit code (`gates-1.log`):

| Gate | Command | EXIT | Result |
|---|---|---:|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | PASS: every tracked source in scope is registered (2818 fork-NEW, 1214 inherited, 49 tooling) |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | REPRODUCES: the entry list is the recipe's own output |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | PASS: every changed upstream path is declared |
| check-namespace | `tests/scripted/check-namespace` | 0 | 0 errors |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | PASS: every registered test file has slots and real assertions |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | RESULT: PASS |
| complexity | `bash tests/complexity-gate.sh --check` | 2 first, then 0 | first run: "lizard is not installed" (`gate-complexity.log`, the gate's own documented dependency); with lizard 1.26.1 installed into the log folder and on `PYTHONPATH`/`PATH`: `gate-complexity-2.log`, 28577 functions, 60 over CCN 10, all grandfathered, "PASS (check mode: no regressions)" |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | 2823 sources, 4 over 500 lines (`src/core/ScriptBindings.cpp` 927 and others), none of them mine; "PASS (check mode: no regressions)" |

The complexity run above also settles the ratchet for this change: `metronomeOptions` is not among
the 60 over-target functions and produced no `REGRESSION:` line, so the extra `||` term in its
condition did not push it over the target or raise a grandfathered CCN.
`ControlCommandsRecordTools.cpp` is 298 lines, well under the 500-line limit, and reports no
file-length regression.

## State sequence

`src/core/ControlCommandsRecordTools.cpp` matches the manifest's `src/core/*Record*` pattern, so the
proof manifest carries a `state-sequence` for `aNonFiniteMetronomeLevelIsRefused`. The states the
test drives, in order (the state is the stored `metronomeoptions::options().level`, read back through
`metronomeoptions::options()`):

1. **S0** - level `0.5` after `transport.metronome_options {"level": 0.5}`.
2. **S0 again** - after `{"level": NaN}`: refused with `InvalidArgs`, stored level still `0.5`.
   (Before the fix this request left the stored level at `1.0` with a success reply - `test-3.log`.)
3. **S0 again** - after `{"level": +inf}` and then `{"level": -inf}`: both refused, level still `0.5`.
4. **S1** - level `0.25` after `transport.metronome_options {"level": 0.25}`.
5. **S0 again** - after `control.undo`: level `0.5`, one honest step back over the change in step 4.

## Self-check

- **Does the regression test fail with the product change reverted, and pass with it?** Yes, both
  directions run and recorded: reverted, `./RecordToolsTest aNonFiniteMetronomeLevelIsRefused` exits
  **1** with `errorKind` 0 where 3 is expected (`test-3.log`); restored, the same command exits **0**
  with 3 passed (`test-4.log`). The patch-out/patch-back commands and their exit codes are in
  `reversal-1.log` (0/0) and `reversal-2.log` (0), with `build-3.log` and `build-4.log` (0) as the
  rebuilds in between.
- **Is the test deterministic?** Yes. No sleeps, no wall-clock, no threads: the test injects
  `std::numeric_limits<double>::quiet_NaN()` and `infinity()` into the same in-process
  `ControlRegistry::instance()->invoke` call the command already takes, and asserts on the stored
  options and on `control.undo`. The NaN cannot arrive as JSON text, so no serialisation is involved
  and nothing depends on timing. The undo clause is stable whether or not the journal coalesces the
  two metronome steps - both orders end at `0.5`.
- **Is the fix at the cause and complete?** Yes: the cause is the comparison accepting NaN, and the
  fix refuses every non-finite value before that comparison. Callers and siblings are enumerated
  above; `setOptions` keeps its own `boundedLevel` defence, and no other command in this file or any
  other has a path into `metronomeoptions::setOptions`.
- **Collateral damage?** None: finite levels - in range or out - behave exactly as before, the
  command still writes the same config keys, no project or save format is touched, and no check was
  added anywhere a legitimate caller could trip over it (the stored level and the `toDouble`
  default are both finite by construction).
- **Verdict evidence** (the finding is REAL, so this is not an ALREADY-FIXED / FALSE-POSITIVE
  closure): the code at `src/core/ControlCommandsRecordTools.cpp:82` let NaN through, measured in
  `test-3.log`; the finding's downstream claim is disputed by
  `src/core/MetronomeOptions.cpp:82` and `:129`, which bound NaN to `1.f` before storing it.
- **Sibling commands of the file I changed** (`record.arm_track`, `record.disarm_all`,
  `record.disarm_track`, `record.get_state`, `record.input_get_state`, `record.input_set`,
  `record.journal_begin`, `record.journal_finish`, `record.journal_update`,
  `record.midi_capture_commit`, `record.midi_capture_status`, `record.recovery_discard`,
  `record.recovery_get_state`, `record.recovery_place`, `record.recovery_restore`, and the
  `transport.*` siblings): none of them is affected. They are registered in other files
  (`ControlCommandsRecording*.cpp`, `ControlCommandsSessionRecordLand.cpp`,
  `ControlCommandsProjectLifecycle.cpp`), take record routes, takes, journal or recovery arguments,
  and none of them reads or writes metronome options - a grep for `metronomeoptions::` finds product
  uses only in `ControlCommandsRecordTools.cpp` and `MetronomeOptions.cpp`. The one metronome sibling,
  `transport.set_metronome`, takes `enabled` only (`ControlCommandsProjectLifecycle.cpp:507`). The
  ids in the ask come from the checker grouping every `record.*` id of the snapshot under a file that
  names the `record.` group at all; this fix changes no other command's arguments, schema or handler.
- **The remaining FAIL in the completion check is `gates (feature_check.py)`** and it is the wrapper,
  not a gate: see `## Gates` for the traceback (missing baseline listing for the branch base on a
  read-only mount, plus a `git checkout` the lane guard refuses) and for the eight constituent gates
  run directly, all PASS (complexity only after installing its documented `lizard` dependency).
  Nothing in this fix can make that wrapper run inside this lane without a `git checkout` outside the
  worktree, which the lane's rules forbid.

## Other findings

- Pre-existing, not fixed here: `RecordToolsTest::theRemainingRecordTime()` fails in this sandbox
  because `~/Documents/Zene Studio` does not exist (`evidence-1.log`). Unrelated to this cluster.
- Not fixed here (a registry-wide question, not this finding): `ControlRegistry::validateArgs`
  accepts any `number` including NaN and infinities (`ControlSchema.cpp:46-49`, where `number`
  matches every `isDouble()`; `checkRange` at `:84`),
  so every command that hand-checks a `double` range with `<` / `>` has the same hole. Fixing it once
  in `checkRange` would change the accepted arguments of every registered command and needs its own
  canary; it is not this cluster's call to make.
- Environment: `tests/complexity-gate.sh` requires `lizard`, which is not installed in this sandbox;
  it was installed into the run's log folder (`logs/pylizard`) for the gate run only.
