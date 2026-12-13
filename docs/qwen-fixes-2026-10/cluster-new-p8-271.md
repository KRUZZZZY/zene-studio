FIXED

# Cluster new-p8-271: parsing a maximum-sized channel number could overflow

The finding is real. `parseChannels` (`src/core/AudioIoSetup.cpp:174`) compared the second number of
a pair against `first + 1` **before** it rejected `first` as out of range, so the input
`"2147483647/1"` (which the shape regex accepts) evaluated `2147483647 + 1` as a signed `int`:
undefined behaviour, and the wrapped value decided the branch. On this line the pre-fix answer to
`"2147483647/1"` is the *pair* message, not the range message - the proof that the pair comparison
ran with `first == INT_MAX` (`logs/repro-2.log`, below).

The fix tests the end channel before it is formed (`first > MaxChannels - width + 1`), so no value
the parser receives can overflow `int`, and the pair check now runs only on a `first` the range
check has already accepted (`<= MaxChannels`), where `first + 1` is `<= 129`.

## Code evidence

| Where | What it shows |
|---|---|
| `src/core/AudioIoSetup.cpp:180` `const int first = match.captured(1).toInt();` | `"2147483647"` converts to `INT_MAX` (it fits an `int`, so `toInt()` succeeds) |
| `src/core/AudioIoSetup.cpp:182` (pre-fix) `if (pair && match.captured(2).toInt() != first + 1)` | the reported expression: `first + 1` is evaluated before any range check |
| `src/core/AudioIoSetup.cpp:185-188` (pre-fix) `if (first < 1 \|\| first - 1 + width > MaxChannels)` | the intended validation, reachable only after the addition |
| `include/AudioIoSetup.h:54` `constexpr int MaxChannels = 128;` | the bound: 128 channels, so a "channel number" is at most 128 |
| `src/core/AudioIoSetup.cpp:183-192` (fixed) | the range check now answers first: `if (first < 1 \|\| first > MaxChannels - width + 1)`, then the pair check on a bounded `first` |

Reproduction outside the product build, using the pre-fix function body copied verbatim into a
single-file harness (`logs/repro-overflow.cpp`, kept for the record):

```
g++ -std=c++20 -O2 -fPIC -no-pie -fsanitize=signed-integer-overflow -fno-sanitize-recover=all \
    $(pkg-config --cflags Qt6Core) repro-overflow.cpp $(pkg-config --libs Qt6Core) -o repro-ubsan
                                                                        # EXIT=0
./repro-ubsan 2147483647/1 > logs/repro-1.log 2>&1                      # EXIT=1
./repro-plain 2147483647/1 > logs/repro-2.log 2>&1                      # EXIT=1 (no sanitizer)
```

`logs/repro-1.log`:

```
repro.cpp:34:49: runtime error: signed integer overflow: 2147483647 + 1 cannot be represented in type 'int'
```

`logs/repro-2.log` (same body, `-O2`, no sanitizer - the wrapped comparison is what answers):

```
text=2147483647/1 matched=1 ok=0 error='2147483647/1' is not a pair: a stereo pair is two consecutive outputs, like 3/4
```

The same harness over the **fixed** body (`logs/repro-overflow-fixed.cpp`) is clean:

```
g++ … -fsanitize=signed-integer-overflow … repro-overflow-fixed.cpp -o repro-fixed-ubsan   # EXIT=0
./repro-fixed-ubsan 2147483647/1 > logs/repro-3.log 2>&1                                  # EXIT=1 (parse refused)
text=2147483647/1 matched=1 ok=0 error=outputs are numbered 1..128    # no UBSan report
./repro-fixed-ubsan 3/5            -> 'is not a pair'                 # pair message preserved
./repro-fixed-ubsan 127/128        -> ok                              # top of the range accepted
./repro-fixed-ubsan 128/1          -> outputs are numbered 1..128     # out of range refused
```

## The change

`src/core/AudioIoSetup.cpp:182-192` - `parseChannels` only:

```cpp
	const int width = pair ? 2 : 1;
	// The end channel is compared before it is formed: adding 1 to a maximum-size number
	// ("2147483647/1") overflows int, so the range check has to answer before the pair check.
	if (first < 1 || first > MaxChannels - width + 1)
	{
		return fail(error, QStringLiteral("outputs are numbered 1..%1").arg(MaxChannels));
	}
	if (pair && match.captured(2).toInt() != first + 1)
	{
		return fail(error, QStringLiteral("'%1' is not a pair: …").arg(text));
	}
```

`first > MaxChannels - width + 1` is the same accept condition as the old
`first - 1 + width > MaxChannels` (accept iff `1 <= first <= MaxChannels - width + 1`) with the
subtraction moved off the untrusted side; `MaxChannels` is 128, so the right-hand side is 127 or
128 and cannot overflow. Every accepted input parses to the same `Destination` as before, and every
refused input is still refused - only the *reason* reported for an out-of-range **pair** changes:
`"129/1"` and `"2147483647/1"` used to be answered "is not a pair" (because the pair check came
first) and now say "outputs are numbered 1..128". That is the input class the finding is about, it
is refused either way, and it is the difference the regression test pins.

## Callers and siblings checked

| Path into `parseChannels` | Where | After the fix |
|---|---|---|
| A routing target (`"3"`, `"3/4"`, a bus name) | `parseDestination` `src/core/AudioIoSetup.cpp:318-348` | bounded by the side's count with `out->start + out->width > outputs.channels`; `start <= 127` comes out of the fixed parser, so that addition cannot overflow either |
| A stored setup's bus (`"channels": "3/4"`) | `parseBus` `:197-211`, read by `parseSide` `:290` | a hand-edited `"channels": "2147483647/1"` is refused with the range message instead of storing a wrapped `start` |
| `validBus` `:140-154` (the addition at `:144` and `:148`) | `validSide` `:156`, called only by `writeSetup` `:246` | its `start`/`width` come from `parseChannels` (via `parseSide`) in the only product caller of `writeSetup` (`src/core/ControlCommandsHardwareIo.cpp:148`), so `start <= 127` and the addition is safe; no product data path hands it an unbounded `start` |

`writeSetup`'s one product caller is `ioSetup`, and the regression test also calls
`writeSetup(key, setupFor(key, 2))` - the stored side, whose `start` values come from the config
file and are **not** produced by `parseChannels`; see Other findings.

No header changed (`include/AudioIoSetup.h` already documents "a number beyond @a outputs'
channels" as refused), so no target needed a declaration-driven rebuild; `zene` and the four test
binaries were rebuilt anyway (`logs/build-10.log`).

## Test matrix (run before editing)

| Row | Case | Result |
|---|---|---|
| normal | `"128"` on a 128-channel side -> `{127, 1}`; `"127/128"` -> `{126, 2}` | accepted, same as before (pinned by the new test) |
| normal | `"3/4"`, `"5"`, bus name `"phones"`, `"none"` | `HardwareIoTest::destinationsParse` unchanged and passing |
| failure | `"3/5"` - a pair inside the range that is not consecutive | still the pair message (pinned) |
| failure | `"128/129"` | refused by the range check, same message as before |
| exhaustion | `"2147483647/1"`, `"2147483647/2147483647"`, `"2147483646/2147483647"`, `"99999999999999999999/1"` | all refused with the range message; the first two were answered by the wrapped pair check before the fix |
| exhaustion, second path | a stored setup bus with `"channels": "2147483647/1"` through `parseSide` | refused, no bus stored |
| reconfiguration | a valid stored setup keeps its buses and undo step | `HardwareIoTest::theInterfaceIsNamedPerDeviceAndUndone`, `ControlHardwareIo` pass |
| audio thread | `parseChannels` is not on any render path (header: "Main/interface thread only"; callers are the command handler, project load and setup reads) | nothing added that allocates, locks, waits or logs |
| platform | plain C++20 `int`/`QString`/`QRegularExpression`; no Qt-6-only API, no `windows.h`, no `std::filesystem` | Qt 5.15/MSVC safe by construction; built here with Qt 6.12/GCC 16.2.1 |

## The regression

`tests/src/core/HardwareIoTestParts2.h:107-145` -
`HardwareIoTest::aMaximumChannelNumberIsRefusedWithoutOverflow` (declared at
`tests/src/core/HardwareIoTest.cpp:193-197`). It is a hand-built `audioio::Side` plus string
parsing: no clock, no thread, no device, no sleep. It asserts that a maximum-size number is
refused *by the range check* (the message names `1..128`), that the values one below the maximum
and too large for `toInt()` are refused the same way, that both edges of the real range still parse
and both refusal messages are the ones they were, and that the stored-setup path into the same
parser (`parseSide`) refuses it too.

## Commands, exit codes and results

Builds ran from the worktree root, CTest from `build/tests`. Every log is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-271.r1/logs`.

| Log | Command | Exit | Result |
|---|---|---|---|
| `repro-1.log` | `./repro-ubsan 2147483647/1` (pre-fix body, UBSan) | 1 | `signed integer overflow: 2147483647 + 1` |
| `repro-2.log` | `./repro-plain 2147483647/1` (pre-fix body) | 1 | refused as "is not a pair" |
| `repro-3.log` | `./repro-fixed-ubsan 2147483647/1` (fixed body, UBSan) | 1 | `outputs are numbered 1..128`, no UBSan report |
| `build-1.log` | `cmake --build build --target HardwareIoTest -j4` (new test, first draft) | 2 | test did not compile (a `QJsonObject` brace); fixed in the test |
| `build-2.log` | same (second draft) | 2 | same class of brace error; fixed |
| `build-3.log` | `cmake --build build --target HardwareIoTest -j4` (test only, no product fix) | 0 | RED build |
| `test-1.log` | `ctest -R '^HardwareIoTest$' --output-on-failure` | 8 | **RED**: `FAIL! : HardwareIoTest::aMaximumChannelNumberIsRefusedWithoutOverflow() 'error.contains(QStringLiteral("numbered 1..128"))' returned FALSE. ('2147483647/1' is not a pair: …)` |
| `build-4.log` | `cmake --build build --target zene HardwareIoTest SurroundTest ImportTrackIoTest -j4` (fix applied) | 0 | GREEN build |
| `test-2.log` | `ctest -R '^(HardwareIoTest\|SurroundTest\|ImportTrackIoTest\|ControlHardwareIo)$' --output-on-failure` | 0 | 4/4 passed |
| `test-3.log` | `./HardwareIoTest aMaximumChannelNumberIsRefusedWithoutOverflow` | 0 | `PASS`, 3 passed / 0 failed |
| `fix.patch` | `git diff -- src/core/AudioIoSetup.cpp > logs/fix.patch` | 0 | the product hunk only |
| — | `git apply -R logs/fix.patch` | 0 | product fix removed |
| `build-5.log` | `cmake --build build --target HardwareIoTest -j4` | 0 | the reverted build |
| `test-4.log` | `./HardwareIoTest aMaximumChannelNumberIsRefusedWithoutOverflow` | 1 | **RED proof** (FAIL, same assertion) |
| — | `git apply logs/fix.patch` | 0 | product fix restored |
| `build-6.log` | `cmake --build build --target zene HardwareIoTest SurroundTest ImportTrackIoTest -j4` | 0 | restored build |
| `test-5.log` | `./HardwareIoTest aMaximumChannelNumberIsRefusedWithoutOverflow` | 0 | **GREEN proof** (`PASS`) |
| `test-6.log` | `ctest -R '^(…\|SurroundExportTest\|WideDiscreteBusTest)$' --output-on-failure` | 8 | 5/8 passed, 3 "Not Run" (binaries not built in this tree - not a test failure) |
| `build-7.log` | `cmake --build build --target MixerRoutingBackwardCompatTest SurroundExportTest WideDiscreteBusTest -j4` | 0 | those three targets built |
| `test-7.log` | the same 8-test `ctest -R` family | 0 | 8/8 passed |
| `build-8.log` | `cmake --build build --target zene HardwareIoTest -j4` (the too-large-for-`toInt()` case added to the test) | 0 | GREEN build |
| `test-8.log` | `./HardwareIoTest aMaximumChannelNumberIsRefusedWithoutOverflow` | 0 | `PASS` on the final test file |
| — | `git apply -R logs/fix.patch` / `git apply logs/fix.patch` (final test file) | 0 / 0 | removed / restored |
| `build-9.log` | `cmake --build build --target HardwareIoTest -j4` | 0 | the reverted build |
| `test-9.log` | `./HardwareIoTest aMaximumChannelNumberIsRefusedWithoutOverflow` | 1 | **RED proof on the final test file** |
| `build-10.log` | `cmake --build build --target zene HardwareIoTest SurroundTest ImportTrackIoTest -j4` | 0 | the restored build |
| `test-10.log` | `./HardwareIoTest aMaximumChannelNumberIsRefusedWithoutOverflow` | 0 | **GREEN proof on the final test file** |
| `test-11.log` | `ctest -R '^(HardwareIoTest\|SurroundTest\|ImportTrackIoTest\|ControlHardwareIo\|ControlMixingRouting\|MixerRoutingBackwardCompatTest\|SurroundExportTest\|WideDiscreteBusTest)$' --output-on-failure` | 0 | 8/8 passed |
| `gate-feature-check-1.log` | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | every gate PASS (complexity and file-length: "no new item in your files") |
| `gate-feature-check-2.log` | the same, with this report in the tree | 0 | every gate PASS |
| `submit-check.log` | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-271` | 0 | `RESULT: PASS - submit` |
| `gate-feature-check-3.log` | the same `feature_check.py`, on the committed tree with this report | 0 | every gate PASS |
| `submit-check-2.log` | the same `submit_check.py`, on the committed tree | 0 | `RESULT: PASS - submit` (every mechanical PASS; the five ASK items are the bullets below) |

`FIXED` means the reported undefined behaviour is gone from this function and is pinned by a test
that fails on the reverted code (`test-9.log`, exit 1) and passes with it (`test-10.log`, exit 0).
Mandatory UBSan was not part of the normal build, so the UB itself is shown by the standalone
harness above; the in-tree test pins the defined behaviour the fix produces.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `git apply -R logs/fix.patch` (exit 0), `build-9.log` (exit 0), `test-9.log` - `RUN_EXIT=1`,
  `FAIL! : … 'error.contains(QStringLiteral("numbered 1..128"))' returned FALSE.
  ('2147483647/1' is not a pair: …)`. Restored: `git apply logs/fix.patch` (exit 0),
  `build-10.log` (exit 0), `test-10.log` - `RUN_EXIT=0`, `PASS`. The first RED/GREEN pair
  (`test-4.log` exit 1 / `test-5.log` exit 0) is the same experiment before the last test case was
  added; the pair above is on the final test file.
- **Deterministic.** The test is `audioio::parseDestination` / `audioio::parseSide` over literal
  strings and a hand-built `Side`: no clock, no sleep, no thread, no device, no config file. The
  seam is the public parser API; the inputs are the finding's own `"2147483647/1"` plus its
  neighbours.
- **Fix at the cause, callers and siblings checked.** The cause is the order of the two checks and
  the `int` addition in the pair check; both are gone (`:183-192`). The three product entries into
  `parseChannels` (`parseDestination`, `parseBus`, and `parseDestination`'s bus branch) are listed
  above; `parseDestination`'s own `out->start + out->width` and `validBus`'s `bus.start +
  bus.width` are safe because the parser now yields `start <= 127`. `MaxChannels` is unchanged.
- **No collateral damage.** Every accepted input parses to the same `Destination`
  (`"128"` -> `{127, 1}`, `"127/128"` -> `{126, 2}` are pinned), `destinationsParse`,
  `theInterfaceIsNamedPerDeviceAndUndone`, `everythingSurvivesASaveAndLoad`, `SurroundTest`,
  `ImportTrackIoTest` and the 8-test `ctest` family pass unchanged (`test-11.log`, exit 0); no
  stored setup is dropped or reordered (`sideFromStorage`/`sideJson` untouched). Only the reason
  reported for an out-of-range *pair* changes, which is the input class of the finding.
- **Not ALREADY-FIXED / FALSE-POSITIVE.** The verdict is FIXED; the pre-fix code is quoted above
  with the sanitizer report and the wrapped-message run that show it was live.
- **Realtime, undo, commands.** `parseChannels` is called from the command handler, the project
  load and the setup read - never from a render path - and the change adds no allocation, lock,
  wait, log or signal. Undo is untouched (`ioSetup` still records one step) and no control command
  was added, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` is unchanged.
- **Registration and gates.** `src/core/AudioIoSetup.cpp`, `tests/src/core/HardwareIoTest.cpp`
  and `tests/src/core/HardwareIoTestParts2.h` are already `tests/fork-sources.txt` entries (no new
  file, no inherited file changed), and `feature_check.py` reports PASS for all eight gates.

## Other findings (not fixed here)

1. A stored setup's bus carries an unbounded `start`: `sideFromStorage`
   (`src/core/AudioIoSetup.cpp:120-132`) reads `"start"` with `toInt()`, and `validBus` (`:144`)
   then adds `bus.start + bus.width`. A hand-edited config with `"start": 2147483647` reaches that
   addition through `writeSetup(key, setupFor(key, 2))`. The same stored-bus/side path was already
   reported by `docs/qwen-fixes-2026-10/cluster-new-p10-259.md` ("Other findings"; it names
   `sideFromStorage` and `parseDestination`'s bus branch), so it is left alone here rather than
   widened into this fix.
2. `docs/qwen-fixes-2026-10/cluster-new-p8-269-port.md` says `parseChannels` "bounds a numeric
   route to 1..128, so a parsed project route cannot overflow here" - true for the *range*, but
   that note predates this finding and does not cover the pair check's addition.
